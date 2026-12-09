// SCFileManager - 公共声明与 GIO/Qt 桥接工具
// SPDX-License-Identifier: MIT
#ifndef SCM_H
#define SCM_H

#include <QDateTime>
#include <QIcon>
#include <QString>
#include <QStringList>

#include <gio/gio.h>

#define SCM_VERSION "1.0.0"
#define SCM_APP_ID "org.sciencelinux.SCFileManager"
#define SCM_SERVICE_PATH "/org/sciencelinux/SCFileManager"
#define SCM_BINARY_NAME "SCFileManager"

// 目录项属性，模型、视图与文件操作共用同一份数据。
struct Entry {
    QString name;           // 显示名
    QString uri;            // 完整 URI
    bool isDir = false;
    bool isSymlink = false;
    bool isHidden = false;
    bool isExecutable = false;
    quint64 size = 0;
    qint64 mtime = 0;       // Unix 秒
    quint32 mode = 0;       // unix::mode
    QString mime;           // content-type
    QString typeDesc;       // 本地化类型描述
    QString iconName;       // 主题图标名
    QString symlinkTarget;
    QString origPath;       // 回收站条目：原始路径

    bool isValid() const { return !uri.isEmpty(); }
};

Q_DECLARE_METATYPE(Entry)

namespace scm {

// 路径与 URI 互转。输入既可以是本地路径也可以是 URI。
QString toUri(const QString &pathOrUri);
QString toDisplayPath(const QString &uri);
bool isLocalUri(const QString &uri);
QString uriParent(const QString &uri);
QString uriBaseName(const QString &uri);
QString uriJoin(const QString &dirUri, const QString &name);

// 回收站根 URI（trash:///）。
QString trashUri();

// 展示用格式化。
QString formatSize(quint64 bytes);
QString formatTime(qint64 unixSeconds);
QString formatMode(quint32 mode);

// 图标解析：优先 GIcon，其次按 MIME 回退。
QIcon iconForInfo(GFileInfo *info);
QIcon iconForEntry(const Entry &e);
QIcon themedIcon(const QString &name, const QString &fallback = QString());

// 目录内不重名的新名称，例如 “新建文件夹 (2)”。
QString uniqueName(const QString &dirUri, const QString &base);

// 把 GFileInfo 转成 Entry；info 所有权归调用方。
Entry entryFromInfo(GFileInfo *info, GFile *parent);

// 调试日志，仅在 SCM_DEBUG=1 或 --debug 时输出。
void setDebug(bool on);
bool debugEnabled();
void log(const char *fmt, ...) G_GNUC_PRINTF(1, 2);

} // namespace scm

#endif // SCM_H
