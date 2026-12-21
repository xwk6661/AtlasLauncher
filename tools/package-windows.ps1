# Build a portable Windows package (folder + zip) from build/win-local.
#
# Why not CPack: the upstream CMake files already split the install into three
# components - Runtime (exe), bundle (Qt DLLs + windeployqt plugins) and portable
# (portable.txt). Installing all three with windeployqt is what the release CI does,
# so this script just drives that.
#
# Keep this file ASCII-only: Windows PowerShell 5.1 reads BOM-less scripts as ANSI.
#
# Usage (from the repository root):
#   powershell -File tools\package-windows.ps1 -Config Release
#   powershell -File tools\package-windows.ps1 -Config Debug
#
# Optional environment overrides:
#   ATLAS_CMAKE   full path to cmake.exe
#   ATLAS_QT_BIN  Qt bin directory (the one that contains windeployqt.exe)
#   Qt6_DIR       Qt CMake package dir (fallback for finding windeployqt)
#
# Prerequisites: a configured build tree (default build\win-local) and that config
# already built (cmake --build --preset win-local[-release]).
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Config = 'Release',

    # Build tree to package. Defaults to build\win-local for local runs; CI passes
    # its own (CMakePresets.json `default`/`win-ci` write to build\).
    [string]$BuildDir = ''
)

$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build\win-local' }
if (-not (Test-Path (Join-Path $BuildDir 'CMakeCache.txt'))) {
    throw "no configured build tree at '$BuildDir' - pass -BuildDir <dir> or configure build\win-local first"
}
$build = (Resolve-Path $BuildDir).Path

# vswhere is the only supported way to find a VS installation (the path changed
# between Community / Professional / Enterprise / BuildTools, which is exactly the
# bug this script used to have when looking for the VC++ redist).
function Get-VsWherePath {
    $candidates = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\Installer\vswhere.exe')
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    $cmd = Get-Command vswhere -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

function Get-VsInstallPath {
    $vswhere = Get-VsWherePath
    if (-not $vswhere) { return $null }
    $lines = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    if ($LASTEXITCODE -ne 0) { return $null }
    $path = ($lines | Select-Object -First 1)
    if ($path -and (Test-Path $path)) { return $path.Trim() }
    return $null
}

# Locate cmake: explicit override, then the copy bundled with Visual Studio, then PATH.
$cmake = $env:ATLAS_CMAKE
if (-not $cmake) {
    $vsPath = Get-VsInstallPath
    if ($vsPath) {
        $bundled = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        if (Test-Path $bundled) { $cmake = $bundled }
    }
}
if (-not $cmake) {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { $cmake = $cmd.Source }
}
if (-not $cmake -or -not (Test-Path $cmake)) {
    throw 'cmake.exe not found - set ATLAS_CMAKE to its full path, or put cmake on PATH'
}

# Locate Qt: explicit override, then Qt6_DIR (the CMake package dir), then PATH.
$qtBin = $env:ATLAS_QT_BIN
if (-not $qtBin -and $env:Qt6_DIR) {
    # <qt>/lib/cmake/Qt6 -> <qt>/bin
    $candidate = Join-Path (Resolve-Path (Join-Path $env:Qt6_DIR '..\..\..')).Path 'bin'
    if (Test-Path (Join-Path $candidate 'windeployqt.exe')) { $qtBin = $candidate }
}
if (-not $qtBin) {
    $qmake = Get-Command qmake -ErrorAction SilentlyContinue
    if ($qmake) {
        $fromQmake = & $qmake.Source -query QT_INSTALL_BINS 2>$null
        if ($fromQmake -and (Test-Path (Join-Path $fromQmake.Trim() 'windeployqt.exe'))) {
            $qtBin = $fromQmake.Trim()
        }
    }
}
if (-not $qtBin -or -not (Test-Path (Join-Path $qtBin 'windeployqt.exe'))) {
    throw "windeployqt.exe not found - set ATLAS_QT_BIN to the Qt bin directory (or Qt6_DIR to the Qt6 CMake package dir)"
}

# Same toolchain variables as the build: windeployqt / dumpbin need them, and this
# avoids Enter-VsDevShell (which calls reg.exe and gets blocked in some sandboxes).
# The helper lives in build\ and is untracked; when it is missing we rely on the
# caller's environment instead of failing.
$envScript = Join-Path $repo 'build\env-toolchain.ps1'
if (Test-Path $envScript) {
    . $envScript
}
$env:PATH = "$qtBin;$env:PATH"

$exe = Join-Path $build "$Config\atlas.exe"
if (-not (Test-Path $exe)) {
    $preset = if ($Config -eq 'Release') { 'win-local-release' } else { 'win-local' }
    throw "No $Config build at $exe - run: cmake --build --preset $preset"
}

$version = (Get-Item $exe).VersionInfo.FileVersion   # "12.0.0.0"
$version = ($version -replace '\.0$', '')            # -> "12.0.0"
if (-not $version) { $version = '0.0.0' }
$name = "Atlas-$version-win64-" + $Config.ToLowerInvariant()
$out = Join-Path $repo "dist\$name"
$zip = Join-Path $repo "dist\$name.zip"

if (Test-Path $out) { [System.IO.Directory]::Delete($out, $true) }
if (Test-Path $zip) { [System.IO.File]::Delete($zip) }
New-Item -ItemType Directory -Force -Path $out | Out-Null

# The bundle step (windeployqt) aborts with "Multiple conflicting paths found for
# Qt6Core.dll" when a Qt DLL also sits next to the exe. run-atlas-debug.cmd puts two
# there on purpose (for the elevated atlas_filelink.exe), so clear them first - that
# script recreates them on the next launch.
Get-ChildItem (Join-Path $build $Config) -Filter 'Qt6*.dll' -File |
    ForEach-Object { [System.IO.File]::Delete($_.FullName) }

# Order matters: Runtime (exe) must be installed before bundle (windeployqt looks for
# the exe inside the target directory), and portable.txt comes last.
& $cmake --install $build --config $Config --component Runtime --prefix $out
if ($LASTEXITCODE -ne 0) { throw 'install (Runtime) failed' }
& $cmake --install $build --config $Config --component bundle --prefix $out
if ($LASTEXITCODE -ne 0) { throw 'install (bundle) failed' }
& $cmake --install $build --config $Config --component portable --prefix $out
if ($LASTEXITCODE -ne 0) { throw 'install (portable) failed' }

# Java helper jars (JavaCheck / NewLaunch / NewLaunchLegacy). install_jar() used to
# dump them into the "Unspecified" component, which none of the three install steps
# above selects - so the zip shipped without jars\JavaCheck.jar and every Java check
# died with "Java checker library could not be found" (launch refused + Detect hung).
# The CMake files now say COMPONENT Runtime; this copy is the belt-and-braces path
# for a build tree that was configured before that change, and the check below makes
# a regression fail the package instead of silently producing a broken launcher.
$jarsOut = Join-Path $out 'jars'
if (-not (Test-Path (Join-Path $jarsOut 'JavaCheck.jar'))) {
    $jarsSrc = Join-Path $build 'jars'
    if (Test-Path $jarsSrc) {
        New-Item -ItemType Directory -Force -Path $jarsOut | Out-Null
        Copy-Item (Join-Path $jarsSrc '*.jar') $jarsOut -Force
    }
}
foreach ($jar in @('JavaCheck.jar', 'NewLaunch.jar', 'NewLaunchLegacy.jar')) {
    if (-not (Test-Path (Join-Path $jarsOut $jar))) {
        throw "jars\$jar is missing from the package - the launcher would refuse to launch and could not detect Java."
    }
}

# Release links the shared VC++ runtime (/MD). windeployqt runs with
# --no-compiler-runtime (upstream expects an installer to add the redist), so a zip
# that must work on a clean machine has to carry the CRT DLLs itself. Only the
# redistributable ones from VC\Redist are copied - never debug_nonredist.
if ($Config -eq 'Release') {
    # vswhere gives the real install root (...\2022\Enterprise, \Community, \BuildTools,
    # ...). The old code guessed only "...\2022\VC\Redist\MSVC" and silently shipped a
    # zip without vcruntime140.dll on GitHub's windows-latest (VS 2022 Enterprise).
    $crtDir = $null
    $vsPath = Get-VsInstallPath
    if ($vsPath) {
        $redistRoot = Join-Path $vsPath 'VC\Redist\MSVC'
        if (Test-Path $redistRoot) {
            $crtDir = Get-ChildItem $redistRoot -Directory -ErrorAction SilentlyContinue |
                Sort-Object Name -Descending |
                ForEach-Object {
                    $x64 = Join-Path $_.FullName 'x64'
                    if (Test-Path $x64) {
                        Get-ChildItem $x64 -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue |
                            Sort-Object Name -Descending |
                            Select-Object -ExpandProperty FullName
                    }
                } |
                Where-Object { $_ -and (Test-Path $_) } |
                Select-Object -First 1
        }
    }
    if (-not $crtDir) {
        # Last resort: the redist is sometimes shipped by the Build Tools package only.
        foreach ($guess in @(
            (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\2022'),
            (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\2022'))) {
            if (-not (Test-Path $guess)) { continue }
            $crtDir = Get-ChildItem $guess -Directory -ErrorAction SilentlyContinue |
                ForEach-Object { Join-Path $_.FullName 'VC\Redist\MSVC' } |
                Where-Object { Test-Path $_ } |
                ForEach-Object { Get-ChildItem $_ -Directory -ErrorAction SilentlyContinue } |
                Sort-Object Name -Descending |
                ForEach-Object {
                    $x64 = Join-Path $_.FullName 'x64'
                    if (Test-Path $x64) {
                        Get-ChildItem $x64 -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue |
                            Sort-Object Name -Descending |
                            Select-Object -ExpandProperty FullName
                    }
                } |
                Where-Object { $_ -and (Test-Path $_) } |
                Select-Object -First 1
            if ($crtDir) { break }
        }
    }
    if (-not $crtDir) {
        # A Release zip without the CRT is broken on a clean machine (the whole point of
        # T4). Failing loudly beats shipping something that dies on first launch.
        throw ("VC++ redistributable CRT not found (vswhere: '{0}'). " +
               "Install the 'MSVC v143 - VS 2022 C++ x64/x86 build tools' workload " +
               "or set up the redist, then re-run - refusing to ship a zip that needs a preinstalled runtime.") -f $vsPath
    }
    Get-ChildItem $crtDir -Filter '*.dll' -File | ForEach-Object { Copy-Item $_.FullName $out -Force }
    foreach ($required in @('vcruntime140.dll', 'msvcp140.dll')) {
        if (-not (Test-Path (Join-Path $out $required))) {
            throw "$required is missing from the package after copying '$crtDir' - refusing to ship a broken Release zip."
        }
    }
}

# The qtlogging.ini install rule hard-codes the configure-time prefix, so it can land
# in <repo>\install\. Copy it from the source tree instead and drop that folder.
Copy-Item (Join-Path $repo 'launcher\qtlogging.ini') $out -Force
$stray = Join-Path $repo 'install'
if (Test-Path $stray) {
    $strayFiles = @(Get-ChildItem $stray -Recurse -File)
    $onlyQtLogging = ($strayFiles.Count -le 2) -and (@($strayFiles | Where-Object { $_.Name -ne 'qtlogging.ini' }).Count -eq 0)
    if ($onlyQtLogging) {
        [System.IO.Directory]::Delete($stray, $true)
    }
}

# ---------------------------------------------------------------------------------
# Release paperwork. A GPL binary has to travel with its licence text, the upstream
# credits and the third-party list; the portable zip is the only thing a user ever
# downloads, so nothing can be left to the repository. Same reasoning for the user
# readme (it is the only place that explains the data layout and known limits).
#
# The branding files (logo / icons) are NOT GPL: they are CC BY-SA 4.0, so their
# licence text has to travel too, under its own name.
# ---------------------------------------------------------------------------------
$legal = @(
    @{ From = 'LICENSE';               To = 'LICENSE.txt' },
    @{ From = 'COPYING.md';            To = 'COPYING.md' },
    @{ From = 'THIRD-PARTY-NOTICES.md'; To = 'THIRD-PARTY-NOTICES.md' },
    @{ From = 'program_info/LICENSE';  To = 'LICENSE-branding.txt' }
)
foreach ($item in $legal) {
    $src = Join-Path $repo $item.From
    if (-not (Test-Path $src)) {
        throw "$($item.From) is missing from the repository - refusing to package a binary without its licence."
    }
    Copy-Item $src (Join-Path $out $item.To) -Force
}

# Full licence texts. LGPL (Qt), Apache-2.0 / OFL (icon themes) and the per-package
# copyright files all have to travel with the binary; a link to a website is not enough.
$licenses = Join-Path $repo 'LICENSES'
if (-not (Test-Path $licenses)) {
    throw 'LICENSES/ is missing from the repository - refusing to package without the full licence texts.'
}
foreach ($required in @('README.md', 'LGPL-3.0-only.txt', 'Apache-2.0.txt', 'OFL-1.1.txt', 'packages\qt.txt')) {
    if (-not (Test-Path (Join-Path $licenses $required))) {
        throw "LICENSES/$required is missing - refusing to package an incomplete licence bundle."
    }
}
Copy-Item $licenses (Join-Path $out 'LICENSES') -Recurse -Force

$readme = Join-Path $repo 'tools\release-assets\README-Atlas.txt'
if (-not (Test-Path $readme)) {
    throw 'tools\release-assets\README-Atlas.txt is missing - the package would ship with no instructions.'
}
Copy-Item $readme (Join-Path $out 'README-Atlas.txt') -Force

# Chinese UI strings, shipped instead of downloaded: the launcher otherwise fetches
# them from i18n.prismlauncher.org on first run, which leaves a fresh install in
# English whenever that host is slow or unreachable (common on the networks this
# launcher targets). TranslationsModel needs index_v2.json to know zh_cn exists.
$qaTranslations = Join-Path $repo 'tools\release-assets\translations'
$transOut = Join-Path $out 'translations'
if (-not (Test-Path (Join-Path $qaTranslations 'mmc_zh.qm'))) {
    throw 'tools\release-assets\translations\mmc_zh.qm is missing - first run would fall back to English.'
}
New-Item -ItemType Directory -Force -Path $transOut | Out-Null
Copy-Item (Join-Path $qaTranslations '*') $transOut -Force

# Debug binaries link the MSVC debug CRT, which is not redistributable: the folder
# runs only on a machine with Visual Studio installed. Release is the shareable one.
if ($Config -eq 'Debug') {
    Write-Output 'NOTE: Debug build - needs MSVC debug runtime (Visual Studio) on the target machine.'
}

Compress-Archive -Path (Join-Path $out '*') -DestinationPath $zip -CompressionLevel Optimal
$size = [math]::Round((Get-Item $zip).Length / 1MB, 1)

# SHA-256 sidecar (remediation T8): the zip is unsigned, so the hash file is the only
# way a user can check that what they downloaded is what we built. Format follows the
# `sha256sum` convention (<hash><two spaces><file name>) so `sha256sum -c` and
# `Get-FileHash` both work.
$hash = (Get-FileHash -Path $zip -Algorithm SHA256).Hash.ToLowerInvariant()
$hashFile = "$zip.sha256"
$zipName = Split-Path $zip -Leaf
[System.IO.File]::WriteAllText($hashFile, "$hash  $zipName`n", (New-Object System.Text.UTF8Encoding($false)))

Write-Output "folder: $out"
Write-Output "zip   : $zip ($size MB)"
Write-Output "sha256: $hash"
Write-Output "hash  : $hashFile"
