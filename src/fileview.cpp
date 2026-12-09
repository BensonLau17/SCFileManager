// SCFileManager - 文件视图实现
// SPDX-License-Identifier: MIT
#include "fileview.h"

#include <QDrag>
#include <QHeaderView>
#include <QMimeData>
#include <QVBoxLayout>
#include <QMouseEvent>
#include <QUrl>

#include "filemodel.h"

namespace {

// 内部拖放标记：区分“本程序内拖动”与外部文件拖入。
const char *kInternalMime = "application/x-scfilemanager-paths";

// 两种视图各自实现拖放，逻辑统一交给 FileView。
class DetailView : public QTreeView
{
public:
    explicit DetailView(DropHost *host, QWidget *parent = nullptr)
        : QTreeView(parent)
        , m_host(host)
    {
    }

protected:
    void startDrag(Qt::DropActions supported) override
    {
        QMimeData *mime = m_host->createDragMime(selectedIndexes());
        if (mime == nullptr) {
            return;
        }
        QDrag *drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->exec(supported, Qt::MoveAction);
    }
    void dragEnterEvent(QDragEnterEvent *event) override { m_host->handleDragEnter(event); }
    void dragMoveEvent(QDragMoveEvent *event) override { m_host->handleDragMove(event); }
    void dropEvent(QDropEvent *event) override { m_host->handleDrop(event); }

private:
    DropHost *m_host;
};

// 图标视图。与 DetailView 共用同一套拖放处理（都转发给 DropHost），
// 只有视图类型与拖拽启动的默认动作不同。
class IconView : public QListView
{
public:
    explicit IconView(DropHost *host, QWidget *parent = nullptr)
        : QListView(parent)
        , m_host(host)
    {
    }

protected:
    void startDrag(Qt::DropActions supported) override
    {
        QMimeData *mime = m_host->createDragMime(selectedIndexes());
        if (mime == nullptr) {
            return;
        }
        QDrag *drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->exec(supported, Qt::MoveAction);
    }
    void dragEnterEvent(QDragEnterEvent *event) override { m_host->handleDragEnter(event); }
    void dragMoveEvent(QDragMoveEvent *event) override { m_host->handleDragMove(event); }
    void dropEvent(QDropEvent *event) override { m_host->handleDrop(event); }

private:
    DropHost *m_host;
};

} // namespace

FileView::FileView(QWidget *parent)
    : QWidget(parent)
    , m_stack(new QStackedWidget(this))
    , m_tree(new DetailView(this, m_stack))
    , m_list(new IconView(this, m_stack))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_stack);

    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setAllColumnsShowFocus(true);
    m_tree->setSortingEnabled(false);
    m_tree->setEditTriggers(QAbstractItemView::SelectedClicked
                            | QAbstractItemView::EditKeyPressed);
    m_tree->header()->setSectionsMovable(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_tree->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_tree->header()->setDefaultSectionSize(140);

    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setWordWrap(true);
    m_list->setSpacing(12);
    m_list->setEditTriggers(QAbstractItemView::SelectedClicked
                            | QAbstractItemView::EditKeyPressed);

    m_stack->addWidget(m_tree);
    m_stack->addWidget(m_list);

    connectView(m_tree);
    connectView(m_list);

    connect(m_tree->header(), &QHeaderView::sectionClicked, this,
            [this](int section) {
                Qt::SortOrder order = Qt::AscendingOrder;
                if (m_model != nullptr && m_model->sortColumn() == section
                    && m_model->sortOrder() == Qt::AscendingOrder) {
                    order = Qt::DescendingOrder;
                }
                Q_EMIT sortRequested(section, order);
            });
}

// 给视图接上激活、选中变化、右键菜单与表头排序信号。
// 两种视图共用一份连接逻辑，切换视图模式时无需重连。
void FileView::connectView(QAbstractItemView *view)
{
    view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view->setDragEnabled(true);
    view->setAcceptDrops(true);
    view->setDropIndicatorShown(true);
    view->setDragDropMode(QAbstractItemView::DragDrop);
    view->setDefaultDropAction(Qt::MoveAction);
    view->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(view, &QAbstractItemView::activated, this, [this](const QModelIndex &index) {
        if (m_model == nullptr || !index.isValid()) {
            return;
        }
        const Entry e = m_model->entryAt(index.row());
        if (e.isValid()) {
            Q_EMIT activated(e.uri, e.isDir);
        }
    });
    connect(view, &QAbstractItemView::customContextMenuRequested, this,
            [this, view](const QPoint &pos) {
                Q_EMIT contextMenuRequested(view->viewport()->mapToGlobal(pos));
            });
}

void FileView::setModel(FileModel *model)
{
    m_model = model;
    m_tree->setModel(model);
    m_list->setModel(model);
    if (model != nullptr) {
        // 列宽要在模型装上之后设置，表头此时才有对应的节。
        m_tree->setColumnWidth(FileModel::NameColumn, 320);
        m_tree->setColumnWidth(FileModel::SizeColumn, 110);
        m_tree->setColumnWidth(FileModel::TypeColumn, 160);
        m_tree->setColumnWidth(FileModel::ModifiedColumn, 170);
        m_tree->setColumnHidden(FileModel::LocationColumn, !model->isSearchMode());

        // 选择模型随 setModel 重建，连接必须放在这里。
        for (QAbstractItemView *view : {static_cast<QAbstractItemView *>(m_tree),
                                        static_cast<QAbstractItemView *>(m_list)}) {
            if (view->selectionModel() == nullptr) {
                continue;
            }
            connect(view->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                    [this]() { Q_EMIT selectionChanged(); });
        }

        connect(model, &FileModel::directoryLoaded, this, [this](const QString &, int) {
            if (m_model != nullptr) {
                m_tree->setColumnHidden(FileModel::LocationColumn,
                                        !m_model->isSearchMode());
            }
            Q_EMIT selectionChanged();
        });
    }
}

// 切换详细列表与图标视图。两种视图共享同一个模型，切换不重新加载目录。
void FileView::setViewMode(ViewMode mode)
{
    m_mode = mode;
    m_stack->setCurrentWidget(mode == DetailMode ? static_cast<QWidget *>(m_tree)
                                                 : static_cast<QWidget *>(m_list));
}

void FileView::setIconSize(int size)
{
    m_iconSize = size;
    m_tree->setIconSize(QSize(size, size));
    const int grid = size + 56;
    m_list->setIconSize(QSize(size + 16, size + 16));
    m_list->setGridSize(QSize(grid + 40, grid + 40));
}

QModelIndexList FileView::selectedIndexes() const
{
    QModelIndexList out;
    const QAbstractItemView *view = m_mode == DetailMode
                                        ? static_cast<QAbstractItemView *>(m_tree)
                                        : static_cast<QAbstractItemView *>(m_list);
    const QModelIndexList sel = view->selectionModel()->selectedIndexes();
    for (const QModelIndex &idx : sel) {
        if (idx.column() == 0) {
            out.append(idx);
        }
    }
    return out;
}

QStringList FileView::selectedUris() const
{
    QStringList uris;
    if (m_model == nullptr) {
        return uris;
    }
    for (const QModelIndex &idx : selectedIndexes()) {
        const Entry e = m_model->entryAt(idx.row());
        if (e.isValid()) {
            uris.append(e.uri);
        }
    }
    return uris;
}

QVector<Entry> FileView::selectedEntries() const
{
    QVector<Entry> out;
    if (m_model == nullptr) {
        return out;
    }
    for (const QModelIndex &idx : selectedIndexes()) {
        const Entry e = m_model->entryAt(idx.row());
        if (e.isValid()) {
            out.append(e);
        }
    }
    return out;
}

QString FileView::currentUri() const
{
    if (m_model == nullptr) {
        return QString();
    }
    const QAbstractItemView *view = m_mode == DetailMode
                                        ? static_cast<QAbstractItemView *>(m_tree)
                                        : static_cast<QAbstractItemView *>(m_list);
    const QModelIndex idx = view->currentIndex();
    if (!idx.isValid()) {
        return QString();
    }
    return m_model->entryAt(idx.row()).uri;
}

bool FileView::hasSelection() const
{
    return !selectedIndexes().isEmpty();
}

void FileView::selectUri(const QString &uri)
{
    if (m_model == nullptr) {
        return;
    }
    const int row = m_model->rowOf(uri);
    if (row < 0) {
        return;
    }
    const QModelIndex idx = m_model->index(row, 0);
    QAbstractItemView *view = m_mode == DetailMode
                                  ? static_cast<QAbstractItemView *>(m_tree)
                                  : static_cast<QAbstractItemView *>(m_list);
    view->setCurrentIndex(idx);
    view->scrollTo(idx, QAbstractItemView::EnsureVisible);
}

void FileView::selectAll()
{
    QAbstractItemView *view = m_mode == DetailMode
                                  ? static_cast<QAbstractItemView *>(m_tree)
                                  : static_cast<QAbstractItemView *>(m_list);
    view->selectAll();
}

void FileView::clearSelection()
{
    QAbstractItemView *view = m_mode == DetailMode
                                  ? static_cast<QAbstractItemView *>(m_tree)
                                  : static_cast<QAbstractItemView *>(m_list);
    view->clearSelection();
}

// 对当前项启动原地重命名编辑。
void FileView::startRename()
{
    QAbstractItemView *view = m_mode == DetailMode
                                  ? static_cast<QAbstractItemView *>(m_tree)
                                  : static_cast<QAbstractItemView *>(m_list);
    const QModelIndex idx = view->currentIndex();
    if (idx.isValid()) {
        view->edit(idx.sibling(idx.row(), 0));
    }
}

void FileView::setFocusToView()
{
    QAbstractItemView *view = m_mode == DetailMode
                                  ? static_cast<QAbstractItemView *>(m_tree)
                                  : static_cast<QAbstractItemView *>(m_list);
    view->setFocus();
}

QMimeData *FileView::createDragMime(const QModelIndexList &indexes)
{
    if (m_model == nullptr || indexes.isEmpty()) {
        return nullptr;
    }
    QStringList uris;
    for (const QModelIndex &idx : indexes) {
        const Entry e = m_model->entryAt(idx.row());
        if (e.isValid()) {
            uris.append(e.uri);
        }
    }
    if (uris.isEmpty()) {
        return nullptr;
    }

    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString &uri : uris) {
        urls.append(QUrl(uri));
    }
    mime->setUrls(urls);
    mime->setData(QLatin1String(kInternalMime), uris.join(QLatin1Char('\n')).toUtf8());
    return mime;
}

// 取鼠标位置对应的放置目标：指向目录条目时是该目录，否则是当前目录。
// 这是拖放能"拖进子目录"的关键。
QString FileView::targetUriAt(const QPoint &viewportPos) const
{
    if (m_model == nullptr) {
        return QString();
    }
    const QAbstractItemView *view = m_mode == DetailMode
                                        ? static_cast<QAbstractItemView *>(m_tree)
                                        : static_cast<QAbstractItemView *>(m_list);
    const QModelIndex idx = view->indexAt(viewportPos);
    if (idx.isValid()) {
        const Entry e = m_model->entryAt(idx.row());
        if (e.isValid() && e.isDir) {
            return e.uri;
        }
    }
    return m_model->directory();
}

void FileView::handleDragEnter(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void FileView::handleDragMove(QDragMoveEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

// 放下：优先读内部 MIME（跨标签页拖放，保留原始 URI），
// 否则退回标准 URL 列表。目标由 targetUriAt 解析。
void FileView::handleDrop(QDropEvent *event)
{
    if (!event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    const QString target = targetUriAt(event->position().toPoint());
    if (target.isEmpty()) {
        event->ignore();
        return;
    }

    QStringList uris;
    if (event->mimeData()->hasFormat(QLatin1String(kInternalMime))) {
        const QString raw = QString::fromUtf8(
            event->mimeData()->data(QLatin1String(kInternalMime)));
        uris = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    } else {
        const QList<QUrl> urls = event->mimeData()->urls();
        for (const QUrl &u : urls) {
            uris.append(u.toString());
        }
    }
    if (uris.isEmpty()) {
        event->ignore();
        return;
    }

    const Qt::DropAction action = event->dropAction() == Qt::IgnoreAction
                                      ? event->proposedAction()
                                      : event->dropAction();
    event->acceptProposedAction();
    Q_EMIT filesDropped(uris, target, action);
}
