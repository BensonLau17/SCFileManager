// SCFileManager - 公共工具实现
// SPDX-License-Identifier: MIT
#include "scm.h"

#include <QFileInfo>
#include <QLocale>
#include <QMutex>
#include <QTextStream>

#include <cstdarg>
#include <cstdio>

namespace {

bool g_debug = qEnvironmentVariableIsSet("SCM_DEBUG");
QMutex g_logMutex;

// 把 GLib 分配的 C 字符串转成 QString 并释放原内存。
// 所有权转移：调用后 s 不可再用。
QString byteArrayToString(char *s)
{
    if (s == nullptr) {
        return QString();
    }
    const QString out = QString::fromUtf8(s);
    g_free(s);
    return out;
}

} // namespace

namespace scm {

// 开关调试日志。启动时由 --debug 置位。
void setDebug(bool on)
{
    g_debug = on;
}

// 当前是否输出调试日志。
bool debugEnabled()
{
    return g_debug;
}

// 输出调试日志到 stderr，带 [scfm] 前缀。
// 加互斥锁，因为工作线程与界面线程都会调用。
void log(const char *fmt, ...)
{
    if (!g_debug) {
        return;
    }
    QMutexLocker locker(&g_logMutex);
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[scfm] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

// 路径转 URI。已含 "://" 的输入视为 URI 原样返回。
QString toUri(const QString &pathOrUri)
{
    if (pathOrUri.isEmpty()) {
        return QString();
    }
    if (pathOrUri.contains(QLatin1String("://"))) {
        return pathOrUri;
    }
    GFile *f = g_file_new_for_path(pathOrUri.toUtf8().constData());
    if (f == nullptr) {
        return pathOrUri;
    }
    const QString uri = byteArrayToString(g_file_get_uri(f));
    g_object_unref(f);
    return uri.isEmpty() ? pathOrUri : uri;
}

// 判断是否本地文件 URI（file:// 开头）。
bool isLocalUri(const QString &uri)
{
    return uri.startsWith(QLatin1String("file://"));
}

// URI 转可读路径。本地文件给路径，回收站给“回收站”，
// 其余远程位置无法取路径时原样返回 URI。
QString toDisplayPath(const QString &uri)
{
    if (uri.isEmpty()) {
        return QString();
    }
    if (uri == QLatin1String("trash:///")) {
        return QStringLiteral("回收站");
    }
    GFile *f = g_file_new_for_uri(uri.toUtf8().constData());
    if (f == nullptr) {
        return uri;
    }
    char *path = g_file_get_path(f);
    g_object_unref(f);
    if (path != nullptr) {
        const QString out = QString::fromUtf8(path);
        g_free(path);
        return out;
    }
    return uri;
}

// 取上级目录 URI。已是根时返回空串。
QString uriParent(const QString &uri)
{
    GFile *f = g_file_new_for_uri(uri.toUtf8().constData());
    if (f == nullptr) {
        return QString();
    }
    GFile *p = g_file_get_parent(f);
    g_object_unref(f);
    if (p == nullptr) {
        return QString();
    }
    const QString out = byteArrayToString(g_file_get_uri(p));
    g_object_unref(p);
    return out;
}

// 取 URI 的最后一段名称。
QString uriBaseName(const QString &uri)
{
    GFile *f = g_file_new_for_uri(uri.toUtf8().constData());
    if (f == nullptr) {
        return QString();
    }
    const QString out = byteArrayToString(g_file_get_basename(f));
    g_object_unref(f);
    return out;
}

// 在目录 URI 下解析相对名，得到子项 URI。
QString uriJoin(const QString &dirUri, const QString &name)
{
    GFile *dir = g_file_new_for_uri(dirUri.toUtf8().constData());
    if (dir == nullptr) {
        return QString();
    }
    GFile *child = g_file_resolve_relative_path(dir, name.toUtf8().constData());
    g_object_unref(dir);
    if (child == nullptr) {
        return QString();
    }
    const QString out = byteArrayToString(g_file_get_uri(child));
    g_object_unref(child);
    return out;
}

// 回收站根 URI。
QString trashUri()
{
    return QStringLiteral("trash:///");
}

// 字节数转可读大小。1024 进制，不足 10 时保留两位小数。
QString formatSize(quint64 bytes)
{
    static const char *units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 5) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    return QStringLiteral("%1 %2")
        .arg(QLocale().toString(value, 'f', value < 10.0 ? 2 : (value < 100.0 ? 1 : 0)))
        .arg(QLatin1String(units[unit]));
}

// Unix 秒转本地化短格式时间。0 或负值显示 “-”。
QString formatTime(qint64 unixSeconds)
{
    if (unixSeconds <= 0) {
        return QStringLiteral("-");
    }
    const QDateTime dt = QDateTime::fromSecsSinceEpoch(unixSeconds);
    return QLocale().toString(dt, QLocale::ShortFormat);
}

// unix 权限位转 rwx 字符串。mode 为 0 时显示 “-”。
QString formatMode(quint32 mode)
{
    if (mode == 0) {
        return QStringLiteral("-");
    }
    QString out;
    static const char *rwx[] = {"---", "--x", "-w-", "-wx", "r--", "r-x", "rw-", "rwx"};
    out += QLatin1String(rwx[(mode >> 6) & 7]);
    out += QLatin1String(rwx[(mode >> 3) & 7]);
    out += QLatin1String(rwx[mode & 7]);
    return out;
}

// 按名称取主题图标；主名取不到时试 fallback，两者都没有则返回空图标。
QIcon themedIcon(const QString &name, const QString &fallback)
{
    if (!name.isEmpty()) {
        const QIcon icon = QIcon::fromTheme(name);
        if (!icon.isNull()) {
            return icon;
        }
    }
    if (!fallback.isEmpty()) {
        const QIcon icon = QIcon::fromTheme(fallback);
        if (!icon.isNull()) {
            return icon;
        }
    }
    return QIcon();
}

// 从 GFileInfo 解析图标，三级回退：
// 1. GIcon —— 主题图标逐个试别名，或文件图标取路径
// 2. content-type 的通用图标名
// 3. 按是否目录给 folder / text-x-generic
QIcon iconForInfo(GFileInfo *info)
{
    if (info == nullptr) {
        return themedIcon(QStringLiteral("text-x-generic"));
    }
    GIcon *gicon = g_file_info_get_icon(info);
    if (gicon != nullptr) {
        if (G_IS_THEMED_ICON(gicon)) {
            const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(gicon));
            if (names != nullptr) {
                // 主题里可能只装了排在后面的别名，逐个尝试。
                for (int i = 0; names[i] != nullptr; ++i) {
                    const QIcon icon = QIcon::fromTheme(QString::fromUtf8(names[i]));
                    if (!icon.isNull()) {
                        return icon;
                    }
                }
            }
        } else if (G_IS_FILE_ICON(gicon)) {
            GFile *file = g_file_icon_get_file(G_FILE_ICON(gicon));
            char *path = file != nullptr ? g_file_get_path(file) : nullptr;
            if (path != nullptr) {
                const QIcon icon(QString::fromUtf8(path));
                g_free(path);
                if (!icon.isNull()) {
                    return icon;
                }
            }
        }
    }
    const char *contentType = g_file_info_get_content_type(info);
    if (contentType != nullptr) {
        char *desc = g_content_type_get_generic_icon_name(contentType);
        if (desc != nullptr) {
            const QIcon icon = themedIcon(QString::fromUtf8(desc),
                                          QStringLiteral("text-x-generic"));
            g_free(desc);
            if (!icon.isNull()) {
                return icon;
            }
        }
    }
    const bool isDir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    return themedIcon(isDir ? QStringLiteral("folder") : QStringLiteral("text-x-generic"));
}

// 从 Entry 解析图标，供视图显示。顺序：iconName → 目录 → MIME 通用名 → 文本图标。
QIcon iconForEntry(const Entry &e)
{
    if (!e.iconName.isEmpty()) {
        const QIcon icon = themedIcon(e.iconName);
        if (!icon.isNull()) {
            return icon;
        }
    }
    if (e.isDir) {
        return themedIcon(QStringLiteral("folder"));
    }
    if (!e.mime.isEmpty()) {
        char *generic = g_content_type_get_generic_icon_name(e.mime.toUtf8().constData());
        if (generic != nullptr) {
            const QIcon icon = themedIcon(QString::fromUtf8(generic),
                                          QStringLiteral("text-x-generic"));
            g_free(generic);
            if (!icon.isNull()) {
                return icon;
            }
        }
    }
    return themedIcon(QStringLiteral("text-x-generic"));
}

// 在目录内找一个不重名的名称：原名已存在时依次尝试 “原名 (2)”、“原名 (3)”……
// 最多试 1000 次，避免目录里堆满同名项时无限循环。
QString uniqueName(const QString &dirUri, const QString &base)
{
    GFile *dir = g_file_new_for_uri(dirUri.toUtf8().constData());
    if (dir == nullptr) {
        return base;
    }
    QString candidate = base;
    for (int i = 1; i < 1000; ++i) {
        GFile *child = g_file_resolve_relative_path(dir, candidate.toUtf8().constData());
        const bool exists = child != nullptr && g_file_query_exists(child, nullptr);
        if (child != nullptr) {
            g_object_unref(child);
        }
        if (!exists) {
            break;
        }
        candidate = QStringLiteral("%1 (%2)").arg(base).arg(i + 1);
    }
    g_object_unref(dir);
    return candidate;
}

// 把 GFileInfo 转成 Entry。info 所有权归调用方。
// 每个可选属性都先用 g_file_info_has_attribute 判断：未请求的属性直接读会
// 触发 GIO critical 并返回空值。
Entry entryFromInfo(GFileInfo *info, GFile *parent)
{
    Entry e;
    if (info == nullptr) {
        return e;
    }
    // 未请求的属性不能直接读，GIO 会打印 critical 并返回空值。
    const char *display = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME)
                              ? g_file_info_get_display_name(info)
                              : nullptr;
    const char *name = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_NAME)
                           ? g_file_info_get_name(info)
                           : nullptr;
    e.name = QString::fromUtf8(display != nullptr ? display : (name != nullptr ? name : ""));

    if (parent != nullptr && name != nullptr) {
        GFile *child = g_file_resolve_relative_path(parent, name);
        if (child != nullptr) {
            e.uri = byteArrayToString(g_file_get_uri(child));
            g_object_unref(child);
        }
    }

    e.isDir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    e.isSymlink = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK)
                  && g_file_info_get_is_symlink(info);
    const bool hidden = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN)
                        && g_file_info_get_is_hidden(info);
    const bool backup = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_BACKUP)
                        && g_file_info_get_is_backup(info);
    e.isHidden = hidden || backup;
    e.size = static_cast<quint64>(g_file_info_get_size(info));
    e.mode = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_MODE);
    e.isExecutable = (e.mode & 0111) != 0;

    const char *mtime = nullptr;
    Q_UNUSED(mtime);
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_MODIFIED)) {
        e.mtime = static_cast<qint64>(
            g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED));
    }

    const char *ct = g_file_info_get_content_type(info);
    if (ct != nullptr) {
        e.mime = QString::fromUtf8(ct);
        char *desc = g_content_type_get_description(ct);
        if (desc != nullptr) {
            e.typeDesc = QString::fromUtf8(desc);
            g_free(desc);
        }
    }
    if (e.typeDesc.isEmpty()) {
        e.typeDesc = e.isDir ? QStringLiteral("文件夹") : QStringLiteral("文件");
    }

    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET)) {
        const char *target = g_file_info_get_symlink_target(info);
        if (target != nullptr) {
            e.symlinkTarget = QString::fromUtf8(target);
        }
    }

    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH)) {
        const char *orig = g_file_info_get_attribute_byte_string(
            info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
        if (orig != nullptr) {
            e.origPath = QString::fromUtf8(orig);
        }
    }

    GIcon *gicon = g_file_info_get_icon(info);
    if (gicon != nullptr && G_IS_THEMED_ICON(gicon)) {
        const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(gicon));
        if (names != nullptr && names[0] != nullptr) {
            e.iconName = QString::fromUtf8(names[0]);
        }
    }
    if (e.iconName.isEmpty()) {
        e.iconName = e.isDir ? QStringLiteral("folder") : QStringLiteral("text-x-generic");
    }
    return e;
}

} // namespace scm
