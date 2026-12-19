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

#include "Application.h"
#include "settings/SettingsObject.h"

#include <QDebug>
#include <QDirListing>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>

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

namespace {

/**
 * 有内容的矩形（alpha ≥ 阈值的最外一圈）。
 *
 * 从四边往里逐列/逐行扫，命中即停：铺满的图标在第 0 列就停，带留白的图标也只需要
 * 扫过留白那几列 —— 单次开销是 O(留白宽度 × 高度)，不是整图全扫。
 */
QRect contentRect(const QImage& image, int threshold = 32)
{
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0)
        return {};

    auto rowHasContent = [&](int y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            if (qAlpha(line[x]) >= threshold)
                return true;
        }
        return false;
    };
    auto columnHasContent = [&](int x) {
        for (int y = 0; y < h; ++y) {
            if (qAlpha(image.pixel(x, y)) >= threshold)
                return true;
        }
        return false;
    };

    int left = -1, right = -1, top = -1, bottom = -1;
    for (int x = 0; x < w && left < 0; ++x)
        if (columnHasContent(x))
            left = x;
    for (int x = w - 1; x >= 0 && right < 0; --x)
        if (columnHasContent(x))
            right = x;
    for (int y = 0; y < h && top < 0; ++y)
        if (rowHasContent(y))
            top = y;
    for (int y = h - 1; y >= 0 && bottom < 0; --y)
        if (rowHasContent(y))
            bottom = y;

    if (left < 0 || top < 0 || right < left || bottom < top)
        return {};
    return { QPoint(left, top), QPoint(right, bottom) };
}

/// 指定矩形那一圈（1 px 边框）里，完全不透明的像素占比是否 ≥ 90%
bool edgeIsOpaque(const QImage& image, const QRect& rect)
{
    int sampled = 0;
    int opaque = 0;
    auto sample = [&](int x, int y) {
        ++sampled;
        if (qAlpha(image.pixel(x, y)) >= 250)
            ++opaque;
    };
    for (int x = rect.left(); x <= rect.right(); ++x) {
        sample(x, rect.top());
        sample(x, rect.bottom());
    }
    for (int y = rect.top() + 1; y < rect.bottom(); ++y) {
        sample(rect.left(), y);
        sample(rect.right(), y);
    }
    return sampled > 0 && opaque * 10 >= sampled * 9;
}

}  // namespace

bool isFullBleed(const QPixmap& pixmap)
{
    if (pixmap.isNull())
        return false;

    const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    const int w = image.width();
    const int h = image.height();
    if (w < 4 || h < 4)
        return false;

    const QRect content = contentRect(image);
    if (content.isEmpty())
        return false;

    // 内容要占到画布的 90% 以上（允许缩放时带进来的一两像素毛边），
    // 并且**内容自己的边**得是实的 —— 后一条专门排除"透明背景 + logo"那种图标。
    if (content.width() * 10 < w * 9 || content.height() * 10 < h * 9)
        return false;
    return edgeIsOpaque(image, content);
}

/**
 * 图标内容边缘一圈的平均色（只统计 alpha ≥ 200 的像素）。没有可用像素时返回无效 QColor。
 *
 * 取的是**内容矩形**往里 `band` 像素的一条带，而不是图像最外圈：有些封面图边缘是
 * 半透明羽化（例如"盘灵古域"），只采最外一圈会一个实心像素都取不到。
 */
static QColor edgeTint(const QImage& image, const QRect& rect)
{
    if (rect.isEmpty())
        return {};

    const int band = qMax(1, qMin(rect.width(), rect.height()) / 32);
    qint64 r = 0, g = 0, b = 0, n = 0;

    auto sample = [&](int x, int y) {
        const QColor c = image.pixelColor(x, y);
        if (c.alpha() < 200)
            return;
        r += c.red();
        g += c.green();
        b += c.blue();
        ++n;
    };
    for (int d = 0; d <= band; ++d) {
        for (int x = rect.left() + d; x <= rect.right() - d; ++x) {
            sample(x, rect.top() + d);
            sample(x, rect.bottom() - d);
        }
        for (int y = rect.top() + d + 1; y < rect.bottom() - d; ++y) {
            sample(rect.left() + d, y);
            sample(rect.right() - d, y);
        }
    }
    if (n == 0)
        return {};
    return QColor(int(r / n), int(g / n), int(b / n));
}

BezelStyle parseBezelStyle(const QString& value)
{
    if (value == QLatin1String("none"))
        return BezelStyle::None;
    if (value == QLatin1String("neutral"))
        return BezelStyle::Neutral;
    if (value == QLatin1String("edge"))
        return BezelStyle::Edge;
    return BezelStyle::Inherit;
}

BezelStyle defaultBezelStyle()
{
    const QString value = APPLICATION->settings()->get("InstanceIconBezelStyle").toString();
    const auto parsed = parseBezelStyle(value);
    if (parsed != BezelStyle::Inherit)
        return parsed;

    // 老键（只有开/关）：没设过新键时按它办，默认开 → 既定配色
    return APPLICATION->settings()->get("InstanceIconBezel").toBool() ? BezelStyle::Neutral : BezelStyle::None;
}

BezelStyle resolveBezelStyle(const QString& perInstance)
{
    const auto parsed = parseBezelStyle(perInstance);
    return parsed == BezelStyle::Inherit ? defaultBezelStyle() : parsed;
}

bool isExplicitBezelStyle(const QString& value)
{
    return parseBezelStyle(value) != BezelStyle::Inherit;
}

QPixmap withBezel(const QPixmap& pixmap, BezelStyle style, bool force)
{
    if (style == BezelStyle::None || style == BezelStyle::Inherit)
        return pixmap;
    if (pixmap.isNull())
        return pixmap;

    // 主网格每次重绘都会调用 withBezel：按原图 cacheKey + 样式 + force 缓存结果，
    // 避免每帧重复执行 toImage / 逐像素扫描 / QPainter 描边 / fromImage。
    const QString cacheKey = QStringLiteral("atlas:bezel:%1:%2:%3:%4")
                                 .arg(pixmap.cacheKey())
                                 .arg(static_cast<int>(style))
                                 .arg(force ? 1 : 0)
                                 .arg(qRound(pixmap.devicePixelRatio() * 100));
    QPixmap cached;
    if (QPixmapCache::find(cacheKey, &cached))
        return cached;

    const QImage source = pixmap.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = source.width();
    const int h = source.height();
    if (w < 8 || h < 8) {
        QPixmapCache::insert(cacheKey, pixmap);
        return pixmap;
    }

    const QRect content = contentRect(source);
    if (content.isEmpty()) {
        QPixmapCache::insert(cacheKey, pixmap);
        return pixmap;
    }

    /**
     * 自动判据只对"明显铺满画布的图片"生效；玩家在「更改图标 → 外轮廓」里**手选**过的，
     * 一律照办（force）。否则会出现"菜单里选了、画面没变化"——盘灵古域那张封面边缘是
     * 半透明羽化，自动判据永远认不出来（2026-11-28 反馈）。
     * 直接复用已转换的 source 与 content，不再二次调用 pixmap.toImage() 与 contentRect()。
     */
    if (!force && (content.width() * 10 < w * 9 || content.height() * 10 < h * 9 || !edgeIsOpaque(source, content))) {
        QPixmapCache::insert(cacheKey, pixmap);
        return pixmap;
    }

    // 两条线：外线压暗、内线提亮。既定配色用固定的黑白；
    // 「跟随边缘色」用图标外圈一圈的平均色，同色系深浅，观感接近地图作者画的彩色描边。
    QColor outerPen(0, 0, 0, 165);
    QColor innerPen(255, 255, 255, 200);
    if (style == BezelStyle::Edge) {
        const QColor tint = edgeTint(source, content);
        if (tint.isValid()) {
            int hue = 0, sat = 0, val = 0, alpha = 0;
            tint.getHsv(&hue, &sat, &val, &alpha);
            if (hue < 0)
                hue = 0;  // 纯灰：hue 是 -1，fromHsv 会返回无效色
            // 外线：同色系压暗；亮度兜底 30~110，免得深色图标在深色背景上糊成一片
            outerPen = QColor::fromHsv(hue, qMin(255, int(sat * 1.15)), qBound(30, int(val * 0.45), 110), 210);
            // 内线：同色系提亮；饱和度过低就补一点，否则看着像脏白
            innerPen = QColor::fromHsv(hue, qMax(60, int(sat * 0.95)), qBound(150, int(val * 1.30), 245), 225);
        }
    }

    QImage framed(w, h, QImage::Format_ARGB32_Premultiplied);
    framed.fill(Qt::transparent);

    {
        QPainter painter(&framed);
        painter.setRenderHint(QPainter::Antialiasing, true);

        // 边框贴着**内容**画：图标四周若自带透明留白，框也不该飘在留白外面。
        // 半径按尺寸走：48 px 上是 2 px，128 px 上是 5 px —— 小图别切太多，大图别太方。
        const int shortest = qMin(content.width(), content.height());
        const qreal radius = qBound(qreal(2.0), shortest / 24.0, qreal(6.0));
        const QRectF outer(content.left() + 0.5, content.top() + 0.5, content.width() - 1.0, content.height() - 1.0);

        QPainterPath clip;
        clip.addRoundedRect(outer, radius, radius);
        painter.setClipPath(clip);
        painter.drawImage(0, 0, source);

        painter.setClipping(false);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(outerPen, 1.0));
        painter.drawRoundedRect(outer, radius, radius);

        QPainterPath inner;
        inner.addRoundedRect(outer.adjusted(1.0, 1.0, -1.0, -1.0), qMax(qreal(0.5), radius - 1.0), qMax(qreal(0.5), radius - 1.0));
        painter.setPen(QPen(innerPen, 1.0));
        painter.drawPath(inner);
    }

    QPixmap result = QPixmap::fromImage(framed);
    result.setDevicePixelRatio(pixmap.devicePixelRatio());
    QPixmapCache::insert(cacheKey, result);
    return result;
}

}  // namespace IconUtils
