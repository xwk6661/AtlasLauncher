project(tests)
include(ECMMarkAsTest)
include(ECMMarkNonGuiExecutable)

set(TEST_SOURCES
    FileSystem_test.cpp
    GZip_test.cpp
    GradleSpecifier_test.cpp
    MojangVersionFormat_test.cpp
    Library_test.cpp
    ResourceFolderModel_test.cpp
    ResourcePackParse_test.cpp
    TexturePackParse_test.cpp
    DataPackParse_test.cpp
    ShaderPackParse_test.cpp
    WorldSaveParse_test.cpp
    ParseUtils_test.cpp
    Task_test.cpp
    INIFile_test.cpp
    JavaVersion_test.cpp
    Packwiz_test.cpp
    Index_test.cpp
    Version_test.cpp
    ModrinthUrl_test.cpp
    MetaComponentParse_test.cpp
    CatPack_test.cpp
    XmlLogs_test.cpp
    Commandline_test.cpp
    MapArchiveScan_test.cpp
    MapOptionsTxt_test.cpp
    MapVariant_test.cpp
    MapSeriesNames_test.cpp
    MapPackAttach_test.cpp
    ModPresets_test.cpp
    JavaRecommend_test.cpp
    DownloadSource_test.cpp
    RequestRetry_test.cpp
    AssetIndexCache_test.cpp
    MapLinkService_test.cpp
    MapDiagnostics_test.cpp
    MapProjectArchive_test.cpp
    HallAPI_test.cpp
    MapQuitWatcher_test.cpp
    HallProxy_test.cpp
    ResourceStore_test.cpp
)

# NOTE(@getchoo): Very funny way of aliasing the Qt generated `main` test functions to respective filenames
# This is required for any test file passed to `create_test_sourcelist()`
foreach(src ${TEST_SOURCES})
    cmake_path(GET src STEM funcName)
    set_source_files_properties(${src} PROPERTIES COMPILE_DEFINITIONS main=${funcName})
    list(APPEND TEST_NAMES ${funcName})
endforeach()

create_test_sourcelist(DRIVER_SOURCES LauncherTests.cpp ${TEST_SOURCES})
add_executable(LauncherTests ${DRIVER_SOURCES})
target_link_libraries(LauncherTests PRIVATE Launcher_logic Qt${QT_VERSION_MAJOR}::Test)

# Add back some stuff ECMAddTests would (https://api.kde.org/ecm/module/ECMAddTests.html)
ecm_mark_as_test(LauncherTests)
# NOTE(@getchoo): This is only for parity with our previous configurations, which all had no GUI
# In the future this might change....and I don't know how to handle it right now. Have fun!
ecm_mark_nongui_executable(LauncherTests)
# "The tests will be build with -DQT_FORCE_ASSERTS to enable assertions in the test executable even for release builds"
target_compile_definitions(LauncherTests PRIVATE QT_FORCE_ASSERTS)

foreach(test ${TEST_NAMES})
    string(REPLACE "_test" "" display_name ${test})
    add_test(NAME ${display_name} COMMAND LauncherTests ${test})
endforeach()

#[[
# TODO(@getchoo): Use this when we can use CMake 4.4 as our minimum version....one day
discover_tests(
    COMMAND LauncherTests
    DISCOVERY_ARGS -N
    DISCOVERY_MATCH "^(.+)$"
    TEST_NAME "\\1"
    TEST_ARGS "\\1"
)
]]#

# 界面冒烟：唯一需要 QApplication 的套件，所以不进 LauncherTests 那个 GUILESS driver，
# 单独成 exe（用 offscreen 平台，不需要显示器）。理由见 MapInstanceBarUi_test.cpp 顶部。
add_executable(LauncherUiTests MapInstanceBarUi_test.cpp)
target_link_libraries(LauncherUiTests PRIVATE
    Launcher_logic
    Qt${QT_VERSION_MAJOR}::Test
    Qt${QT_VERSION_MAJOR}::Widgets
)
ecm_mark_as_test(LauncherUiTests)
add_test(NAME MapInstanceBarUi COMMAND LauncherUiTests)

# 大厅列表行（delegate）的冒烟：只验画得出来 / 尺寸 / 越界，观感由人看
add_executable(HallItemDelegateUiTests HallItemDelegateUi_test.cpp)
target_link_libraries(HallItemDelegateUiTests PRIVATE
    Launcher_logic
    Qt${QT_VERSION_MAJOR}::Test
    Qt${QT_VERSION_MAJOR}::Widgets
)
add_test(NAME HallItemDelegateUi COMMAND HallItemDelegateUiTests)
