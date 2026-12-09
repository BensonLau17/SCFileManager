// SCFileManager - 文件操作（复制 / 移动 / 回收站 / 删除 / 还原 / 新建 / 重命名）
// SPDX-License-Identifier: MIT
#ifndef OPS_H
#define OPS_H

#include <QMutex>
#include <QObject>
#include <QThread>
#include <QVector>
#include <QWaitCondition>
#include <functional>

#include "scm.h"

class QProgressDialog;
class QWidget;

class FileOp : public QThread
{
    Q_OBJECT

public:
    enum Kind { Copy, Move, Trash, Delete, Restore, EmptyTrash, MakeDir, NewFile, Rename };

    struct Item {
        QString src;
        QString dest;      // 目标 URI；Rename 时为新名称
        QString origPath;  // Restore 时使用
    };

    enum ConflictAnswer { Overwrite, Skip, Cancel };

    FileOp(Kind kind, const QVector<Item> &items, QObject *parent = nullptr);
    ~FileOp() override;

    void requestCancel();

    // 冲突处理：GUI 线程调用。policy 非 -1 时表示“后续全部按此处理”。
    void setConflictPolicy(ConflictAnswer answer, bool applyToAll);
    void answerConflict(ConflictAnswer answer, bool applyToAll);

Q_SIGNALS:
    void progress(int index, int total, const QString &name, qint64 current, qint64 totalBytes);
    void conflictDetected(const QString &srcUri, const QString &destUri);
    void finishedWith(bool ok, const QString &error);

protected:
    void run() override;

private:
    bool ensureWritable(const QString &destUri, const QString &srcUri);
    bool doCopy(const Item &item, bool overwrite);
    bool doMove(const Item &item, bool overwrite);
    bool doTrash(const Item &item);
    bool doDelete(const Item &item);
    bool doRestore(const Item &item);
    bool doRemoveTrashEntry(const Item &item);
    bool removeRecursively(GFile *file, QString *error);
    bool copyRecursively(GFile *src, GFile *dest, void *progressCtx, QString *error);
    bool conflictPolicy(const QString &srcUri, const QString &destUri,
                        int *overwrite, bool *skip);

    Kind m_kind;
    QVector<Item> m_items;
    GCancellable *m_cancellable = nullptr;
    QString m_error;

    QMutex m_mutex;
    QWaitCondition m_wait;
    int m_policy = -1;       // -1 表示还没有全局策略
    bool m_applyAll = false;
    bool m_waiting = false;
    ConflictAnswer m_answer = Skip;
    bool m_asked = false;
    bool m_cancelled = false;
};

// 启动一次带进度对话框的批量操作。完成后回调 ok。
void runFileOp(FileOp::Kind kind, const QVector<FileOp::Item> &items, QWidget *parent,
               const QString &title, std::function<void(bool)> onFinished = nullptr);

#endif // OPS_H
