// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "IconUtils.h"

#include <QDebug>
#include <QDirListing>
#include <QFileInfo>
#include <QImageReader>

#ifdef ATLAS_HAVE_WEBP
#include <webp/decode.h>

#include <cstring>
#endif

static const QStringList g_validIconExtensions = { { "svg", "png", "ico", "gif", "jpg", "jpeg", "webp" } };

namespace IconUtils {

#ifdef ATLAS_HAVE_WEBP
/// 用 libwebp 直接解 `.webp`。
/// 为什么不用系统解码：这台 Qt 6.8.3 没带 imageformats/qwebp.dll；Windows 的
/// "Webp Image Extensions" 虽然是装着的，但 WIC 在桌面进程里报 COMPONENTNOTFOUND
/// （实测 0x7FF8FFE0），靠不住。libwebp 是 vcpkg 依赖，跨平台也一致。
static QImage decodeWebp(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};

    const QByteArray data = file.readAll();
    if (data.isEmpty())
        return {};

    int width = 0;
    int height = 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(data.constData());
    if (!WebPGetInfo(bytes, size_t(data.size()), &width, &height) || width <= 0 || height <= 0)
        return {};

    uint8_t* rgba = WebPDecodeRGBA(bytes, size_t(data.size()), &width, &height);
    if (!rgba)
        return {};

    QImage image(width, height, QImage::Format_RGBA8888);
    if (image.isNull()) {
        WebPFree(rgba);
        return {};
    }
    std::memcpy(image.bits(), rgba, size_t(width) * size_t(height) * 4);
    WebPFree(rgba);
    return image;
}
#endif

QImage loadImage(const QString& path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (!image.isNull())
        return image;

#ifdef ATLAS_HAVE_WEBP
    // QImageReader 连格式都不认识时才会走到这里（webp 是典型）。
    if (QFileInfo(path).suffix().compare(QLatin1String("webp"), Qt::CaseInsensitive) == 0) {
        image = decodeWebp(path);
        if (!image.isNull())
            return image;
    }
#endif

    qWarning() << "Image could not be decoded:" << path << "(" << reader.errorString() << ")";
    return {};
}

QString findBestIconIn(const QString& folder, const QString& iconKey)
{
    for (const auto& entry : QDirListing(folder, QDirListing::IteratorFlag::FilesOnly | QDirListing::IteratorFlag::ResolveSymlinks)) {
        auto fileInfo = entry.fileInfo();
        if ((fileInfo.completeBaseName() == iconKey || fileInfo.fileName() == iconKey) && isIconSuffix(fileInfo.suffix())) {
            return fileInfo.absoluteFilePath();
        }
    }
    return {};
}

QString getIconFilter()
{
    return "(*." + g_validIconExtensions.join(" *.") + ")";
}

bool isIconSuffix(const QString& suffix)
{
    return g_validIconExtensions.contains(suffix);
}

}  // namespace IconUtils
