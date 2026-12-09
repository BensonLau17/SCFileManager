// SCFileManager - 回收站存储（freedesktop Trash 规范）
// SPDX-License-Identifier: MIT
#ifndef TRASHSTORE_H
#define TRASHSTORE_H

#include <QString>
#include <QVector>

#include "scm.h"

// 直接读写 ~/.local/share/Trash，不依赖 gvfs 的 trash:// 后端。
// 目录布局遵循 freedesktop 规范，因此 gvfs 存在时两边看到的是同一份数据。
namespace trashstore {

QString trashRoot();
QString filesDir();
QString infoDir();
bool isTrashUri(const QString &uri);

// 把一个文件或目录移入回收站。成功返回 true。
bool moveToTrash(const QString &uri, QString *error);

// 列出回收站内容；origPath 与删除时间来自 info 文件。
QVector<Entry> list();

bool isEmpty();

// 从回收站还原到原始位置。
bool restore(const QString &trashUri, const QString &origPath, QString *error);

// 删除回收站里的一个条目（连同它的 info 文件）。
bool removeEntry(const QString &trashUri, QString *error);

// 清空回收站。
bool empty(QString *error);

} // namespace trashstore

#endif // TRASHSTORE_H
