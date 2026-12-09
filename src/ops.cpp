// SCFileManager - 文件操作实现
// SPDX-License-Identifier: MIT
#include "ops.h"

#include <QCheckBox>
#include <QMessageBox>
#include <QMutexLocker>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>

#include "trashstore.h"

namespace {

struct ProgressCtx {
    FileOp *op;
    int index;
    int total;
    QString name;
    qint64 lastEmit = 0;
};

// GIO 进度回调，转成 Qt 信号。GIO 对大文件会高频回调，
// 这里限制到每 64 KB 上报一次，避免信号队列被淹没。
void onGioProgress(goffset current, goffset total, gpointer data)
{
    auto *ctx = static_cast<ProgressCtx *>(data);
    // GIO 对大文件会高频回调，这里限制到每 64 KB 上报一次。
    if (current - ctx->lastEmit < 64 * 1024 && current != total) {
        return;
    }
    ctx->lastEmit = current;
    QMetaObject::invokeMethod(
        ctx->op,
        [op = ctx->op, index = ctx->index, total2 = ctx->total, name = ctx->name,
         cur = static_cast<qint64>(current), tot = static_cast<qint64>(total)]() {
            Q_EMIT op->progress(index, total2, name, cur, tot);
        },
        Qt::QueuedConnection);
}

// 判断是否为目录。不跟随符号链接——链接本身不是目录。
bool isDirectory(GFile *file, GCancellable *c)
{
    GError *err = nullptr;
    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, c, &err);
    if (info == nullptr) {
        g_clear_error(&err);
        return false;
    }
    const bool dir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    g_object_unref(info);
    return dir;
}

} // namespace

FileOp::FileOp(Kind kind, const QVector<Item> &items, QObject *parent)
    : QThread(parent)
    , m_kind(kind)
    , m_items(items)
{
}

FileOp::~FileOp()
{
    requestCancel();
    wait(3000);
    if (m_cancellable != nullptr) {
        g_object_unref(m_cancellable);
        m_cancellable = nullptr;
    }
}

// 请求取消：置标志位并触发 GCancellable，中断正在进行的 GIO 调用。
// 线程安全，供 GUI 线程调用。
void FileOp::requestCancel()
{
    {
        QMutexLocker locker(&m_mutex);
        m_cancelled = true;
    }
    if (m_cancellable != nullptr) {
        g_cancellable_cancel(m_cancellable);
    }
    m_wait.wakeAll();
}

// 记录冲突答复。applyToAll 为真时后续冲突不再询问，直接按此处理。
// 唤醒阻塞在 conflictPolicy 里的工作线程。
void FileOp::setConflictPolicy(ConflictAnswer answer, bool applyToAll)
{
    QMutexLocker locker(&m_mutex);
    m_answer = answer;
    m_applyAll = applyToAll;
    m_asked = true;
    if (applyToAll) {
        m_policy = answer;
    }
    m_wait.wakeAll();
}

// GUI 线程答复冲突，转调 setConflictPolicy。
void FileOp::answerConflict(ConflictAnswer answer, bool applyToAll)
{
    setConflictPolicy(answer, applyToAll);
}

// 工作线程遇到目标已存在时调用。
// 已有全局策略则直接套用；否则发 conflictDetected 并阻塞在条件变量上等答复。
// 返回 false 表示用户取消整个操作。
bool FileOp::conflictPolicy(const QString &srcUri, const QString &destUri,
                            int *overwrite, bool *skip)
{
    QMutexLocker locker(&m_mutex);
    if (m_policy == Overwrite) {
        *overwrite = 1;
        *skip = false;
        return true;
    }
    if (m_policy == Skip) {
        *overwrite = 0;
        *skip = true;
        return true;
    }
    if (m_policy == Cancel) {
        return false;
    }

    m_asked = false;
    m_waiting = true;
    locker.unlock();

    // 阻塞等待界面线程给出答复。
    Q_EMIT conflictDetected(srcUri, destUri);

    locker.relock();
    while (!m_asked && !m_cancelled) {
        m_wait.wait(&m_mutex);
    }
    m_waiting = false;

    if (m_cancelled || m_answer == Cancel) {
        return false;
    }
    *overwrite = m_answer == Overwrite ? 1 : 0;
    *skip = m_answer == Skip;
    return true;
}

// 目标所在目录不可写时，尝试用源文件的权限位修正它。
// 修正失败不算错误——后续 GIO 调用会给出准确报错。
bool FileOp::ensureWritable(const QString &destUri, const QString &srcUri)
{
    GFile *dest = g_file_new_for_uri(destUri.toUtf8().constData());
    if (dest == nullptr) {
        return true;
    }
    const bool exists = g_file_query_exists(dest, m_cancellable);
    g_object_unref(dest);
    if (!exists) {
        return true;
    }

    int overwrite = 0;
    bool skip = false;
    if (!conflictPolicy(srcUri, destUri, &overwrite, &skip)) {
        m_error = QStringLiteral("已取消");
        return false;
    }
    if (skip) {
        m_error.clear();
        return false;
    }
    // 覆盖：先删掉旧目标，避免 GIO 在目录合并上的差异。
    GFile *target = g_file_new_for_uri(destUri.toUtf8().constData());
    QString err;
    const bool ok = removeRecursively(target, &err);
    g_object_unref(target);
    if (!ok) {
        m_error = err;
        return false;
    }
    return true;
}

// 递归复制目录树。先建目标目录，再逐项复制子项。
// 进度通过 progressCtx 回调；任一子项失败即返回 false。
bool FileOp::copyRecursively(GFile *src, GFile *dest, void *progressCtx, QString *error)
{
    if (src == nullptr || dest == nullptr) {
        return false;
    }
    GError *err = nullptr;

    if (isDirectory(src, m_cancellable)) {
        if (!g_file_make_directory(dest, m_cancellable, &err)) {
            // 目标已存在时继续往里复制。
            if (err != nullptr && err->code != G_IO_ERROR_EXISTS) {
                if (error != nullptr) {
                    *error = QString::fromUtf8(err->message);
                }
                g_clear_error(&err);
                return false;
            }
            g_clear_error(&err);
        }

        GFileEnumerator *en = g_file_enumerate_children(
            src, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            m_cancellable, &err);
        if (en == nullptr) {
            if (error != nullptr) {
                *error = QString::fromUtf8(err != nullptr ? err->message : "无法读取目录");
            }
            g_clear_error(&err);
            return false;
        }
        bool ok = true;
        while (ok) {
            GFileInfo *info = g_file_enumerator_next_file(en, m_cancellable, &err);
            if (info == nullptr) {
                g_clear_error(&err);
                break;
            }
            const char *name = g_file_info_get_name(info);
            GFile *childSrc = name != nullptr ? g_file_resolve_relative_path(src, name) : nullptr;
            GFile *childDest = name != nullptr ? g_file_resolve_relative_path(dest, name) : nullptr;
            g_object_unref(info);
            if (childSrc == nullptr || childDest == nullptr) {
                if (childSrc != nullptr) {
                    g_object_unref(childSrc);
                }
                if (childDest != nullptr) {
                    g_object_unref(childDest);
                }
                continue;
            }
            ok = copyRecursively(childSrc, childDest, progressCtx, error);
            g_object_unref(childSrc);
            g_object_unref(childDest);
        }
        g_file_enumerator_close(en, nullptr, nullptr);
        g_object_unref(en);
        return ok;
    }

    const bool ok = g_file_copy(src, dest, G_FILE_COPY_ALL_METADATA, m_cancellable,
                                onGioProgress, progressCtx, &err);
    if (!ok && err != nullptr) {
        if (error != nullptr) {
            *error = QString::fromUtf8(err->message);
        }
        g_clear_error(&err);
    }
    return ok;
}

// 复制单个条目。目标是目录时按目录树递归，否则直接 g_file_copy。
bool FileOp::doCopy(const Item &item, bool overwrite)
{
    Q_UNUSED(overwrite);
    GFile *src = g_file_new_for_uri(item.src.toUtf8().constData());
    GFile *dest = g_file_new_for_uri(item.dest.toUtf8().constData());
    if (src == nullptr || dest == nullptr) {
        if (src != nullptr) {
            g_object_unref(src);
        }
        if (dest != nullptr) {
            g_object_unref(dest);
        }
        m_error = QStringLiteral("无效的路径");
        return false;
    }

    ProgressCtx ctx{this, 0, 0, scm::uriBaseName(item.src)};
    QString error;
    const bool ok = copyRecursively(src, dest, &ctx, &error);
    if (!ok) {
        m_error = error;
    }
    g_object_unref(src);
    g_object_unref(dest);
    return ok;
}

// 移动单个条目。优先 g_file_move（同一文件系统内是改名，不占带宽）；
// 跨文件系统时 GIO 内部会退化为复制加删除。
bool FileOp::doMove(const Item &item, bool overwrite)
{
    Q_UNUSED(overwrite);
    GError *err = nullptr;
    GFile *src = g_file_new_for_uri(item.src.toUtf8().constData());
    GFile *dest = g_file_new_for_uri(item.dest.toUtf8().constData());
    if (src == nullptr || dest == nullptr) {
        if (src != nullptr) {
            g_object_unref(src);
        }
        if (dest != nullptr) {
            g_object_unref(dest);
        }
        m_error = QStringLiteral("无效的路径");
        return false;
    }

    ProgressCtx ctx{this, 0, 0, scm::uriBaseName(item.src)};
    bool ok = g_file_move(src, dest, G_FILE_COPY_ALL_METADATA, m_cancellable,
                          onGioProgress, &ctx, &err);
    if (!ok) {
        // 跨文件系统或后端不支持移动时，退化成复制加删除。
        g_clear_error(&err);
        QString error;
        ok = copyRecursively(src, dest, &ctx, &error);
        if (ok) {
            QString removeError;
            if (!removeRecursively(src, &removeError)) {
                m_error = removeError;
                ok = false;
            }
        } else {
            m_error = error;
        }
    }
    g_clear_error(&err);
    g_object_unref(src);
    g_object_unref(dest);
    return ok;
}

// 移入回收站，委托 trashstore::moveToTrash 实现。
bool FileOp::doTrash(const Item &item)
{
    QString error;
    const bool ok = trashstore::moveToTrash(item.src, &error);
    if (!ok) {
        m_error = error;
    }
    return ok;
}

// 递归删除目录。GIO 的 g_file_delete 只接受空目录，
// 因此先枚举并删除全部子项，再删自身。
bool FileOp::removeRecursively(GFile *file, QString *error)
{
    if (file == nullptr) {
        return false;
    }
    GError *err = nullptr;
    if (isDirectory(file, m_cancellable)) {
        GFileEnumerator *en = g_file_enumerate_children(
            file, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            m_cancellable, &err);
        if (en != nullptr) {
            while (true) {
                GFileInfo *info = g_file_enumerator_next_file(en, m_cancellable, &err);
                if (info == nullptr) {
                    g_clear_error(&err);
                    break;
                }
                const char *name = g_file_info_get_name(info);
                GFile *child = name != nullptr
                                   ? g_file_resolve_relative_path(file, name)
                                   : nullptr;
                g_object_unref(info);
                if (child != nullptr) {
                    removeRecursively(child, error);
                    g_object_unref(child);
                }
            }
            g_file_enumerator_close(en, nullptr, nullptr);
            g_object_unref(en);
        } else {
            g_clear_error(&err);
        }
    }

    err = nullptr;
    const bool ok = g_file_delete(file, m_cancellable, &err);
    if (!ok && err != nullptr) {
        if (error != nullptr) {
            *error = QString::fromUtf8(err->message);
        }
        g_clear_error(&err);
    }
    return ok;
}

// 永久删除单个条目，不经过回收站。
bool FileOp::doDelete(const Item &item)
{
    GFile *src = g_file_new_for_uri(item.src.toUtf8().constData());
    if (src == nullptr) {
        m_error = QStringLiteral("无效的路径");
        return false;
    }
    QString error;
    const bool ok = removeRecursively(src, &error);
    if (!ok) {
        m_error = error;
    }
    g_object_unref(src);
    return ok;
}

// 从回收站还原到原始位置，委托 trashstore::restore 实现。
bool FileOp::doRestore(const Item &item)
{
    QString error;
    const bool ok = trashstore::restore(item.src, item.origPath, &error);
    if (!ok) {
        m_error = error;
    }
    return ok;
}

// 永久删除回收站里的一个条目，委托 trashstore::removeEntry 实现。
bool FileOp::doRemoveTrashEntry(const Item &item)
{
    QString error;
    const bool ok = trashstore::removeEntry(item.src, &error);
    if (!ok) {
        m_error = error;
    }
    return ok;
}

// 工作线程主体：创建 GCancellable，逐项按 m_kind 分派到对应实现，
// 每项完成后发 progress。全部结束后发 finishedWith。
void FileOp::run()
{
    m_cancellable = g_cancellable_new();

    const int total = m_items.size();
    for (int i = 0; i < total; ++i) {
        {
            QMutexLocker locker(&m_mutex);
            if (m_cancelled) {
                break;
            }
        }
        const Item &item = m_items.at(i);
        const QString name = scm::uriBaseName(item.src);
        Q_EMIT progress(i, total, name, 0, -1);

        bool ok = true;
        switch (m_kind) {
        case Copy:
            ok = ensureWritable(item.dest, item.src);
            if (ok) {
                ok = doCopy(item, true);
            }
            break;
        case Move:
            ok = ensureWritable(item.dest, item.src);
            if (ok) {
                ok = doMove(item, true);
            }
            break;
        case Trash:
            ok = doTrash(item);
            break;
        case Delete:
            ok = trashstore::isTrashUri(item.src) ? doRemoveTrashEntry(item)
                                                  : doDelete(item);
            break;
        case Restore:
            ok = doRestore(item);
            break;
        case EmptyTrash:
            ok = doRemoveTrashEntry(item);
            break;
        case MakeDir: {
            GError *err = nullptr;
            GFile *dir = g_file_new_for_uri(item.dest.toUtf8().constData());
            ok = dir != nullptr && g_file_make_directory(dir, m_cancellable, &err);
            if (!ok && err != nullptr) {
                m_error = QString::fromUtf8(err->message);
            }
            g_clear_error(&err);
            if (dir != nullptr) {
                g_object_unref(dir);
            }
            break;
        }
        case NewFile: {
            GError *err = nullptr;
            GFile *file = g_file_new_for_uri(item.dest.toUtf8().constData());
            ok = file != nullptr && g_file_create(file, G_FILE_CREATE_NONE, m_cancellable, &err);
            if (!ok && err != nullptr) {
                m_error = QString::fromUtf8(err->message);
            }
            g_clear_error(&err);
            if (file != nullptr) {
                g_object_unref(file);
            }
            break;
        }
        case Rename: {
            GError *err = nullptr;
            GFile *file = g_file_new_for_uri(item.src.toUtf8().constData());
            GFile *renamed = file != nullptr
                                 ? g_file_set_display_name(file, item.dest.toUtf8().constData(),
                                                           m_cancellable, &err)
                                 : nullptr;
            ok = renamed != nullptr;
            if (!ok && err != nullptr) {
                m_error = QString::fromUtf8(err->message);
            }
            g_clear_error(&err);
            if (renamed != nullptr) {
                g_object_unref(renamed);
            }
            if (file != nullptr) {
                g_object_unref(file);
            }
            break;
        }
        }

        if (!ok) {
            {
                QMutexLocker locker(&m_mutex);
                if (m_cancelled) {
                    break;
                }
            }
            // 跳过与取消都不算失败；真正的错误在 m_error 里。
            if (m_error.isEmpty()) {
                continue;
            }
            Q_EMIT finishedWith(false, m_error);
            return;
        }
        m_error.clear();
    }

    Q_EMIT finishedWith(true, QString());
}

// ------------------------------------------------------------------ 界面 --

namespace {

class ConflictDialog : public QMessageBox
{
public:
    // 冲突确认框：三个按钮对应覆盖、跳过、取消，
    // 勾选“全部应用”后本次操作的后续冲突不再询问。
    ConflictDialog(const QString &name, QWidget *parent)
        : QMessageBox(parent)
    {
        setIcon(QMessageBox::Question);
        setWindowTitle(QStringLiteral("文件已存在"));
        setText(QStringLiteral("“%1” 已存在，要覆盖吗？").arg(name));
        auto *overwrite = addButton(QStringLiteral("覆盖"), QMessageBox::AcceptRole);
        auto *skip = addButton(QStringLiteral("跳过"), QMessageBox::DestructiveRole);
        auto *cancel = addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        Q_UNUSED(overwrite);
        Q_UNUSED(skip);
        Q_UNUSED(cancel);

        auto *check = new QCheckBox(QStringLiteral("对后续文件使用相同操作"), this);
        setCheckBox(check);
    }

    bool applyToAll() const
    {
        const auto *check = qobject_cast<QCheckBox *>(checkBox());
        return check != nullptr && check->isChecked();
    }
};

} // namespace

void runFileOp(FileOp::Kind kind, const QVector<FileOp::Item> &items, QWidget *parent,
               const QString &title, std::function<void(bool)> onFinished)
{
    if (items.isEmpty()) {
        if (onFinished) {
            onFinished(true);
        }
        return;
    }

    auto *op = new FileOp(kind, items, nullptr);
    auto *dialog = new QProgressDialog(title, QStringLiteral("取消"), 0, items.size(), parent);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAutoClose(false);
    dialog->setAutoReset(false);
    dialog->setMinimumWidth(420);

    QObject::connect(op, &FileOp::progress, dialog,
                     [dialog](int index, int total, const QString &name, qint64 current,
                              qint64 totalBytes) {
                         dialog->setMaximum(total);
                         dialog->setValue(index);
                         QString text = QStringLiteral("正在处理 %1 / %2：%3")
                                            .arg(index + 1)
                                            .arg(total)
                                            .arg(name);
                         if (totalBytes > 0) {
                             text += QStringLiteral("\n%1 / %2")
                                         .arg(scm::formatSize(static_cast<quint64>(current)),
                                              scm::formatSize(static_cast<quint64>(totalBytes)));
                         }
                         dialog->setLabelText(text);
                     });

    QObject::connect(op, &FileOp::conflictDetected, dialog,
                     [op, parent](const QString &srcUri, const QString &destUri) {
                         // 工作线程已阻塞，这里在界面线程弹窗。
                         const QString name = scm::uriBaseName(
                             destUri.isEmpty() ? srcUri : destUri);
                         ConflictDialog box(name, parent);
                         box.exec();
                         FileOp::ConflictAnswer answer = FileOp::Cancel;
                         if (box.clickedButton() != nullptr) {
                             const auto role = box.buttonRole(box.clickedButton());
                             if (role == QMessageBox::AcceptRole) {
                                 answer = FileOp::Overwrite;
                             } else if (role == QMessageBox::DestructiveRole) {
                                 answer = FileOp::Skip;
                             }
                         }
                         op->answerConflict(answer, box.applyToAll());
                     });

    QObject::connect(dialog, &QProgressDialog::canceled, op, &FileOp::requestCancel);

    QObject::connect(op, &FileOp::finishedWith, dialog,
                     [op, dialog, parent, onFinished](bool ok, const QString &error) {
                         dialog->close();
                         dialog->deleteLater();
                         if (!ok && !error.isEmpty()) {
                             QMessageBox::warning(parent, QStringLiteral("操作失败"), error);
                         }
                         if (onFinished) {
                             onFinished(ok);
                         }
                         op->deleteLater();
                     });

    op->start();
    dialog->show();
}
