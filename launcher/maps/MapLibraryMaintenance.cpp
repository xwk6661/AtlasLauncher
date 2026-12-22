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
namespace library_detail {
QJsonObject readIndexObject(const QString& path);
bool writeIndexObject(const QString& path, const QJsonObject& root);
bool updateIndexObject(const QString& path, const std::function<bool(QJsonObject&)>& mutator);
}  // namespace library_detail

using library_detail::updateIndexObject;

int MapLibrary::applyHallLinkEdits(const QList<HallLinkEdit>& edits, QString* error)
{
    if (edits.isEmpty())
        return 0;

    QHash<QString, HallLinkEdit> byFile;
    for (const auto& edit : edits) {
        if (!edit.file.isEmpty())
            byFile.insert(edit.file, edit);
    }
    if (byFile.isEmpty())
        return 0;

    // 同一把锁覆盖整轮「读-改-写」，防止并发持旧快照覆盖
    int touched = 0;
    bool unreadable = false;
    const bool written = updateIndexObject(indexPath(), [&](QJsonObject& root) {
        if (!root.contains(QStringLiteral("entries")) && !m_items.isEmpty()) {
            // 读不出来（被占用 / 损坏）时宁可不动：写回去会把 categories 与未知字段整段丢掉
            unreadable = true;
            return false;
        }
        auto entries = root.value("entries").toArray();

        for (int i = 0; i < entries.size(); ++i) {
            auto object = entries.at(i).toObject();
            const QString file = object.value("file").toString();
            const auto it = byFile.constFind(file);
            if (it == byFile.constEnd())
                continue;

            const QString slug = it->hallSlug.trimmed();
            // 解除关联时 verified 一并清掉，与 setHallLink() 保持同一语义
            const bool verified = !slug.isEmpty() && it->verified;
            const auto oldHall = object.value("hall").toObject();
            if (oldHall.value("slug").toString() == slug && oldHall.value("verified").toBool() == verified)
                continue;  // 值没变就不算改动，避免无谓写盘

            if (slug.isEmpty()) {
                object.remove("hall");
            } else {
                QJsonObject hall;
                hall.insert("slug", slug);
                hall.insert("verified", verified);
                object.insert("hall", hall);
            }
            entries.replace(i, object);
            ++touched;
        }

        if (touched == 0)
            return false;

        root.insert("entries", entries);
        root.insert("updatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        return true;
    });

    if (unreadable) {
        if (error != nullptr)
            *error = tr("索引读不出来，未写入任何改动：%1").arg(indexPath());
        return 0;
    }
    if (touched == 0)
        return 0;
    if (!written) {
        if (error != nullptr)
            *error = tr("索引写入失败：%1").arg(indexPath());
        return 0;
    }

    // 内存态同步：调用方通常在返回后才 refresh()，这里先改掉，
    // 免得"刚确认完、列表里还是未确认"这一瞬间被玩家看到
    for (auto& item : m_items) {
        const auto it = byFile.constFind(item.file);
        if (it == byFile.constEnd())
            continue;
        const QString slug = it->hallSlug.trimmed();
        item.hallSlug = slug;
        item.hallVerified = !slug.isEmpty() && it->verified;
    }
    emit changed();
    return touched;
}

int MapLibrary::unverifiedHallLinkCount() const
{
    int count = 0;
    for (const auto& item : m_items) {
        if (!item.hallSlug.isEmpty() && !item.hallVerified)
            ++count;
    }
    return count;
}

void MapLibrary::rememberImported(const QString& archivePath, const QString& mcVersion, const QString& englishName,
                                  const QString& chineseName, const QString& hallSlug, const variant::Info& info,
                                  bool hallVerified)
{
    const QString file = QFileInfo(archivePath).fileName();
    if (file.isEmpty())
        return;

    const bool ok = updateIndexObject(indexPath(), [&](QJsonObject& root) {
        auto entries = root.value("entries").toArray();

        // 导入时玩家明确选过的关联/语言，优先级高于已有值（但分类与中文名仍然只在空时补）
        const auto writeIdentity = [&](QJsonObject& object) {
            if (!hallSlug.isEmpty()) {
                const QJsonObject existingHall = object.value("hall").toObject();
                const bool alreadyVerified =
                    existingHall.value("slug").toString() == hallSlug && existingHall.value("verified").toBool(false);
                QJsonObject hall;
                hall.insert("slug", hallSlug);
                // 预选 ≠ 确认：自动候选只写 false，但绝不把已人工确认的同条目降级回 false
                hall.insert("verified", hallVerified || alreadyVerified);
                object.insert("hall", hall);
            }
            if (!info.isEmpty())
                object.insert("variant", info.toJson());
        };

        bool found = false;
        for (int i = 0; i < entries.size(); ++i) {
            auto object = entries.at(i).toObject();
            if (object.value("file").toString() != file)
                continue;
            found = true;
            // 只补空字段：玩家手改过的分类/中文名不能被导入流程覆盖
            if (object.value("mcVersion").toString().isEmpty() && !mcVersion.isEmpty())
                object.insert("mcVersion", mcVersion);
            if (object.value("englishName").toString().isEmpty() && !englishName.isEmpty())
                object.insert("englishName", englishName);
            if (object.value("chineseName").toString().isEmpty() && !chineseName.isEmpty())
                object.insert("chineseName", chineseName);
            writeIdentity(object);
            entries.replace(i, object);
            break;
        }
        if (!found) {
            QJsonObject object;
            object.insert("file", file);
            object.insert("category", categoryId(MapCategory::Other));
            object.insert("mcVersion", mcVersion);
            object.insert("englishName", englishName);
            object.insert("chineseName", chineseName);
            object.insert("mapVersion", QString());
            object.insert("note", QString());
            object.insert("bytes", static_cast<double>(QFileInfo(archivePath).size()));
            object.insert("addedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
            writeIdentity(object);
            entries.append(object);
        }

        root.insert("schema", 1);
        root.insert("entries", entries);
        root.insert("updatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        return true;
    });
    if (!ok)
        qWarning() << "MapLibrary: 写索引失败" << indexPath();
}

bool MapLibrary::removeItems(const QStringList& files, QString* error)
{
    if (files.isEmpty())
        return true;

    const QSet<QString> targets(files.begin(), files.end());

    // 先整批体检：只要有一个还挂着实例，就一条都不动（不做"删一半"）
    for (const auto& item : m_items) {
        if (!targets.contains(item.file) || !item.installed)
            continue;
        if (error != nullptr) {
            *error = QCoreApplication::translate("MapLibrary", "「%1」还有 %2 个实例在用（%3），"
                                                               "删掉库文件后这些实例将无法重装。\n"
                                                               "请先删除实例，或只删别的版本。")
                         .arg(item.displayName())
                         .arg(item.installedInstances.size())
                         .arg(item.installedInstances.join(QStringLiteral(", ")));
        }
        return false;
    }

    auto isSafeLeaf = [](const QString& name) -> bool {
        return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") &&
               !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) &&
               !name.contains(QLatin1Char(':')) && !name.contains(QLatin1Char('\0')) &&
               QFileInfo(name).fileName() == name;
    };
    const QString dir = libraryDir();
    const QString cleanDir = QDir::cleanPath(QDir(dir).absolutePath());
    const QString dirPrefix = cleanDir.endsWith(QLatin1Char('/')) ? cleanDir : (cleanDir + QLatin1Char('/'));
    // 先全量校验待删除项路径，再执行任何磁盘删除，避免前几项已删、后一项被拒时索引失步
    for (const auto& item : m_items) {
        if (!targets.contains(item.file))
            continue;
        if (!isSafeLeaf(item.file)) {
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "非法文件名，已拒绝删除：%1").arg(item.file);
            return false;
        }
        const QString path = QDir::cleanPath(FS::PathCombine(cleanDir, item.file));
#ifdef Q_OS_WIN
        const bool inLib = path.startsWith(dirPrefix, Qt::CaseInsensitive);
#else
        const bool inLib = path.startsWith(dirPrefix, Qt::CaseSensitive);
#endif
        if (!inLib || QFileInfo(path).isSymLink()) {
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "路径越界，已拒绝删除：%1").arg(item.file);
            return false;
        }
    }
    QStringList removed;
    for (const auto& item : m_items) {
        if (!targets.contains(item.file))
            continue;
        const QString path = QDir::cleanPath(FS::PathCombine(cleanDir, item.file));
        if (QFile::exists(path) && !QFile::remove(path)) {
            if (!removed.isEmpty()) {
                const QSet<QString> partialDrop(removed.begin(), removed.end());
                for (int i = m_items.size() - 1; i >= 0; --i) {
                    if (partialDrop.contains(m_items.at(i).file))
                        m_items.removeAt(i);
                }
                saveIndex();
                emit changed();
            }
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "删不掉文件：%1").arg(QDir::toNativeSeparators(path));
            return false;
        }
        removed << item.file;
    }

    if (removed.isEmpty()) {
        if (error != nullptr)
            *error = QCoreApplication::translate("MapLibrary", "这些条目已经不在库里了。");
        return false;
    }

    const QSet<QString> drop(removed.begin(), removed.end());
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (drop.contains(m_items.at(i).file))
            m_items.removeAt(i);
    }

    if (!saveIndex()) {
        emit changed();
        if (error != nullptr)
            *error = QCoreApplication::translate("MapLibrary", "文件已删除，但索引写不进去：%1")
                         .arg(QDir::toNativeSeparators(indexPath()));
        return false;
    }

    emit changed();
    return true;
}

int MapLibrary::autoLinkUnassigned()
{
    const auto snapshot = HallCache::load();
    if (!snapshot.isValid())
        return 0;

    QHash<QString, QString> links;  // file -> slug
    for (const auto& item : m_items) {
        if (!item.hallSlug.isEmpty())
            continue;
        HallMatchQuery query;
        query.englishName = item.englishName;
        query.chineseName = item.chineseName;
        query.fileName = item.file;
        query.mcVersion = item.mcVersion;

        const auto candidates = HallMatcher::rank(snapshot.listRows, query, 2);
        if (candidates.isEmpty())
            continue;
        const double top = candidates.first().score;
        const double second = candidates.size() > 1 ? candidates.at(1).score : 0.0;
        if (top < 0.75)
            continue;
        if (candidates.size() > 1 && (top - second) < 0.15)
            continue;
        links.insert(item.file, candidates.first().slug);
    }

    if (links.isEmpty())
        return 0;

    const auto savedItems = m_items;
    for (auto& item : m_items) {
        const auto it = links.constFind(item.file);
        if (it == links.constEnd())
            continue;
        item.hallSlug = it.value();
        item.hallVerified = false;
    }

    if (!saveIndex()) {
        qWarning() << "MapLibrary: 自动关联后写索引失败，已回滚内存状态" << indexPath();
        m_items = savedItems;
        return 0;
    }
    emit changed();
    return static_cast<int>(links.size());
}

namespace {

/// Windows 文件名里不能出现的字符：换成空格，最后把连续空格与首尾空格压掉
QString sanitizeFileBase(QString name)
{
    static const QString illegal = QStringLiteral("<>:\"/\\|?*");
    for (const QChar ch : illegal) {
        name.replace(ch, QLatin1Char(' '));
    }
    name.replace(QRegularExpression(QStringLiteral("[\\x00-\\x1f]")), QStringLiteral(" "));
    name.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    name = name.trimmed();
    // Windows 不允许文件名以点或空格结尾
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        name.chop(1);
    if (name.size() > 120)
        name = name.left(120).trimmed();
    const QString upper = name.section(QLatin1Char('.'), 0, 0).toUpper();
    if (upper == QLatin1String("CON") || upper == QLatin1String("PRN") || upper == QLatin1String("AUX") ||
        upper == QLatin1String("NUL") ||
        (upper.size() == 4 && (upper.startsWith(QLatin1String("COM")) || upper.startsWith(QLatin1String("LPT"))) &&
         upper.at(3) >= QLatin1Char('1') && upper.at(3) <= QLatin1Char('9'))) {
        name.prepend(QLatin1Char('_'));
    }
    return name;
}

QString variantSuffix(const variant::Info& info)
{
    if (info.kind != variant::Kind::Localized)
        return {};
    if (!info.label.trimmed().isEmpty())
        return QStringLiteral("（%1）").arg(info.label.trimmed());
    switch (info.language) {
        case variant::Language::SimplifiedChinese:
            return QStringLiteral("（简中）");
        case variant::Language::TraditionalChinese:
            return QStringLiteral("（繁中）");
        default:
            return {};
    }
}

}  // namespace

int MapLibrary::normalizeFileNames(QString* error)
{
    const QString dir = libraryDir();

    struct Plan {
        int index = -1;
        QString from;
        QString to;
    };
    QList<Plan> plans;
    QSet<QString> used;  // 已占用的目标名（小写比较，Windows 不区分大小写）

    for (int i = 0; i < m_items.size(); ++i) {
        const auto& item = m_items.at(i);
        // 资源包不参与规范命名：实例的 `options.txt` 是按**文件名**（`file/<名字>`）引用它的，
        // 而这里只回写 `map.json` 的路径，没有任何地方会去改 options.txt ——
        // 改名等于把已经启用的汉化包静默关掉（游戏里只是"变回英文"）。
        // 真要改名，得连每个实例的 options.txt 一起改，那是另一档改动。
        if (item.variant.delivery == variant::Delivery::ResourcePack)
            continue;
        QString base = item.englishName.trimmed();
        if (base.isEmpty())
            base = item.chineseName.trimmed();
        if (base.isEmpty())
            base = QFileInfo(item.file).completeBaseName();

        QString stem;
        if (!item.mcVersion.trimmed().isEmpty())
            stem += QStringLiteral("[%1]").arg(item.mcVersion.trimmed());
        stem += sanitizeFileBase(base);
        if (!item.mapVersion.trimmed().isEmpty())
            stem += QStringLiteral(" ") + sanitizeFileBase(item.mapVersion);
        stem += variantSuffix(item.variant);
        if (stem.isEmpty())
            continue;

        const QString suffix = QFileInfo(item.file).suffix();
        QString target = suffix.isEmpty() ? stem : stem + QLatin1Char('.') + suffix;

        // 同名（含与别人撞名）就加序号，别覆盖
        QString unique = target;
        int n = 2;
#ifdef Q_OS_WIN
        constexpr Qt::CaseSensitivity kFsCase = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity kFsCase = Qt::CaseSensitive;
#endif
        while (used.contains(unique.toLower()) ||
               (QFile::exists(FS::PathCombine(dir, unique)) &&
                FS::PathCombine(dir, unique).compare(FS::PathCombine(dir, item.file), kFsCase) != 0)) {
            const QString numbered = suffix.isEmpty()
                                         ? QStringLiteral("%1 (%2)").arg(stem).arg(n)
                                         : QStringLiteral("%1 (%2).%3").arg(stem).arg(n).arg(suffix);
            unique = numbered;
            ++n;
        }
        used.insert(unique.toLower());

        if (unique != item.file)
            plans.append({ i, item.file, unique });
    }

    if (plans.isEmpty())
        return 0;

    auto isSafeLeaf = [](const QString& name) -> bool {
        return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") &&
               !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) &&
               !name.contains(QLatin1Char(':')) && !name.contains(QLatin1Char('\0')) &&
               QFileInfo(name).fileName() == name;
    };
    struct CompletedRename {
        int index = -1;
        QString from;
        QString to;
        QString fromPath;
        QString toPath;
    };
    QList<CompletedRename> completed;
    bool failedRename = false;
    for (const auto& plan : plans) {
        if (!isSafeLeaf(plan.from) || !isSafeLeaf(plan.to)) {
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "非法文件名，已拒绝改名：%1 → %2")
                             .arg(plan.from, plan.to);
            failedRename = true;
            break;
        }
        const QString from = FS::PathCombine(dir, plan.from);
        const QString to = FS::PathCombine(dir, plan.to);
        if (!QFile::rename(from, to)) {
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "改名失败：%1 → %2")
                             .arg(QDir::toNativeSeparators(from), QDir::toNativeSeparators(to));
            failedRename = true;
            break;
        }

        m_items[plan.index].file = plan.to;
        m_items[plan.index].path = to;
        completed.append({ plan.index, plan.from, plan.to, from, to });
    }

    int renamed = completed.size();
    auto rollbackCompleted = [&]() {
        for (int i = completed.size() - 1; i >= 0; --i) {
            const auto& c = completed.at(i);
            if (QFile::rename(c.toPath, c.fromPath)) {
                m_items[c.index].file = c.from;
                m_items[c.index].path = c.fromPath;
                --renamed;
            }
        }
    };
    if (failedRename && renamed > 0) {
        rollbackCompleted();
        emit changed();
        return renamed;
    }
    if (renamed > 0) {
        const bool indexSaved = saveIndex();
        if (!indexSaved) {
            // 索引写入失败：回滚已改名的文件与内存条目（此时尚未改写实例 map.json，不会产生悬空路径）
            rollbackCompleted();
            if (error != nullptr)
                *error = QCoreApplication::translate("MapLibrary", "索引写不进去，已尝试回滚改名：%1")
                             .arg(QDir::toNativeSeparators(indexPath()));
        } else if (APPLICATION != nullptr && APPLICATION->instances() != nullptr) {
            // 索引落盘成功后，再同步更新实例侧 map.json 里的来源归档路径。
            // 注意：c.fromPath 已被改名移走，Qt 的 QFileInfo::operator== 在文件不存在时恒返回 false，
            // 必须按规范化绝对路径字符串比对（Windows 下不区分大小写）。
            auto samePath = [](const QString& a, const QString& b) {
                const QString na = QDir::cleanPath(QFileInfo(a).absoluteFilePath());
                const QString nb = QDir::cleanPath(QFileInfo(b).absoluteFilePath());
#ifdef Q_OS_WIN
                return na.compare(nb, Qt::CaseInsensitive) == 0;
#else
                return na == nb;
#endif
            };
            auto* instances = APPLICATION->instances();
            for (int i = 0; i < instances->count(); ++i) {
                auto* instance = instances->at(i);
                if (instance == nullptr)
                    continue;
                const QString root = instance->instanceRoot();
                if (!QFile::exists(FS::PathCombine(root, MapMeta::fileName())))
                    continue;
                QString loadError;
                auto meta = MapMeta::load(root, &loadError);
                if (!loadError.isEmpty())
                    continue;
                bool touched = false;
                for (const auto& c : completed) {
                    if (!meta.archive.libraryCopy.isEmpty() && samePath(meta.archive.libraryCopy, c.fromPath)) {
                        meta.archive.libraryCopy = c.toPath;
                        touched = true;
                    }
                    if (!meta.archive.path.isEmpty() && samePath(meta.archive.path, c.fromPath)) {
                        meta.archive.path = c.toPath;
                        touched = true;
                    }
                }
                if (touched) {
                    QString saveError;
                    if (!meta.save(root, &saveError))
                        qWarning() << "MapLibrary: 改名后写 map.json 失败" << root << saveError;
                }
            }
        }
        emit changed();
    }
    return renamed;
}

}  // namespace maps
