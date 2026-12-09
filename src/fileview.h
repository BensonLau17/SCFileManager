// SCFileManager - 文件视图（详细列表 / 图标）
// SPDX-License-Identifier: MIT
#ifndef FILEVIEW_H
#define FILEVIEW_H

#include <QListView>
#include <QStackedWidget>
#include <QTreeView>
#include <QWidget>

#include "scm.h"

class FileModel;

// 视图向外部报告的拖放请求，由主窗口决定执行复制还是移动。
class DropHost
{
public:
    virtual ~DropHost() = default;
    virtual QMimeData *createDragMime(const QModelIndexList &indexes) = 0;
    virtual void handleDragEnter(QDragEnterEvent *event) = 0;
    virtual void handleDragMove(QDragMoveEvent *event) = 0;
    virtual void handleDrop(QDropEvent *event) = 0;
};

class FileView : public QWidget, public DropHost
{
    Q_OBJECT

public:
    enum ViewMode { DetailMode, IconMode };

    explicit FileView(QWidget *parent = nullptr);

    void setModel(FileModel *model);
    FileModel *model() const { return m_model; }

    ViewMode viewMode() const { return m_mode; }
    void setViewMode(ViewMode mode);

    int iconSize() const { return m_iconSize; }
    void setIconSize(int size);

    QStringList selectedUris() const;
    QVector<Entry> selectedEntries() const;
    QString currentUri() const;
    bool hasSelection() const;

    void selectUri(const QString &uri);
    void selectAll();
    void clearSelection();
    void startRename();
    void setFocusToView();

    // DropHost
    QMimeData *createDragMime(const QModelIndexList &indexes) override;
    void handleDragEnter(QDragEnterEvent *event) override;
    void handleDragMove(QDragMoveEvent *event) override;
    void handleDrop(QDropEvent *event) override;

Q_SIGNALS:
    void activated(const QString &uri, bool isDir);
    void selectionChanged();
    void contextMenuRequested(const QPoint &globalPos);
    void filesDropped(const QStringList &uris, const QString &targetUri, Qt::DropAction action);
    void sortRequested(int column, Qt::SortOrder order);

private:
    QString targetUriAt(const QPoint &viewportPos) const;
    QModelIndexList selectedIndexes() const;
    void connectView(QAbstractItemView *view);

    FileModel *m_model = nullptr;
    QStackedWidget *m_stack = nullptr;
    QTreeView *m_tree = nullptr;
    QListView *m_list = nullptr;
    ViewMode m_mode = DetailMode;
    int m_iconSize = 24;
};

#endif // FILEVIEW_H
