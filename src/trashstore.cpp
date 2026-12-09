// SCFileManager - 回收站存储实现
// SPDX-License-Identifier: MIT
#include "trashstore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTextStream>

namespace {

// XDG 数据目录，取不到时退回 ~/.local/share。
QString dataHome()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return base.isEmpty() ? QDir::homePath() + QLatin1String("/.local/share") : base;
}

// info 文件里的 Path 需要百分号编码，这里直接取 GIO 生成的 URI 路径部分。
QString escapedPath(const QString &uri)
{
    GFile *file = g_file_new_for_uri(uri.toUtf8().constData());
    if (file == nullptr) {
        return uri;
    }
    char *full = g_file_get_uri(file);
    g_object_unref(file);
    if (full == nullptr) {
        return uri;
    }
    QString out = QString::fromUtf8(full);
    g_free(full);
    if (out.startsWith(QLatin1String("file://"))) {
        out = out.mid(7);
    }
    return out;
}

// 把 info 文件里百分号编码的路径还原成本地路径。
// 编码规则与 URI 一致，因此借 GIO 解析比自己实现更稳妥。
QString unescapePath(const QString &escaped)
{
    // 只需要还原百分号编码，交给 GIO 处理更稳妥。
    const QByteArray raw = escaped.toUtf8();
    GFile *file = g_file_new_for_uri(("file://" + escaped).toUtf8().constData());
    if (file == nullptr) {
        return QString::fromUtf8(raw);
    }
    char *path = g_file_get_path(file);
    g_object_unref(file);
    if (path == nullptr) {
        return QString::fromUtf8(raw);
    }
    const QString out = QString::fromUtf8(path);
    g_free(path);
    return out;
}

// 回收站条目对应的 .trashinfo 文件路径。
QString infoPathFor(const QString &name)
{
    return trashstore::infoDir() + QLatin1Char('/') + name + QLatin1String(".trashinfo");
}

// 写入 .trashinfo：原始路径与删除时间。
// 规范要求 Path 与 DeletionDate 两项，缺一项则 gvfs 认不出该条目。
bool writeInfo(const QString &name, const QString &origPath)
{
    QFile file(infoPathFor(name));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }
    QTextStream out(&file);
    out << "[Trash Info]\n";
    out << "Path=" << escapedPath(origPath) << "\n";
    out << "DeletionDate="
        << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-ddThh:mm:ss"))
        << "\n";
    return true;
}

// 读取 .trashinfo 的原始路径与删除时间。
// 解析出 Path 才算成功——没有原始路径的条目无法还原。
bool readInfo(const QString &name, QString *origPath, QDateTime *deleted)
{
    QFile file(infoPathFor(name));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (line.startsWith(QLatin1String("Path="))) {
            *origPath = unescapePath(line.mid(5));
        } else if (line.startsWith(QLatin1String("DeletionDate="))) {
            *deleted = QDateTime::fromString(line.mid(13),
                                             QStringLiteral("yyyy-MM-ddThh:mm:ss"));
        }
    }
    return !origPath->isEmpty();
}

} // namespace

namespace trashstore {

// 回收站根目录：$XDG_DATA_HOME/Trash。
QString trashRoot()
{
    return dataHome() + QLatin1String("/Trash");
}

// 回收站数据目录，存放被删除的文件本体。
QString filesDir()
{
    return trashRoot() + QLatin1String("/files");
}

// 回收站元数据目录，存放 .trashinfo 文件。
QString infoDir()
{
    return trashRoot() + QLatin1String("/info");
}

// 判断 URI 是否指向回收站。
bool isTrashUri(const QString &uri)
{
    return uri == QLatin1String("trash:///") || uri.startsWith(QLatin1String("trash:///"));
}

// 把文件或目录移入回收站。
// 步骤：确保目录存在 → 取不重名的条目名 → g_file_move 移动本体 → 写 info 文件。
// info 写入失败算整体失败，因为没有 info 的条目无法还原。
bool moveToTrash(const QString &uri, QString *error)
{
    QDir().mkpath(filesDir());
    QDir().mkpath(infoDir());

    const QString base = scm::uriBaseName(uri);
    if (base.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("无法确定文件名");
        }
        return false;
    }

    // 回收站里重名时追加序号，info 文件同步改名。
    QString name = base;
    for (int i = 1; i < 1000; ++i) {
        const QString candidate = filesDir() + QLatin1Char('/') + name;
        if (!QFileInfo::exists(candidate)) {
            break;
        }
        name = QStringLiteral("%1 (%2)").arg(base).arg(i);
    }

    const QString destPath = filesDir() + QLatin1Char('/') + name;
    GFile *src = g_file_new_for_uri(uri.toUtf8().constData());
    GFile *dest = g_file_new_for_path(destPath.toUtf8().constData());
    if (src == nullptr || dest == nullptr) {
        if (src != nullptr) {
            g_object_unref(src);
        }
        if (dest != nullptr) {
            g_object_unref(dest);
        }
        if (error != nullptr) {
            *error = QStringLiteral("无效的路径");
        }
        return false;
    }

    GError *err = nullptr;
    bool ok = g_file_move(src, dest, G_FILE_COPY_ALL_METADATA, nullptr, nullptr, nullptr, &err);
    if (!ok) {
        if (error != nullptr) {
            *error = QString::fromUtf8(err != nullptr ? err->message : "移动失败");
        }
        g_clear_error(&err);
        g_object_unref(src);
        g_object_unref(dest);
        return false;
    }
    g_clear_error(&err);
    g_object_unref(src);
    g_object_unref(dest);

    if (!writeInfo(name, uri)) {
        if (error != nullptr) {
            *error = QStringLiteral("无法写入回收站信息文件");
        }
        return false;
    }
    return true;
}

// 列出回收站内容。
// 每条目的 origPath 与 mtime（删除时间）取自 info 文件；取不到时保留文件自身的属性。
QVector<Entry> list()
{
    QVector<Entry> entries;
    QDir dir(filesDir());
    if (!dir.exists()) {
        return entries;
    }

    const QStringList names = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot
                                            | QDir::Hidden | QDir::System);
    for (const QString &name : names) {
        const QString path = filesDir() + QLatin1Char('/') + name;
        GFile *file = g_file_new_for_path(path.toUtf8().constData());
        if (file == nullptr) {
            continue;
        }
        GError *err = nullptr;
        GFileInfo *info = g_file_query_info(
            file,
            G_FILE_ATTRIBUTE_STANDARD_NAME ","
            G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
            G_FILE_ATTRIBUTE_STANDARD_TYPE ","
            G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ","
            G_FILE_ATTRIBUTE_STANDARD_IS_BACKUP ","
            G_FILE_ATTRIBUTE_STANDARD_SIZE ","
            G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
            G_FILE_ATTRIBUTE_STANDARD_ICON ","
            G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN ","
            G_FILE_ATTRIBUTE_UNIX_MODE ","
            G_FILE_ATTRIBUTE_TIME_MODIFIED,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &err);
        g_clear_error(&err);
        if (info == nullptr) {
            g_object_unref(file);
            continue;
        }
        Entry e = scm::entryFromInfo(info, nullptr);
        g_object_unref(info);
        g_object_unref(file);

        e.name = name;
        e.uri = scm::toUri(path);

        QString orig;
        QDateTime deleted;
        if (readInfo(name, &orig, &deleted)) {
            e.origPath = orig;
            if (deleted.isValid()) {
                e.mtime = deleted.toSecsSinceEpoch();
            }
        }
        entries.append(e);
    }
    return entries;
}

// 回收站是否为空。目录不存在视为空。
bool isEmpty()
{
    QDir dir(filesDir());
    return !dir.exists() || dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty();
}

// 从回收站还原到原始位置。
// 原始目录已被删掉时先补建父目录；成功后删除对应的 info 文件。
bool restore(const QString &trashUri, const QString &origPath, QString *error)
{
    if (origPath.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("缺少原始路径，无法还原");
        }
        return false;
    }
    GFile *src = g_file_new_for_uri(trashUri.toUtf8().constData());
    GFile *dest = g_file_new_for_path(origPath.toUtf8().constData());
    if (src == nullptr || dest == nullptr) {
        if (src != nullptr) {
            g_object_unref(src);
        }
        if (dest != nullptr) {
            g_object_unref(dest);
        }
        if (error != nullptr) {
            *error = QStringLiteral("无效的路径");
        }
        return false;
    }

    GFile *parent = g_file_get_parent(dest);
    if (parent != nullptr) {
        g_file_make_directory_with_parents(parent, nullptr, nullptr);
        g_object_unref(parent);
    }

    GError *err = nullptr;
    const bool ok = g_file_move(src, dest, G_FILE_COPY_ALL_METADATA, nullptr, nullptr,
                                nullptr, &err);
    if (!ok && error != nullptr) {
        *error = QString::fromUtf8(err != nullptr ? err->message : "还原失败");
    }
    g_clear_error(&err);
    g_object_unref(src);
    g_object_unref(dest);

    if (ok) {
        QFile::remove(infoPathFor(scm::uriBaseName(trashUri)));
    }
    return ok;
}

// 永久删除回收站里的一个条目。
// 目录需逐层递归删除——GIO 的 g_file_delete 只接受空目录。
// 递归中任一子项失败都会让整体返回 false，但已删除的部分不恢复。
bool removeEntry(const QString &trashUri, QString *error)
{
    const QString name = scm::uriBaseName(trashUri);
    GFile *file = g_file_new_for_uri(trashUri.toUtf8().constData());
    if (file == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("无效的路径");
        }
        return false;
    }

    GError *err = nullptr;
    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &err);
    const bool isDir = info != nullptr
                       && g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    if (info != nullptr) {
        g_object_unref(info);
    }
    g_clear_error(&err);

    bool ok = true;
    if (isDir) {
        // 目录需要逐层删除，GIO 的 g_file_delete 只接受空目录。
        GFileEnumerator *en = g_file_enumerate_children(
            file, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            nullptr, &err);
        if (en != nullptr) {
            while (true) {
                GFileInfo *child = g_file_enumerator_next_file(en, nullptr, &err);
                if (child == nullptr) {
                    g_clear_error(&err);
                    break;
                }
                const char *childName = g_file_info_get_name(child);
                GFile *childFile = childName != nullptr
                                       ? g_file_resolve_relative_path(file, childName)
                                       : nullptr;
                g_object_unref(child);
                if (childFile != nullptr) {
                    const QString childUri = QString::fromUtf8(
                        g_file_get_uri(childFile));
                    g_object_unref(childFile);
                    ok = removeEntry(childUri, error) && ok;
                }
            }
            g_file_enumerator_close(en, nullptr, nullptr);
            g_object_unref(en);
        } else {
            g_clear_error(&err);
        }
    }

    err = nullptr;
    if (!g_file_delete(file, nullptr, &err)) {
        ok = false;
        if (error != nullptr) {
            *error = QString::fromUtf8(err != nullptr ? err->message : "删除失败");
        }
        g_clear_error(&err);
    }
    g_object_unref(file);

    if (!name.isEmpty()) {
        QFile::remove(infoPathFor(name));
    }
    return ok;
}

// 清空回收站。逐条目调用 removeEntry，任一失败则返回 false。
bool empty(QString *error)
{
    QDir dir(filesDir());
    if (!dir.exists()) {
        return true;
    }
    const QStringList names = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot
                                            | QDir::Hidden | QDir::System);
    bool ok = true;
    for (const QString &name : names) {
        const QString path = filesDir() + QLatin1Char('/') + name;
        ok = removeEntry(scm::toUri(path), error) && ok;
    }
    return ok;
}

} // namespace trashstore
