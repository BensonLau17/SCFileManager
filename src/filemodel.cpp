// SCFileManager - 目录模型实现
// SPDX-License-Identifier: MIT
#include "filemodel.h"

#include <QCollator>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>

#include <algorithm>

#include "trashstore.h"

namespace {

const char *kAttrs =
    G_FILE_ATTRIBUTE_STANDARD_NAME ","
    G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
    G_FILE_ATTRIBUTE_STANDARD_TYPE ","
    G_FILE_ATTRIBUTE_STANDARD_SIZE ","
    G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK ","
    G_FILE_ATTRIBUTE_STANDARD_SYMLINK_TARGET ","
    G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
    G_FILE_ATTRIBUTE_STANDARD_ICON ","
    G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN ","
    G_FILE_ATTRIBUTE_STANDARD_IS_BACKUP ","
    G_FILE_ATTRIBUTE_UNIX_MODE ","
    G_FILE_ATTRIBUTE_TIME_MODIFIED ","
    G_FILE_ATTRIBUTE_ACCESS_CAN_READ ","
    G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE ","
    G_FILE_ATTRIBUTE_ACCESS_CAN_EXECUTE ","
    G_FILE_ATTRIBUTE_TRASH_ORIG_PATH;

struct LoadResult {
    QString uri;
    QVector<Entry> entries;
    QString error;
    quint64 token = 0;
};

// 后台枚举线程。每个线程只使用自己创建的 GFile 对象，不跨线程共享。
class Loader : public QThread
{
    Q_OBJECT

public:
    Loader(const QString &uri, bool search, const QString &pattern,
           GCancellable *cancellable, quint64 token, QObject *parent = nullptr)
        : QThread(parent)
        , m_uri(uri)
        , m_search(search)
        , m_pattern(pattern)
        , m_cancellable(cancellable)
        , m_token(token)
    {
    }

Q_SIGNALS:
    void finishedWith(const QString &uri, const QVector<Entry> &entries,
                      const QString &error);

protected:
    // 线程主体：按目标类型分派——回收站走 trashstore，搜索走递归遍历，
    // 其余走普通目录枚举。GFile 对象只在本线程内创建与销毁。
    void run() override
    {
        LoadResult res;
        res.uri = m_uri;
        res.token = m_token;
        if (trashstore::isTrashUri(m_uri)) {
            res.entries = trashstore::list();
        } else if (m_search) {
            collectSearch(res);
        } else {
            collectDirectory(res);
        }
        Q_EMIT finishedWith(res.uri, res.entries, res.error);
    }

private:
    bool cancelled() const
    {
        return g_cancellable_is_cancelled(m_cancellable);
    }

    void collectDirectory(LoadResult &res)
    {
        GError *err = nullptr;
        GFile *dir = g_file_new_for_uri(m_uri.toUtf8().constData());
        if (dir == nullptr) {
            res.error = QStringLiteral("无法解析位置");
            return;
        }
        GFileEnumerator *en = g_file_enumerate_children(
            dir, kAttrs, G_FILE_QUERY_INFO_NONE, m_cancellable, &err);
        if (en == nullptr) {
            res.error = QString::fromUtf8(err != nullptr ? err->message : "无法打开目录");
            g_clear_error(&err);
            g_object_unref(dir);
            return;
        }
        while (!cancelled()) {
            GFileInfo *info = g_file_enumerator_next_file(en, m_cancellable, &err);
            if (info == nullptr) {
                if (err != nullptr) {
                    res.error = QString::fromUtf8(err->message);
                    g_clear_error(&err);
                }
                break;
            }
            res.entries.append(scm::entryFromInfo(info, dir));
            g_object_unref(info);
        }
        g_file_enumerator_close(en, nullptr, nullptr);
        g_object_unref(en);
        g_object_unref(dir);
    }

    // 广度优先遍历，限制深度与结果数量，避免在超大目录树上失控。
    void collectSearch(LoadResult &res)
    {
        const int kMaxDepth = 12;
        const int kMaxResults = 20000;

        struct Item {
            QString uri;
            int depth;
        };
        QVector<Item> queue;
        queue.append({m_uri, 0});

        const QString needle = m_pattern.toCaseFolded();

        while (!queue.isEmpty() && !cancelled() && res.entries.size() < kMaxResults) {
            const Item item = queue.takeFirst();
            GError *err = nullptr;
            GFile *dir = g_file_new_for_uri(item.uri.toUtf8().constData());
            if (dir == nullptr) {
                continue;
            }
            GFileEnumerator *en = g_file_enumerate_children(
                dir, kAttrs, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, m_cancellable, &err);
            if (en == nullptr) {
                g_clear_error(&err);
                g_object_unref(dir);
                continue;
            }
            while (!cancelled()) {
                GFileInfo *info = g_file_enumerator_next_file(en, m_cancellable, &err);
                if (info == nullptr) {
                    g_clear_error(&err);
                    break;
                }
                Entry e = scm::entryFromInfo(info, dir);
                g_object_unref(info);
                if (e.name.toCaseFolded().contains(needle)) {
                    res.entries.append(e);
                    if (res.entries.size() >= kMaxResults) {
                        break;
                    }
                }
                if (e.isDir && !e.isSymlink && item.depth + 1 < kMaxDepth) {
                    queue.append({e.uri, item.depth + 1});
                }
            }
            g_file_enumerator_close(en, nullptr, nullptr);
            g_object_unref(en);
            g_object_unref(dir);
        }
    }

    QString m_uri;
    bool m_search;
    QString m_pattern;
    GCancellable *m_cancellable;
    quint64 m_token;
};

bool entryLess(const Entry &a, const Entry &b, int column, Qt::SortOrder order)
{
    // 文件夹始终排在文件之前，不受排序方向影响。
    if (a.isDir != b.isDir) {
        return a.isDir;
    }
    bool less = false;
    switch (column) {
    case FileModel::SizeColumn:
        less = a.size < b.size;
        break;
    case FileModel::TypeColumn:
        less = a.typeDesc.localeAwareCompare(b.typeDesc) < 0;
        break;
    case FileModel::ModifiedColumn:
        less = a.mtime < b.mtime;
        break;
    case FileModel::LocationColumn:
        less = scm::toDisplayPath(a.uri) < scm::toDisplayPath(b.uri);
        break;
    case FileModel::NameColumn:
    default: {
        static QCollator collator;
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        collator.setNumericMode(true);
        less = collator.compare(a.name, b.name) < 0;
        break;
    }
    }
    return order == Qt::AscendingOrder ? less : !less;
}

} // namespace

FileModel::FileModel(QObject *parent)
    : QAbstractTableModel(parent)
{
    qRegisterMetaType<Entry>("Entry");
    qRegisterMetaType<QVector<Entry>>("QVector<Entry>");
}

FileModel::~FileModel()
{
    cancel();
}

int FileModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_visible.size();
}

int FileModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant FileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size()) {
        return QVariant();
    }
    const Entry &e = m_visible.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case NameColumn:
            return e.name;
        case SizeColumn:
            return e.isDir ? QString() : scm::formatSize(e.size);
        case TypeColumn:
            return e.typeDesc;
        case ModifiedColumn:
            return scm::formatTime(e.mtime);
        case LocationColumn:
            return scm::toDisplayPath(scm::uriParent(e.uri));
        default:
            return QVariant();
        }
    case Qt::EditRole:
        return index.column() == NameColumn ? e.name : QVariant();
    case Qt::DecorationRole:
        return index.column() == NameColumn ? scm::iconForEntry(e) : QVariant();
    case Qt::ToolTipRole: {
        QString tip = QStringLiteral("%1\n%2\n%3")
                          .arg(e.name, e.typeDesc,
                               scm::toDisplayPath(scm::uriParent(e.uri)));
        if (!e.origPath.isEmpty()) {
            tip += QStringLiteral("\n原位置：%1").arg(e.origPath);
        }
        if (!e.symlinkTarget.isEmpty()) {
            tip += QStringLiteral("\n链接到：%1").arg(e.symlinkTarget);
        }
        return tip;
    }
    case Qt::TextAlignmentRole:
        if (index.column() == SizeColumn) {
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        }
        return QVariant(Qt::AlignLeft | Qt::AlignVCenter);
    case UriRole:
        return e.uri;
    case IsDirRole:
        return e.isDir;
    case EntryRole:
        return QVariant::fromValue(e);
    case SortRole:
        switch (index.column()) {
        case SizeColumn:
            return QVariant::fromValue<qulonglong>(e.size);
        case ModifiedColumn:
            return QVariant::fromValue<qlonglong>(e.mtime);
        default:
            return e.name;
        }
    default:
        return QVariant();
    }
}

QVariant FileModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return QVariant();
    }
    switch (section) {
    case NameColumn:
        return QStringLiteral("名称");
    case SizeColumn:
        return QStringLiteral("大小");
    case TypeColumn:
        return QStringLiteral("类型");
    case ModifiedColumn:
        return QStringLiteral("修改时间");
    case LocationColumn:
        return QStringLiteral("位置");
    default:
        return QVariant();
    }
}

Qt::ItemFlags FileModel::flags(const QModelIndex &index) const
{
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    if (index.isValid()) {
        f |= Qt::ItemIsDragEnabled;
        if (index.column() == NameColumn) {
            f |= Qt::ItemIsEditable;
        }
    }
    f |= Qt::ItemIsDropEnabled;
    return f;
}

bool FileModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (role != Qt::EditRole || index.column() != NameColumn || !index.isValid()) {
        return false;
    }
    const QString newName = value.toString().trimmed();
    if (newName.isEmpty() || newName.contains(QLatin1Char('/'))) {
        return false;
    }
    const Entry &e = m_visible.at(index.row());
    if (newName == e.name) {
        return false;
    }
    Q_EMIT renameRequested(e.uri, newName);
    return true;
}

// 切换到指定目录，退出搜索模式。
void FileModel::setDirectory(const QString &uri)
{
    m_searchMode = false;
    m_pattern.clear();
    startLoad(uri, false, QString());
}

// 进入搜索模式：在 dirUri 下递归查找名字含 pattern 的条目。
void FileModel::setSearch(const QString &dirUri, const QString &pattern)
{
    m_searchMode = true;
    m_pattern = pattern;
    startLoad(dirUri, true, pattern);
}

Entry FileModel::entryAt(int row) const
{
    if (row < 0 || row >= m_visible.size()) {
        return Entry();
    }
    return m_visible.at(row);
}

int FileModel::rowOf(const QString &uri) const
{
    for (int i = 0; i < m_visible.size(); ++i) {
        if (m_visible.at(i).uri == uri) {
            return i;
        }
    }
    return -1;
}

void FileModel::setShowHidden(bool on)
{
    if (m_showHidden == on) {
        return;
    }
    m_showHidden = on;
    beginResetModel();
    rebuild();
    endResetModel();
}

void FileModel::setNameFilter(const QString &text)
{
    if (m_nameFilter == text) {
        return;
    }
    m_nameFilter = text;
    beginResetModel();
    rebuild();
    endResetModel();
}

void FileModel::sort(int column, Qt::SortOrder order)
{
    m_sortColumn = column;
    m_sortOrder = order;
    beginResetModel();
    rebuild();
    endResetModel();
}

// 重新枚举当前目录（保留搜索模式与关键词）。
void FileModel::refresh()
{
    if (m_uri.isEmpty()) {
        return;
    }
    startLoad(m_uri, m_searchMode, m_pattern);
}

// 取消进行中的加载，释放 GCancellable。
void FileModel::cancel()
{
    if (m_cancellable != nullptr) {
        g_cancellable_cancel(m_cancellable);
        g_object_unref(m_cancellable);
        m_cancellable = nullptr;
    }
}

// 启动一次后台加载。先取消上一次加载，再递增 m_loadToken。
// 结果用队列连接回到界面线程，保证 applyResult 在界面线程执行。
void FileModel::startLoad(const QString &uri, bool search, const QString &pattern)
{
    cancel();
    m_uri = uri;
    ++m_loadToken;

    m_cancellable = g_cancellable_new();

    auto *loader = new Loader(uri, search, pattern, m_cancellable, m_loadToken, nullptr);
    connect(loader, &Loader::finishedWith, this, &FileModel::applyResult,
            Qt::QueuedConnection);
    connect(loader, &QThread::finished, loader, &QObject::deleteLater);

    Q_EMIT loadingChanged(true);
    loader->start();
}

void FileModel::applyResult(const QString &uri, const QVector<Entry> &entries,
                            const QString &error)
{
    // 迟到的结果（用户已经切走目录）直接丢弃。
    if (uri != m_uri) {
        return;
    }
    Q_EMIT loadingChanged(false);

    if (!error.isEmpty()) {
        beginResetModel();
        m_all.clear();
        m_visible.clear();
        endResetModel();
        scm::log("加载失败 %s：%s", m_uri.toUtf8().constData(),
                 error.toUtf8().constData());
        Q_EMIT loadFailed(uri, error);
        return;
    }

    m_all = entries;
    beginResetModel();
    rebuild();
    endResetModel();
    scm::log("已加载 %s：%d 项（过滤后 %d 项）",
             m_uri.toUtf8().constData(), m_all.size(), m_visible.size());
    Q_EMIT directoryLoaded(uri, m_visible.size());
}

// 按当前隐藏文件开关、名称过滤与排序设置，从 m_all 重算 m_visible。
// 只重算可见列表，不重新枚举目录，因此切换过滤与排序是即时的。
void FileModel::rebuild()
{
    m_visible.clear();
    m_visible.reserve(m_all.size());

    const QString filter = m_nameFilter.trimmed();
    for (const Entry &e : m_all) {
        if (!m_showHidden && e.isHidden) {
            continue;
        }
        if (!filter.isEmpty() && !e.name.contains(filter, Qt::CaseInsensitive)) {
            continue;
        }
        m_visible.append(e);
    }

    const int column = m_sortColumn;
    const Qt::SortOrder order = m_sortOrder;
    std::stable_sort(m_visible.begin(), m_visible.end(),
                     [column, order](const Entry &a, const Entry &b) {
                         return entryLess(a, b, column, order);
                     });
}

#include "filemodel.moc"
