// SCFileManager - 目录模型
// SPDX-License-Identifier: MIT
#ifndef FILEMODEL_H
#define FILEMODEL_H

#include <QAbstractTableModel>
#include <QVector>
#include <atomic>

#include "scm.h"

// 目录内容的表格模型。枚举在后台线程里用 GIO 同步接口完成，
// 结果通过队列信号回到界面线程，避免阻塞事件循环。
class FileModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column {
        NameColumn = 0,
        SizeColumn,
        TypeColumn,
        ModifiedColumn,
        LocationColumn,
        ColumnCount
    };

    enum Role {
        UriRole = Qt::UserRole + 1,
        EntryRole,
        IsDirRole,
        SortRole
    };

    explicit FileModel(QObject *parent = nullptr);
    ~FileModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value,
                 int role = Qt::EditRole) override;

    void setDirectory(const QString &uri);
    QString directory() const { return m_uri; }

    // 递归搜索：把 dirUri 下名字包含 pattern 的条目平铺进模型。
    void setSearch(const QString &dirUri, const QString &pattern);
    bool isSearchMode() const { return m_searchMode; }
    QString searchPattern() const { return m_pattern; }

    const QVector<Entry> &entries() const { return m_visible; }
    Entry entryAt(int row) const;
    int rowOf(const QString &uri) const;

    void setShowHidden(bool on);
    bool showHidden() const { return m_showHidden; }

    void setNameFilter(const QString &text);
    QString nameFilter() const { return m_nameFilter; }

    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;
    int sortColumn() const { return m_sortColumn; }
    Qt::SortOrder sortOrder() const { return m_sortOrder; }

    void refresh();
    void cancel();

Q_SIGNALS:
    void directoryLoaded(const QString &uri, int count);
    void loadFailed(const QString &uri, const QString &message);
    void loadingChanged(bool loading);
    void renameRequested(const QString &uri, const QString &newName);

private Q_SLOTS:
    void applyResult(const QString &uri, const QVector<Entry> &entries, const QString &error);

private:
    void rebuild();
    void startLoad(const QString &uri, bool search, const QString &pattern);

    QString m_uri;
    QString m_pattern;
    bool m_searchMode = false;
    bool m_showHidden = false;
    QString m_nameFilter;
    int m_sortColumn = NameColumn;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;

    QVector<Entry> m_all;
    QVector<Entry> m_visible;

    GCancellable *m_cancellable = nullptr;
    quint64 m_loadToken = 0;
};

#endif // FILEMODEL_H
