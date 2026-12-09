// SCFileManager - 主窗口
// SPDX-License-Identifier: MIT
#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QHash>
#include <QMainWindow>
#include <QVector>

#include "scm.h"

class QAction;
class QDockWidget;
class QLabel;
class QTabWidget;
class QToolBar;
class SideBar;
class TabPage;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    TabPage *currentTab() const;
    void openUri(const QString &uri, bool inNewTab = false);
    TabPage *newTab(const QString &uri);

    // 供 D-Bus 接口调用。
    void dbusOpen(const QStringList &uris);
    void dbusOpenAndSelect(const QString &uri, const QString &name);
    void dbusShowProperties(const QString &uri);
    void dbusShowPreferences(const QString &page);
    void dbusBulkRename(const QString &dirUri, const QStringList &names);
    void dbusActivate();

public Q_SLOTS:
    void onRenameRequested(const QString &uri, const QString &newName);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onTabChanged(int index);
    void onTabCloseRequested(int index);
    void onActivated(const QString &uri, bool isDir);
    void onStatusChanged();
    void onLoadFailed(const QString &uri, const QString &message);
    void onContextMenu(const QPoint &globalPos);
    void onFilesDropped(const QStringList &uris, const QString &targetUri,
                        Qt::DropAction action);
    void onSidebarNavigated(const QString &uri);
    void onSidebarAction(const QString &id, const QString &argument);
    void onSidebarDrop(const QStringList &uris, const QString &targetUri,
                       Qt::DropAction action);

    void goBack();
    void goForward();
    void goUp();
    void refresh();
    void editLocation();
    void openInNewTab();
    void openInNewWindow();
    void openWithOtherApp();

    void copySelection();
    void cutSelection();
    void pasteClipboard();
    void selectAllItems();

    void newFolder();
    void newFile();
    void renameSelection();
    void bulkRenameSelection();
    void trashSelection();
    void deleteSelection();
    void restoreSelection();
    void emptyTrash();
    void showProperties();
    void findFiles();

    void addBookmark();
    void removeBookmark();
    void connectToServer();
    void showPreferences();
    void showAbout();
    void toggleHidden(bool on);
    void setDetailView();
    void setIconView();
    void zoomIn();
    void zoomOut();
    void applySettings();

private:
    void createActions();
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void connectTab(TabPage *tab);
    void updateTabTitle(TabPage *tab);
    void updateActions();
    void updateStatus();
    void pushHistory(TabPage *tab, const QString &uri);
    void openWithDefault(const QString &uri);
    QString currentUri() const;
    QStringList selectedUris() const;
    bool inTrash() const;

    QTabWidget *m_tabs = nullptr;
    SideBar *m_sidebar = nullptr;
    QDockWidget *m_dock = nullptr;
    QToolBar *m_toolBar = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_freeLabel = nullptr;

    struct History {
        QVector<QString> entries;
        int index = -1;
    };
    QHash<TabPage *, History> m_history;

    QStringList m_clipboard;
    bool m_clipboardCut = false;

    QAction *m_actBack = nullptr;
    QAction *m_actForward = nullptr;
    QAction *m_actUp = nullptr;
    QAction *m_actRefresh = nullptr;
    QAction *m_actNewTab = nullptr;
    QAction *m_actCloseTab = nullptr;
    QAction *m_actNewWindow = nullptr;
    QAction *m_actQuit = nullptr;
    QAction *m_actCut = nullptr;
    QAction *m_actCopy = nullptr;
    QAction *m_actPaste = nullptr;
    QAction *m_actSelectAll = nullptr;
    QAction *m_actRename = nullptr;
    QAction *m_actBulkRename = nullptr;
    QAction *m_actTrash = nullptr;
    QAction *m_actDelete = nullptr;
    QAction *m_actRestore = nullptr;
    QAction *m_actEmptyTrash = nullptr;
    QAction *m_actNewFolder = nullptr;
    QAction *m_actNewFile = nullptr;
    QAction *m_actProperties = nullptr;
    QAction *m_actFind = nullptr;
    QAction *m_actShowHidden = nullptr;
    QAction *m_actViewDetail = nullptr;
    QAction *m_actViewIcon = nullptr;
    QAction *m_actZoomIn = nullptr;
    QAction *m_actZoomOut = nullptr;
    QAction *m_actPreferences = nullptr;
    QAction *m_actAbout = nullptr;
    QAction *m_actAddBookmark = nullptr;
    QAction *m_actRemoveBookmark = nullptr;
    QAction *m_actConnectServer = nullptr;
    QAction *m_actEditLocation = nullptr;
    QAction *m_actOpenNewTab = nullptr;
    QAction *m_actOpenNewWindow = nullptr;
    QAction *m_actOpenWith = nullptr;
};

#endif // MAINWINDOW_H
