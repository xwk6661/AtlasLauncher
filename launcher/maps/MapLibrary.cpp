// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2026 Prism Launcher contributors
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
 */
#include "MapLibrary.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <functional>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "HallCache.h"
#include "HallMatcher.h"
#include "InstanceList.h"
#include "MapMeta.h"
#include "MapRepository.h"

namespace maps {


QString categoryId(MapCategory category)
{
    switch (category) {
        case MapCategory::Rpg:
            return QStringLiteral("rpg");
        case MapCategory::Aad:
            return QStringLiteral("aad");
        case MapCategory::Ctm:
            return QStringLiteral("ctm");
        case MapCategory::Minigame:
            return QStringLiteral("minigame");
        case MapCategory::Other:
            break;
    }
    return QStringLiteral("other");
}

MapCategory categoryFromId(const QString& id)
{
    const QString key = id.trimmed().toLower();
    if (key == QLatin1String("rpg"))
        return MapCategory::Rpg;
    if (key == QLatin1String("aad"))
        return MapCategory::Aad;
    if (key == QLatin1String("ctm"))
        return MapCategory::Ctm;
    if (key == QLatin1String("minigame") || key == QLatin1String("mini-game") || key == QLatin1String("mini_game"))
        return MapCategory::Minigame;
    return MapCategory::Other;
}

QString categoryLabel(MapCategory category)
{
    switch (category) {
        case MapCategory::Rpg:
            return QStringLiteral("RPG");
        case MapCategory::Aad:
            return QStringLiteral("AAD");
        case MapCategory::Ctm:
            return QStringLiteral("CTM");
        case MapCategory::Minigame:
            return QStringLiteral("MiniGame");
        case MapCategory::Other:
            break;
    }
    return QStringLiteral("Other");
}

QList<MapCategory> allCategories()
{
    return { MapCategory::Rpg, MapCategory::Aad, MapCategory::Ctm, MapCategory::Minigame, MapCategory::Other };
}

QList<CategoryInfo> MapLibrary::defaultCategories()
{
    return {
        { QStringLiteral("rpg"), QStringLiteral("RPG") },
        { QStringLiteral("ctm"), QStringLiteral("CTM") },
        { QStringLiteral("aad"), QStringLiteral("AAD") },
        { QStringLiteral("minigame"), QStringLiteral("MiniGame") },
        { QStringLiteral("other"), QStringLiteral("Other") }
    };
}

QString LibraryItem::displayName() const
{
    if (!title.isEmpty())
        return title;
    if (!chineseName.isEmpty())
        return chineseName;
    if (!englishName.isEmpty())
        return englishName;
    return file;
}

QString LibraryItem::badge() const
{
    QStringList parts;
    if (!mcVersion.isEmpty())
        parts << QStringLiteral("[%1]").arg(mcVersion);
    if (!englishName.isEmpty())
        parts << englishName;
    else if (!chineseName.isEmpty())
        parts << chineseName;
    if (!mapVersion.isEmpty())
        parts << mapVersion;
    if (parts.isEmpty())
        return QFileInfo(file).completeBaseName();
    return parts.join(QLatin1Char(' '));
}

QString LibraryItem::groupKey() const
{
    if (!hallSlug.isEmpty())
        return QStringLiteral("hall:") + hallSlug;

    QString base = englishName;
    if (base.isEmpty())
        base = chineseName;
    if (base.isEmpty())
        base = QFileInfo(file).completeBaseName();

    const QString normalized = variant::normalizeName(base);
    return QStringLiteral("local:") + (normalized.isEmpty() ? file : normalized);
}

QString LibraryItem::variantSummary() const
{
    // 统一走 variant::summary()：同一类别必须同字数（原版 / 简中 / 繁中 / 官中），
    // 别一边「简中」一边「简中汉化v1.0」——那看起来像两张不同的图。
    return variant.summary();
}

MapLibrary::MapLibrary(QObject* parent) : QObject(parent) {}

QString MapLibrary::libraryDir()
{
    return MapRepository::libraryDir();
}

QString MapLibrary::indexPath()
{
    return FS::PathCombine(libraryDir(), QStringLiteral("map-library.json"));
}

QStringList MapLibrary::archiveSuffixes()
{
    // 与 MapArchiveScanner / MapRepository 支持的后缀保持一致
    return { QStringLiteral("zip"), QStringLiteral("rar"), QStringLiteral("7z"),
             QStringLiteral("tar"), QStringLiteral("gz"),  QStringLiteral("mcworld") };
}

namespace {

static bool isSafeLibraryLeaf(const QString& file)
{
    if (file.isEmpty() || file == QLatin1String(".") || file == QLatin1String(".."))
        return false;
    if (file.contains(QLatin1Char('/')) || file.contains(QLatin1Char('\\')) ||
        file.contains(QLatin1Char(':')) || file.contains(QLatin1Char('\0')))
        return false;
    return QFileInfo(file).fileName() == file;
}

/// 索引里的一条 → 内存条目
LibraryItem itemFromJson(const QJsonObject& object, const QString& dir)
{
    LibraryItem item;
    const QString rawFile = object.value("file").toString();
    if (isSafeLibraryLeaf(rawFile)) {
        item.file = rawFile;
        item.path = FS::PathCombine(dir, item.file);
    }
    item.category = object.value("category").toString().trimmed().toLower();
    if (item.category.isEmpty())
        item.category = QStringLiteral("other");
    item.mcVersion = object.value("mcVersion").toString();
    item.englishName = object.value("englishName").toString();
    item.mapVersion = object.value("mapVersion").toString();
    item.chineseName = object.value("chineseName").toString();
    item.title = object.value("title").toString();
    item.note = object.value("note").toString();
    item.bytes = static_cast<qint64>(object.value("bytes").toDouble());

    const auto hall = object.value("hall").toObject();
    item.hallSlug = hall.value("slug").toString().trimmed();
    item.hallVerified = item.hallSlug.isEmpty() ? false : hall.value("verified").toBool();

    if (object.contains("variant") && object.value("variant").isObject())
        item.variant = variant::Info::fromJson(object.value("variant").toObject());
    else
        item.variant = variant::inferFromFileName(item.file, item.note);
    return item;
}

QJsonObject itemToJson(const LibraryItem& item, const QJsonObject& previous)
{
    QJsonObject object = previous;
    object.insert("file", item.file);
    const QString cat = item.category.trimmed().toLower();
    object.insert("category", cat.isEmpty() ? QStringLiteral("other") : cat);
    object.insert("mcVersion", item.mcVersion);
    object.insert("englishName", item.englishName);
    object.insert("mapVersion", item.mapVersion);
    object.insert("chineseName", item.chineseName);
    // 没改过名就别往索引里塞空字段 —— 和一个空 `hall` 对象同理，看着像"改过"
    if (item.title.isEmpty())
        object.remove("title");
    else
        object.insert("title", item.title);
    object.insert("note", item.note);
    object.insert("bytes", static_cast<double>(item.bytes));

    // 大厅关联：没关联就把字段删掉，别留一个空对象让人以为关联过
    if (!item.hallSlug.isEmpty()) {
        QJsonObject hall;
        hall.insert("slug", item.hallSlug);
        hall.insert("verified", item.hallVerified);
        object.insert("hall", hall);
    } else {
        object.remove("hall");
    }
    object.insert("variant", item.variant.toJson());

    if (!object.contains("addedAt"))
        object.insert("addedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    return object;
}

/**
 * 索引文件的进程内互斥。
 *
 * 正常路径上所有"读-改-写"都在 UI 线程（导入任务的登记已经挪回主线程，见
 * `MapImportTask::registerInLibrary()`），这把锁是给"以后有人在别处再读一次"
 * 留的兜底：`QSaveFile` 只保证"单次写入原子"，挡不住两个线程各自拿着旧快照覆盖。
 */
QMutex g_indexFileMutex;

}  // namespace

namespace library_detail {

namespace {

QJsonObject readIndexObjectUnlocked(const QString& path, bool* corrupted = nullptr)
{
    if (corrupted != nullptr)
        *corrupted = false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray raw = file.readAll();
    file.close();
    if (raw.trimmed().isEmpty())
        return {};
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(raw, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << "MapLibrary: 索引不是合法 JSON，已备份损坏文件：" << path << error.errorString();
        if (corrupted != nullptr)
            *corrupted = true;
        // 仅做去重拷贝备份而不移除原损坏文件：若将原文件改名移走，下次 reload()/重启会误以为
        // 索引从未存在而静默初始化空库，导致用户分类与元数据无提示归零。保留原文件可确保
        // 后续读取/写入持续识别 corrupted 状态，同时通过内容比对避免重复堆积 .corrupt-* 备份。
        const QFileInfo fi(path);
        const QDir dir(fi.absolutePath());
        const QStringList existingBackups =
            dir.entryList({ fi.fileName() + QStringLiteral(".corrupt-*") }, QDir::Files, QDir::Name | QDir::Reversed);
        bool alreadyBackedUp = false;
        if (!existingBackups.isEmpty()) {
            QFile latestBackup(dir.filePath(existingBackups.first()));
            if (latestBackup.open(QIODevice::ReadOnly) && latestBackup.readAll() == raw)
                alreadyBackedUp = true;
        }
        if (!alreadyBackedUp) {
            const QString backupPath = QStringLiteral("%1.corrupt-%2")
                                           .arg(path, QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")));
            QFile::copy(path, backupPath);
        }
        return {};
    }
    return document.object();
}

bool writeIndexObjectUnlocked(const QString& path, const QJsonObject& root)
{
    if (!FS::ensureFolderPathExists(QFileInfo(path).absolutePath()))
        return false;
    // 原子写：先写临时文件再改名，中途被杀不会留下半截索引
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

}  // namespace

QJsonObject readIndexObjectWithStatus(const QString& path, bool* lockedOk, bool* corrupted = nullptr)
{
    QMutexLocker lock(&g_indexFileMutex);
    QLockFile fileLock(path + QStringLiteral(".lock"));
    fileLock.setStaleLockTime(30000);
    if (!fileLock.tryLock(5000)) {
        qWarning() << "MapLibrary: 获取跨进程索引读锁超时:" << path;
        if (lockedOk != nullptr)
            *lockedOk = false;
        return {};
    }
    if (lockedOk != nullptr)
        *lockedOk = true;
    return readIndexObjectUnlocked(path, corrupted);
}

QJsonObject readIndexObject(const QString& path)
{
    return readIndexObjectWithStatus(path, nullptr);
}

bool writeIndexObject(const QString& path, const QJsonObject& root)
{
    QMutexLocker lock(&g_indexFileMutex);
    if (!FS::ensureFolderPathExists(QFileInfo(path).absolutePath()))
        return false;
    QLockFile fileLock(path + QStringLiteral(".lock"));
    fileLock.setStaleLockTime(30000);
    if (!fileLock.tryLock(5000)) {
        qWarning() << "MapLibrary: 获取跨进程索引锁超时:" << path;
        return false;
    }
    return writeIndexObjectUnlocked(path, root);
}

/// 进程内 + 跨进程原子「读-改-写」：同一把锁覆盖整轮事务，避免并发持旧快照互相覆盖
bool updateIndexObject(const QString& path, const std::function<bool(QJsonObject&)>& mutator)
{
    QMutexLocker lock(&g_indexFileMutex);
    if (!FS::ensureFolderPathExists(QFileInfo(path).absolutePath()))
        return false;
    QLockFile fileLock(path + QStringLiteral(".lock"));
    fileLock.setStaleLockTime(30000);
    if (!fileLock.tryLock(5000)) {
        qWarning() << "MapLibrary: 获取跨进程索引锁超时:" << path;
        return false;
    }
    bool corrupted = false;
    QJsonObject root = readIndexObjectUnlocked(path, &corrupted);
    if (corrupted) {
        qWarning() << "MapLibrary: 拒绝直接覆盖已损坏的索引文件（已保留 .corrupt 备份）:" << path;
        return false;
    }
    if (!mutator(root))
        return false;
    return writeIndexObjectUnlocked(path, root);
}

}  // namespace library_detail

using library_detail::readIndexObject;
using library_detail::writeIndexObject;

void MapLibrary::reload()
{
    bool lockedOk = false;
    bool corrupted = false;
    const QJsonObject nextRoot = library_detail::readIndexObjectWithStatus(indexPath(), &lockedOk, &corrupted);
    if (!lockedOk || corrupted)
        return;  // 读锁超时或索引损坏时保留现有内存视图，避免界面误变空

    const QString dir = libraryDir();
    m_items.clear();
    m_root = nextRoot;
    m_loadedFiles.clear();
    m_loadedCategories.clear();
    for (const auto& val : m_root.value("entries").toArray()) {
        const QString fileKey = val.toObject().value("file").toString();
        if (!fileKey.isEmpty())
            m_loadedFiles.insert(fileKey);
    }
    for (const auto& val : m_root.value("categories").toArray()) {
        const QString catId = val.toObject().value("id").toString().trimmed().toLower();
        if (!catId.isEmpty())
            m_loadedCategories.insert(catId);
    }

    m_categories.clear();
    if (m_root.contains("categories") && m_root.value("categories").isArray()) {
        const auto catsArray = m_root.value("categories").toArray();
        for (const auto& val : catsArray) {
            if (val.isObject()) {
                const auto obj = val.toObject();
                const QString id = obj.value("id").toString().trimmed().toLower();
                const QString name = obj.value("name").toString().trimmed();
                if (!id.isEmpty() && !name.isEmpty()) {
                    m_categories.append({ id, name });
                }
            } else if (val.isString()) {
                const QString name = val.toString().trimmed();
                if (!name.isEmpty()) {
                    m_categories.append({ name.toLower(), name });
                }
            }
        }
    }
    if (m_categories.isEmpty()) {
        m_categories = defaultCategories();
    }
    bool hasOther = false;
    for (const auto& cat : m_categories) {
        if (cat.id == QLatin1String("other")) {
            hasOther = true;
            break;
        }
    }
    if (!hasOther) {
        m_categories.append({ QStringLiteral("other"), QStringLiteral("Other") });
    }

    QHash<QString, QJsonObject> byFile;
    const auto entries = m_root.value("entries").toArray();
    for (const auto& value : entries) {
        const auto object = value.toObject();
        const QString file = object.value("file").toString();
        if (!file.isEmpty())
            byFile.insert(file, object);
    }

    QDir directory(dir);
    QStringList files;
    if (directory.exists()) {
        const auto suffixes = archiveSuffixes();
        files = directory.entryList(QDir::Files | QDir::Readable, QDir::Name);
        files.erase(std::remove_if(files.begin(), files.end(),
                                   [&suffixes](const QString& name) {
                                       return !suffixes.contains(QFileInfo(name).suffix().toLower());
                                   }),
                    files.end());
    }

    // 「已安装」：拿每个地图实例的 map.json 解析出压缩包，按文件名对上
    QHash<QString, QStringList> installed;
    if (APPLICATION != nullptr && APPLICATION->instances() != nullptr) {
        auto* instances = APPLICATION->instances();
        for (int i = 0; i < instances->count(); ++i) {
            auto* instance = instances->at(i);
            if (instance == nullptr)
                continue;
            const QString metaPath = FS::PathCombine(instance->instanceRoot(), MapMeta::fileName());
            if (!QFile::exists(metaPath))
                continue;
            const auto meta = MapMeta::load(instance->instanceRoot());
            const QString archive = MapRepository::resolveArchivePath(meta);
            if (archive.isEmpty())
                continue;
            installed[QFileInfo(archive).fileName()].append(instance->id());
        }
    }

    auto categoryExists = [this](const QString& id) {
        return std::any_of(m_categories.begin(), m_categories.end(), [&](const CategoryInfo& c) {
            return c.id == id;
        });
    };

    for (const auto& file : files) {
        LibraryItem item;
        if (byFile.contains(file)) {
            item = itemFromJson(byFile.value(file), dir);
            if (!categoryExists(item.category))
                item.category = QStringLiteral("other");
        } else {
            // 目录里有、索引里没有：当成新图，归 other，等玩家拖到合适的分类
            item.file = file;
            item.path = FS::PathCombine(dir, file);
            item.category = QStringLiteral("other");
            item.bytes = QFileInfo(item.path).size();
        }
        if (item.bytes <= 0)
            item.bytes = QFileInfo(item.path).size();
        item.installedInstances = installed.value(file);
        item.installed = !item.installedInstances.isEmpty();
        m_items.append(item);
    }

    // 已安装的排前面，再按显示名
    std::sort(m_items.begin(), m_items.end(), [](const LibraryItem& a, const LibraryItem& b) {
        if (a.installed != b.installed)
            return a.installed;
        return a.displayName().localeAwareCompare(b.displayName()) < 0;
    });

    emit changed();
}

QString MapLibrary::categoryName(const QString& id) const
{
    const QString targetId = id.trimmed().toLower();
    for (const auto& cat : m_categories) {
        if (cat.id == targetId)
            return cat.name;
    }
    return QStringLiteral("Other");
}

QString MapLibrary::addCategory(const QString& name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return {};

    for (const auto& cat : m_categories) {
        if (cat.name.compare(trimmed, Qt::CaseInsensitive) == 0)
            return {};
    }

    QString baseId;
    for (const QChar ch : trimmed) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-'))
            baseId.append(ch.toLower());
    }
    if (baseId.isEmpty())
        baseId = QStringLiteral("cat");

    QString id = baseId;
    int suffix = 1;
    auto idExists = [this](const QString& candidate) {
        return std::any_of(m_categories.begin(), m_categories.end(), [&](const CategoryInfo& c) {
            return c.id == candidate;
        });
    };
    while (idExists(id)) {
        id = QStringLiteral("%1_%2").arg(baseId).arg(suffix++);
    }

    int insertPos = m_categories.size();
    for (int i = 0; i < m_categories.size(); ++i) {
        if (m_categories[i].id == QLatin1String("other")) {
            insertPos = i;
            break;
        }
    }
    m_categories.insert(insertPos, { id, trimmed });

    if (!saveIndex()) {
        m_categories.removeAt(insertPos);
        return {};
    }

    emit changed();
    return id;
}

bool MapLibrary::renameCategory(const QString& id, const QString& newName)
{
    const QString trimmed = newName.trimmed();
    if (trimmed.isEmpty())
        return false;

    const QString targetId = id.trimmed().toLower();
    const auto prevCategories = m_categories;
    bool found = false;
    for (auto& cat : m_categories) {
        if (cat.id == targetId) {
            cat.name = trimmed;
            found = true;
            break;
        }
    }
    if (!found)
        return false;

    if (!saveIndex()) {
        m_categories = prevCategories;
        return false;
    }

    emit changed();
    return true;
}

bool MapLibrary::deleteCategory(const QString& id)
{
    const QString targetId = id.trimmed().toLower();
    if (targetId == QLatin1String("other"))
        return false;

    int index = -1;
    for (int i = 0; i < m_categories.size(); ++i) {
        if (m_categories[i].id == targetId) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return false;

    const auto prevCategories = m_categories;
    const auto prevItems = m_items;
    const auto prevRoot = m_root;
    m_categories.removeAt(index);

    for (auto& item : m_items) {
        if (item.category == targetId)
            item.category = QStringLiteral("other");
    }

    auto entries = m_root.value("entries").toArray();
    for (int i = 0; i < entries.size(); ++i) {
        auto object = entries.at(i).toObject();
        if (object.value("category").toString().trimmed().toLower() == targetId) {
            object.insert("category", QStringLiteral("other"));
            entries.replace(i, object);
        }
    }
    m_root.insert("entries", entries);

    if (!saveIndex()) {
        m_categories = prevCategories;
        m_items = prevItems;
        m_root = prevRoot;
        return false;
    }

    emit changed();
    return true;
}

QList<LibraryItem> MapLibrary::items(const QString& categoryId) const
{
    if (categoryId.trimmed().isEmpty())
        return m_items;

    const QString targetId = categoryId.trimmed().toLower();
    QList<LibraryItem> out;
    for (const auto& item : m_items) {
        if (item.category == targetId)
            out.append(item);
    }
    return out;
}

QList<LibraryItem> MapLibrary::items(MapCategory category) const
{
    return items(categoryId(category));
}

int MapLibrary::count(const QString& categoryId) const
{
    return items(categoryId).size();
}

int MapLibrary::count(MapCategory category) const
{
    return count(categoryId(category));
}

bool MapLibrary::setCategory(const QString& file, const QString& categoryId)
{
    const QString targetId = categoryId.trimmed().toLower();
    const auto prevItems = m_items;
    const auto prevRoot = m_root;
    bool touched = false;
    for (auto& item : m_items) {
        if (item.file != file)
            continue;
        if (item.category != targetId) {
            item.category = targetId;
            touched = true;
        }
        break;
    }
    if (!touched)
        return true;

    // 把新分类写回索引；其它字段原样保留
    auto entries = m_root.value("entries").toArray();
    for (int i = 0; i < entries.size(); ++i) {
        auto object = entries.at(i).toObject();
        if (object.value("file").toString() != file)
            continue;
        object.insert("category", targetId);
        entries.replace(i, object);
    }
    m_root.insert("entries", entries);
    if (!saveIndex()) {
        m_items = prevItems;
        m_root = prevRoot;
        return false;
    }

    emit changed();
    return true;
}

bool MapLibrary::setCategory(const QString& file, MapCategory category)
{
    return setCategory(file, categoryId(category));
}

bool MapLibrary::setCategoryForItems(const QStringList& files, const QString& categoryId)
{
    if (files.isEmpty())
        return true;

    const QString targetId = categoryId.trimmed().toLower();
    const QSet<QString> wanted(files.begin(), files.end());
    const auto prevItems = m_items;
    bool touched = false;
    for (auto& item : m_items) {
        if (!wanted.contains(item.file) || item.category == targetId)
            continue;
        item.category = targetId;
        touched = true;
    }
    if (!touched)
        return true;
    if (!saveIndex()) {
        m_items = prevItems;
        return false;
    }

    emit changed();
    return true;
}

bool MapLibrary::setMapVersion(const QString& file, const QString& version)
{
    // 玩家可能写成「v1.0」或「1.0」：**存的时候去掉 v**，显示时统一加，
    // 否则同一张图会出现「v1.0」和「vv1.0」两种写法
    QString value = version.trimmed();
    if (value.startsWith(QLatin1Char('v'), Qt::CaseInsensitive))
        value.remove(0, 1);
    value = value.trimmed();

    for (auto& item : m_items) {
        if (item.file != file)
            continue;
        if (item.mapVersion == value)
            return true;
        const QString prev = item.mapVersion;
        item.mapVersion = value;
        if (!saveIndex()) {
            item.mapVersion = prev;
            return false;
        }
        emit changed();
        return true;
    }
    return false;
}

bool MapLibrary::setHallLink(const QString& file, const QString& hallSlug, bool verified)
{
    const QString slug = hallSlug.trimmed();
    const auto prevItems = m_items;
    bool touched = false;
    for (auto& item : m_items) {
        if (item.file != file)
            continue;
        // 解除关联时 verified 一并清掉，别留一个"已确认但没有目标"的状态
        const bool newVerified = slug.isEmpty() ? false : verified;
        if (item.hallSlug != slug || item.hallVerified != newVerified) {
            item.hallSlug = slug;
            item.hallVerified = newVerified;
            touched = true;
        }
        break;
    }
    if (!touched)
        return true;
    if (!saveIndex()) {
        m_items = prevItems;
        return false;
    }

    emit changed();
    return true;
}

bool MapLibrary::setVariant(const QString& file, const variant::Info& info)
{
    for (auto& item : m_items) {
        if (item.file != file)
            continue;
        const auto prev = item.variant;
        item.variant = info;
        if (!saveIndex()) {
            item.variant = prev;
            return false;
        }
        emit changed();
        return true;
    }
    return false;
}

bool MapLibrary::setEnglishName(const QString& file, const QString& englishName)
{
    for (auto& item : m_items) {
        if (item.file != file)
            continue;
        if (item.englishName == englishName)
            return true;
        const QString prev = item.englishName;
        item.englishName = englishName;
        if (!saveIndex()) {
            item.englishName = prev;
            return false;
        }
        emit changed();
        return true;
    }
    return false;
}

bool MapLibrary::setTitle(const QString& file, const QString& title)
{
    return setTitleForItems({ file }, title);
}

bool MapLibrary::setTitleForItems(const QStringList& files, const QString& title)
{
    if (files.isEmpty())
        return true;

    const QString wanted = title.trimmed();
    const QSet<QString> targets(files.begin(), files.end());
    const auto prevItems = m_items;
    bool touched = false;
    for (auto& item : m_items) {
        if (!targets.contains(item.file) || item.title == wanted)
            continue;
        item.title = wanted;
        touched = true;
    }
    if (!touched)
        return true;
    if (!saveIndex()) {
        m_items = prevItems;
        return false;
    }

    emit changed();
    return true;
}

bool MapLibrary::setDefaultVariant(const QString& file)
{
    QString key;
    for (const auto& item : m_items) {
        if (item.file == file) {
            key = item.groupKey();
            break;
        }
    }
    if (key.isEmpty())
        return false;

    const auto prevItems = m_items;
    bool touched = false;
    for (auto& item : m_items) {
        if (item.groupKey() != key)
            continue;
        const bool want = item.file == file;
        if (item.variant.isDefault != want) {
            item.variant.isDefault = want;
            touched = true;
        }
    }
    if (!touched)
        return true;
    if (!saveIndex()) {
        m_items = prevItems;
        return false;
    }

    emit changed();
    return true;
}

QList<LibraryItem> MapLibrary::groupItems(const QString& groupKeyValue) const
{
    QList<LibraryItem> result;
    for (const auto& item : m_items) {
        if (item.groupKey() == groupKeyValue)
            result << item;
    }
    return result;
}

bool MapLibrary::saveIndex()
{
    QJsonObject updatedRoot;
    const bool ok = library_detail::updateIndexObject(indexPath(), [this, &updatedRoot](QJsonObject& diskRoot) -> bool {
        // 先以磁盘最新条目为基底，避免并发写入的新增字段/条目被旧内存快照覆盖
        QHash<QString, QJsonObject> previous;
        for (const auto& value : m_root.value("entries").toArray()) {
            const auto object = value.toObject();
            previous.insert(object.value("file").toString(), object);
        }
        QList<QJsonObject> diskEntries;
        for (const auto& value : diskRoot.value("entries").toArray()) {
            const auto object = value.toObject();
            previous.insert(object.value("file").toString(), object);
            diskEntries.append(object);
        }

        QJsonArray entries;
        QSet<QString> writtenFiles;
        for (const auto& item : m_items) {
            entries.append(itemToJson(item, previous.value(item.file)));
            writtenFiles.insert(item.file);
        }
        // 保留其他进程/路径在上次加载后新增的磁盘条目（不纳入 m_loadedFiles，连续多次保存也不会被误删）
        for (const auto& diskObj : diskEntries) {
            const QString fileKey = diskObj.value("file").toString();
            if (!fileKey.isEmpty() && !writtenFiles.contains(fileKey) && !m_loadedFiles.contains(fileKey)) {
                entries.append(diskObj);
                writtenFiles.insert(fileKey);
            }
        }

        QJsonArray categoriesArray;
        QSet<QString> writtenCats;
        for (const auto& cat : m_categories) {
            QJsonObject catObj;
            catObj.insert("id", cat.id);
            catObj.insert("name", cat.name);
            categoriesArray.append(catObj);
            writtenCats.insert(cat.id);
        }
        for (const auto& value : diskRoot.value("categories").toArray()) {
            const auto catObj = value.toObject();
            const QString id = catObj.value("id").toString().trimmed().toLower();
            if (!id.isEmpty() && !writtenCats.contains(id) && !m_loadedCategories.contains(id)) {
                categoriesArray.append(catObj);
                writtenCats.insert(id);
            }
        }

        diskRoot.insert("schema", 1);
        diskRoot.insert("categories", categoriesArray);
        diskRoot.insert("entries", entries);
        diskRoot.insert("updatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        updatedRoot = diskRoot;
        return true;
    });
    if (ok) {
        m_root = updatedRoot;
        m_loadedFiles.clear();
        for (const auto& item : m_items) {
            if (!item.file.isEmpty())
                m_loadedFiles.insert(item.file);
        }
        m_loadedCategories.clear();
        for (const auto& cat : m_categories) {
            if (!cat.id.isEmpty())
                m_loadedCategories.insert(cat.id);
        }
    }
    return ok;
}

}  // namespace maps
