// SCFileManager - 侧边栏（个人位置 / 设备 / 网络 / 书签）
// SPDX-License-Identifier: MIT
#ifndef SIDEBAR_H
#define SIDEBAR_H

#include <QTreeWidget>
#include <QVector>

#include "scm.h"

// 侧边栏。条目点击后发出 navigated(uri) 或 actionRequested(id)：
// 需要特殊处理的条目（挂载卷、连接服务器）用 action id 而不是 URI。
class SideBar : public QTreeWidget
{
    Q_OBJECT

public:
    explicit SideBar(QWidget *parent = nullptr);
    ~SideBar() override;

    void reload();

    bool addBookmark(const QString &uri, const QString &label);
    bool removeBookmark(const QString &uri);
    bool isBookmarked(const QString &uri) const;

Q_SIGNALS:
    void navigated(const QString &uri);
    void actionRequested(const QString &id, const QString &argument);
    void dropRequested(const QStringList &uris, const QString &targetUri, Qt::DropAction action);

protected:
    void dropEvent(QDropEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;

private Q_SLOTS:
    void onItemActivated(QTreeWidgetItem *item, int column);

private:
    QTreeWidgetItem *addGroup(const QString &title);
    QTreeWidgetItem *addPlace(QTreeWidgetItem *group, const QString &label,
                              const QString &icon, const QString &uri,
                              const QString &actionId = QString());
    void loadBookmarks();
    void saveBookmarks();
    QString bookmarksPath() const;
    void importGtkBookmarks();

    GVolumeMonitor *m_monitor = nullptr;
    QVector<GVolume *> m_volumes;   // 未挂载的卷，条目点击时挂载
    QTreeWidgetItem *m_bookmarkGroup = nullptr;
};

#endif // SIDEBAR_H
