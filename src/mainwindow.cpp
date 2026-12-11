// SCFileManager - 主窗口实现
// SPDX-License-Identifier: MIT
#include "mainwindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QProcess>
#include <QStatusBar>
#include <QStorageInfo>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

#include "dialogs.h"
#include "filemodel.h"
#include "fileview.h"
#include "ops.h"
#include "pathbar.h"
#include "settings.h"
#include "trashstore.h"
#include "sidebar.h"
#include "tabpage.h"

namespace {

struct MountCtx {
    MainWindow *window;
    QString uri;
};

void onMountDone(GObject *source, GAsyncResult *res, gpointer data)
{
    auto *ctx = static_cast<MountCtx *>(data);
    GError *err = nullptr;
    GFile *mounted = g_file_mount_mountable_finish(G_FILE(source), res, &err);
    const bool ok = mounted != nullptr;
    if (mounted != nullptr) {
        g_object_unref(mounted);
    }
    if (!ok && err != nullptr) {
        scm::log("挂载失败: %s", err->message);
    }
    g_clear_error(&err);
    if (ctx != nullptr) {
        if (ok && ctx->window != nullptr) {
            const QString uri = ctx->uri;
            QMetaObject::invokeMethod(ctx->window, [window = ctx->window, uri]() {
                window->openUri(uri);
            }, Qt::QueuedConnection);
        }
        delete ctx;
    }
}

void onAskPassword(GMountOperation *op, const char *message, const char *defaultUser,
                   const char *defaultDomain, GAskPasswordFlags flags, gpointer data)
{
    Q_UNUSED(message);
    Q_UNUSED(defaultDomain);
    Q_UNUSED(flags);
    Q_UNUSED(defaultUser);
    const auto *creds = static_cast<QPair<QString, QString> *>(data);
    if (creds == nullptr) {
        return;
    }
    if (!creds->first.isEmpty()) {
        g_mount_operation_set_username(op, creds->first.toUtf8().constData());
    }
    if (!creds->second.isEmpty()) {
        g_mount_operation_set_password(op, creds->second.toUtf8().constData());
    }
    g_mount_operation_reply(op, G_MOUNT_OPERATION_HANDLED);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("SCFileManager"));
    setWindowIcon(scm::themedIcon(QStringLiteral("SCFileManager"),
                                  QStringLiteral("system-file-manager")));
    resize(1080, 700);

    m_tabs = new QTabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    m_tabs->setElideMode(Qt::ElideMiddle);
    setCentralWidget(m_tabs);

    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::onTabCloseRequested);

    // 中键关闭标签页。
    m_tabs->tabBar()->installEventFilter(this);

    m_sidebar = new SideBar(this);
    m_dock = new QDockWidget(QStringLiteral("位置"), this);
    m_dock->setObjectName(QStringLiteral("sidebar"));
    m_dock->setWidget(m_sidebar);
    m_dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetClosable);
    m_dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    addDockWidget(Qt::LeftDockWidgetArea, m_dock);

    connect(m_sidebar, &SideBar::navigated, this, &MainWindow::onSidebarNavigated);
    connect(m_sidebar, &SideBar::actionRequested, this, &MainWindow::onSidebarAction);
    connect(m_sidebar, &SideBar::dropRequested, this, &MainWindow::onSidebarDrop);

    createActions();
    createMenus();
    createToolBar();
    createStatusBar();

    const QByteArray geometry = Settings::windowGeometry();
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    }
    const QByteArray state = Settings::windowState();
    if (!state.isEmpty()) {
        restoreState(state);
    }

    m_dock->setVisible(Settings::showSidebar());

    const QString home = scm::toUri(QDir::homePath());
    newTab(home);
    applySettings();
}

MainWindow::~MainWindow() = default;

// ------------------------------------------------------------------ 构造 --

void MainWindow::createActions()
{
    auto makeAction = [this](const QString &text, const QKeySequence &shortcut,
                             auto slot) {
        auto *action = new QAction(text, this);
        if (!shortcut.isEmpty()) {
            action->setShortcut(shortcut);
        }
        connect(action, &QAction::triggered, this, slot);
        return action;
    };

    m_actBack = makeAction(QStringLiteral("后退"), QKeySequence(Qt::ALT | Qt::Key_Left),
                           &MainWindow::goBack);
    m_actForward = makeAction(QStringLiteral("前进"), QKeySequence(Qt::ALT | Qt::Key_Right),
                              &MainWindow::goForward);
    m_actUp = makeAction(QStringLiteral("向上"), QKeySequence(Qt::ALT | Qt::Key_Up),
                         &MainWindow::goUp);
    m_actRefresh = makeAction(QStringLiteral("刷新"), QKeySequence(Qt::Key_F5),
                              &MainWindow::refresh);
    m_actNewTab = makeAction(QStringLiteral("新建标签页"), QKeySequence(Qt::CTRL | Qt::Key_T),
                             [this]() { newTab(currentUri()); });
    m_actCloseTab = makeAction(QStringLiteral("关闭标签页"),
                               QKeySequence(Qt::CTRL | Qt::Key_W),
                               [this]() { onTabCloseRequested(m_tabs->currentIndex()); });
    m_actNewWindow = makeAction(QStringLiteral("新建窗口"), QKeySequence(Qt::CTRL | Qt::Key_N),
                                [this]() { openInNewWindow(); });
    m_actQuit = makeAction(QStringLiteral("退出"), QKeySequence(Qt::CTRL | Qt::Key_Q),
                           []() { QApplication::quit(); });

    m_actCut = makeAction(QStringLiteral("剪切"), QKeySequence(Qt::CTRL | Qt::Key_X),
                          &MainWindow::cutSelection);
    m_actCopy = makeAction(QStringLiteral("复制"), QKeySequence(Qt::CTRL | Qt::Key_C),
                           &MainWindow::copySelection);
    m_actPaste = makeAction(QStringLiteral("粘贴"), QKeySequence(Qt::CTRL | Qt::Key_V),
                            &MainWindow::pasteClipboard);
    m_actSelectAll = makeAction(QStringLiteral("全选"), QKeySequence(Qt::CTRL | Qt::Key_A),
                                &MainWindow::selectAllItems);

    m_actNewFolder = makeAction(QStringLiteral("新建文件夹"),
                                QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N),
                                &MainWindow::newFolder);
    m_actNewFile = makeAction(QStringLiteral("新建文件"), QKeySequence(),
                              &MainWindow::newFile);
    m_actRename = makeAction(QStringLiteral("重命名"), QKeySequence(Qt::Key_F2),
                             &MainWindow::renameSelection);
    m_actBulkRename = makeAction(QStringLiteral("批量重命名"), QKeySequence(),
                                 &MainWindow::bulkRenameSelection);
    m_actTrash = makeAction(QStringLiteral("移到回收站"), QKeySequence(Qt::Key_Delete),
                            &MainWindow::trashSelection);
    m_actDelete = makeAction(QStringLiteral("彻底删除"),
                             QKeySequence(Qt::SHIFT | Qt::Key_Delete),
                             &MainWindow::deleteSelection);
    m_actRestore = makeAction(QStringLiteral("还原"), QKeySequence(), &MainWindow::restoreSelection);
    m_actEmptyTrash = makeAction(QStringLiteral("清空回收站"), QKeySequence(),
                                 &MainWindow::emptyTrash);
    m_actProperties = makeAction(QStringLiteral("属性"),
                                 QKeySequence(Qt::ALT | Qt::Key_Return),
                                 &MainWindow::showProperties);

    m_actFind = makeAction(QStringLiteral("查找文件"), QKeySequence(Qt::CTRL | Qt::Key_F),
                           &MainWindow::findFiles);
    m_actShowHidden = new QAction(QStringLiteral("显示隐藏文件"), this);
    m_actShowHidden->setCheckable(true);
    m_actShowHidden->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    connect(m_actShowHidden, &QAction::toggled, this, &MainWindow::toggleHidden);

    m_actViewDetail = new QAction(QStringLiteral("详细列表"), this);
    m_actViewDetail->setCheckable(true);
    connect(m_actViewDetail, &QAction::triggered, this, &MainWindow::setDetailView);
    m_actViewIcon = new QAction(QStringLiteral("图标"), this);
    m_actViewIcon->setCheckable(true);
    connect(m_actViewIcon, &QAction::triggered, this, &MainWindow::setIconView);
    m_actZoomIn = makeAction(QStringLiteral("放大图标"), QKeySequence(Qt::CTRL | Qt::Key_Plus),
                             &MainWindow::zoomIn);
    m_actZoomOut = makeAction(QStringLiteral("缩小图标"), QKeySequence(Qt::CTRL | Qt::Key_Minus),
                              &MainWindow::zoomOut);

    m_actAddBookmark = makeAction(QStringLiteral("添加书签"), QKeySequence(Qt::CTRL | Qt::Key_D),
                                  &MainWindow::addBookmark);
    m_actRemoveBookmark = makeAction(QStringLiteral("移除书签"), QKeySequence(),
                                     &MainWindow::removeBookmark);
    m_actConnectServer = makeAction(QStringLiteral("连接到服务器…"), QKeySequence(),
                                    &MainWindow::connectToServer);
    m_actPreferences = makeAction(QStringLiteral("首选项"), QKeySequence(),
                                  &MainWindow::showPreferences);
    m_actAbout = makeAction(QStringLiteral("关于"), QKeySequence(), &MainWindow::showAbout);

    m_actEditLocation = makeAction(QStringLiteral("编辑地址"),
                                   QKeySequence(Qt::CTRL | Qt::Key_L),
                                   &MainWindow::editLocation);
    m_actOpenNewTab = makeAction(QStringLiteral("在新标签页中打开"), QKeySequence(),
                                 &MainWindow::openInNewTab);
    m_actOpenNewWindow = makeAction(QStringLiteral("在新窗口中打开"), QKeySequence(),
                                    &MainWindow::openInNewWindow);
    m_actOpenWith = makeAction(QStringLiteral("用其他程序打开"), QKeySequence(),
                               &MainWindow::openWithOtherApp);
}

void MainWindow::createMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(QStringLiteral("文件"));
    fileMenu->addAction(m_actNewTab);
    fileMenu->addAction(m_actNewWindow);
    fileMenu->addAction(m_actCloseTab);
    fileMenu->addSeparator();
    fileMenu->addAction(m_actNewFolder);
    fileMenu->addAction(m_actNewFile);
    fileMenu->addSeparator();
    fileMenu->addAction(m_actProperties);
    fileMenu->addSeparator();
    fileMenu->addAction(m_actQuit);

    QMenu *editMenu = menuBar()->addMenu(QStringLiteral("编辑"));
    editMenu->addAction(m_actCut);
    editMenu->addAction(m_actCopy);
    editMenu->addAction(m_actPaste);
    editMenu->addSeparator();
    editMenu->addAction(m_actSelectAll);
    editMenu->addSeparator();
    editMenu->addAction(m_actRename);
    editMenu->addAction(m_actBulkRename);
    editMenu->addSeparator();
    editMenu->addAction(m_actTrash);
    editMenu->addAction(m_actDelete);
    editMenu->addAction(m_actRestore);
    editMenu->addAction(m_actEmptyTrash);
    editMenu->addSeparator();
    editMenu->addAction(m_actPreferences);

    QMenu *viewMenu = menuBar()->addMenu(QStringLiteral("视图"));
    viewMenu->addAction(m_actViewDetail);
    viewMenu->addAction(m_actViewIcon);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actZoomIn);
    viewMenu->addAction(m_actZoomOut);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actShowHidden);
    viewMenu->addSeparator();
    viewMenu->addAction(m_actRefresh);

    QMenu *goMenu = menuBar()->addMenu(QStringLiteral("转到"));
    goMenu->addAction(m_actBack);
    goMenu->addAction(m_actForward);
    goMenu->addAction(m_actUp);
    goMenu->addSeparator();
    goMenu->addAction(m_actEditLocation);
    goMenu->addAction(m_actFind);
    goMenu->addSeparator();
    auto *home = goMenu->addAction(QStringLiteral("主目录"));
    connect(home, &QAction::triggered, this,
            [this]() { openUri(scm::toUri(QDir::homePath())); });
    auto *trash = goMenu->addAction(QStringLiteral("回收站"));
    connect(trash, &QAction::triggered, this, [this]() { openUri(scm::trashUri()); });
    auto *root = goMenu->addAction(QStringLiteral("文件系统"));
    connect(root, &QAction::triggered, this, [this]() { openUri(QStringLiteral("file:///")); });
    goMenu->addSeparator();
    goMenu->addAction(m_actConnectServer);

    QMenu *bookmarkMenu = menuBar()->addMenu(QStringLiteral("书签"));
    bookmarkMenu->addAction(m_actAddBookmark);
    bookmarkMenu->addAction(m_actRemoveBookmark);

    QMenu *helpMenu = menuBar()->addMenu(QStringLiteral("帮助"));
    helpMenu->addAction(m_actAbout);
}

void MainWindow::createToolBar()
{
    m_toolBar = addToolBar(QStringLiteral("工具栏"));
    m_toolBar->setObjectName(QStringLiteral("mainToolBar"));
    m_toolBar->setMovable(false);
    // 次级导航栏只显示图标，悬停时以文字提示，与 Windows 文件管理器一致。
    m_toolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_toolBar->setIconSize(QSize(18, 18));

    // Adwaita 的动作图标只提供 -symbolic 变体，不带后缀的名字解析不到；
    // 兜底名同样用 symbolic 后缀，保证两处都能命中。
    const auto icon = [](const char *name) {
        return scm::themedIcon(QString::fromLatin1(name));
    };
    m_actBack->setIcon(icon("go-previous-symbolic"));
    m_actForward->setIcon(icon("go-next-symbolic"));
    m_actUp->setIcon(icon("go-up-symbolic"));
    m_actRefresh->setIcon(icon("view-refresh-symbolic"));
    m_actNewTab->setIcon(icon("tab-new-symbolic"));
    m_actViewDetail->setIcon(icon("view-list-symbolic"));
    m_actViewIcon->setIcon(icon("view-grid-symbolic"));

    m_toolBar->addAction(m_actBack);
    m_toolBar->addAction(m_actForward);
    m_toolBar->addAction(m_actUp);
    m_toolBar->addAction(m_actRefresh);
    m_toolBar->addSeparator();
    m_toolBar->addAction(m_actNewTab);
    m_toolBar->addSeparator();
    // “查找文件”与标签页右侧的过滤框重复，“新建文件夹”保留在菜单与右键菜单里，
    // 两者都不再占用工具栏。
    m_toolBar->addAction(m_actViewDetail);
    m_toolBar->addAction(m_actViewIcon);
}

void MainWindow::createStatusBar()
{
    m_statusLabel = new QLabel(this);
    m_freeLabel = new QLabel(this);
    statusBar()->addWidget(m_statusLabel, 1);
    statusBar()->addPermanentWidget(m_freeLabel);
}

// ------------------------------------------------------------------ 标签 --

TabPage *MainWindow::currentTab() const
{
    return qobject_cast<TabPage *>(m_tabs->currentWidget());
}

// 给新建的标签页接上导航、标题、状态、选择、右键菜单与拖放信号。
// 所有标签页共用同一套处理函数，因此新建标签页只需接一次。
void MainWindow::connectTab(TabPage *tab)
{
    connect(tab, &TabPage::activated, this, &MainWindow::onActivated);
    connect(tab, &TabPage::selectionChanged, this, &MainWindow::onStatusChanged);
    connect(tab, &TabPage::statusChanged, this, &MainWindow::onStatusChanged);
    connect(tab, &TabPage::contextMenuRequested, this, &MainWindow::onContextMenu);
    connect(tab, &TabPage::filesDropped, this, &MainWindow::onFilesDropped);
    connect(tab, &TabPage::loadFailed, this, &MainWindow::onLoadFailed);
    connect(tab, &TabPage::renameRequested, this, &MainWindow::onRenameRequested);
    connect(tab, &TabPage::navigationRequested, this, [this, tab](const QString &uri) {
        pushHistory(tab, uri);
        tab->setUri(uri);
    });
    connect(tab, &TabPage::titleChanged, this, [this, tab](const QString &title) {
        const int index = m_tabs->indexOf(tab);
        if (index >= 0) {
            m_tabs->setTabText(index, title);
            m_tabs->setTabToolTip(index, scm::toDisplayPath(tab->uri()));
        }
    });
}

TabPage *MainWindow::newTab(const QString &uri)
{
    auto *tab = new TabPage(this);
    connectTab(tab);
    m_tabs->addTab(tab, QString());
    m_tabs->setCurrentWidget(tab);
    pushHistory(tab, uri);
    tab->setUri(uri);
    tab->view()->setFocusToView();
    return tab;
}

// 打开指定位置。inNewTab 为真时开新标签页，否则在当前标签页内跳转。
// 回收站与普通目录走同一条路径，由模型层判断加载方式。
void MainWindow::openUri(const QString &uri, bool inNewTab)
{
    if (uri.isEmpty()) {
        return;
    }
    if (inNewTab || currentTab() == nullptr) {
        newTab(uri);
        return;
    }
    TabPage *tab = currentTab();
    pushHistory(tab, uri);
    tab->setUri(uri);
}

void MainWindow::onTabChanged(int)
{
    updateStatus();
    updateActions();
}

void MainWindow::onTabCloseRequested(int index)
{
    TabPage *tab = qobject_cast<TabPage *>(m_tabs->widget(index));
    if (tab == nullptr) {
        return;
    }
    m_history.remove(tab);
    m_tabs->removeTab(index);
    tab->deleteLater();
    if (m_tabs->count() == 0) {
        // 最后一个标签页关闭后保留一个空窗口，方便继续操作。
        newTab(scm::toUri(QDir::homePath()));
    }
}

// 记入标签页的浏览历史。跳转前先截断“前进”分支，
// 与浏览器行为一致：中途转向后原前进路径不再可达。
void MainWindow::pushHistory(TabPage *tab, const QString &uri)
{
    History &history = m_history[tab];
    if (history.index >= 0 && history.entries.at(history.index) == uri) {
        return;
    }
    // 从中间位置继续导航时丢弃“前进”部分。
    while (history.entries.size() > history.index + 1) {
        history.entries.removeLast();
    }
    history.entries.append(uri);
    history.index = history.entries.size() - 1;
}

void MainWindow::goBack()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    History &history = m_history[tab];
    if (history.index <= 0) {
        return;
    }
    --history.index;
    tab->setUri(history.entries.at(history.index));
}

void MainWindow::goForward()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    History &history = m_history[tab];
    if (history.index + 1 >= history.entries.size()) {
        return;
    }
    ++history.index;
    tab->setUri(history.entries.at(history.index));
}

void MainWindow::goUp()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    const QString parent = scm::uriParent(tab->uri());
    if (!parent.isEmpty()) {
        openUri(parent);
    }
}

void MainWindow::refresh()
{
    TabPage *tab = currentTab();
    if (tab != nullptr) {
        tab->model()->refresh();
    }
}

void MainWindow::editLocation()
{
    TabPage *tab = currentTab();
    if (tab != nullptr) {
        tab->pathBar()->beginEdit();
    }
}

// ------------------------------------------------------------------ 打开 --

void MainWindow::onActivated(const QString &uri, bool isDir)
{
    if (isDir) {
        const bool newTab = QApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
        openUri(uri, newTab);
        return;
    }
    openWithDefault(uri);
}

void MainWindow::openWithDefault(const QString &uri)
{
    GError *err = nullptr;
    if (g_app_info_launch_default_for_uri(uri.toUtf8().constData(), nullptr, &err)) {
        g_clear_error(&err);
        return;
    }
    const QString message = err != nullptr ? QString::fromUtf8(err->message)
                                           : QStringLiteral("没有关联的程序");
    g_clear_error(&err);
    scm::log("默认打开失败: %s", message.toUtf8().constData());
    openWithOtherApp();
}

void MainWindow::openInNewTab()
{
    const QString uri = selectedUris().value(0);
    if (!uri.isEmpty()) {
        openUri(uri, true);
    }
}

void MainWindow::openInNewWindow()
{
    QString uri = selectedUris().value(0);
    if (uri.isEmpty()) {
        uri = currentUri();
    }
    const QString program = QCoreApplication::applicationFilePath();
    QProcess::startDetached(program, {QStringLiteral("--new-window"), uri});
}

void MainWindow::openWithOtherApp()
{
    const QString uri = selectedUris().value(0);
    if (uri.isEmpty()) {
        return;
    }
    GFile *file = g_file_new_for_uri(uri.toUtf8().constData());
    GError *err = nullptr;
    GFileInfo *info = file != nullptr
                          ? g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                                              G_FILE_QUERY_INFO_NONE, nullptr, &err)
                          : nullptr;
    g_clear_error(&err);
    const char *contentType = info != nullptr ? g_file_info_get_content_type(info) : nullptr;
    GList *apps = contentType != nullptr ? g_app_info_get_recommended_for_type(contentType)
                                         : nullptr;

    if (apps == nullptr) {
        if (info != nullptr) {
            g_object_unref(info);
        }
        if (file != nullptr) {
            g_object_unref(file);
        }
        QMessageBox::information(this, QStringLiteral("打开方式"),
                                 QStringLiteral("没有找到可以打开该文件的程序。"));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("选择程序"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    QVector<GAppInfo *> infos;
    for (GList *l = apps; l != nullptr; l = l->next) {
        auto *app = static_cast<GAppInfo *>(l->data);
        const char *name = g_app_info_get_name(app);
        list->addItem(QString::fromUtf8(name != nullptr ? name : ""));
        infos.append(app);
    }
    layout->addWidget(list);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() == QDialog::Accepted && list->currentRow() >= 0) {
        GAppInfo *app = infos.at(list->currentRow());
        GList *uris = nullptr;
        uris = g_list_prepend(uris, g_strdup(uri.toUtf8().constData()));
        err = nullptr;
        g_app_info_launch_uris(app, uris, nullptr, &err);
        g_clear_error(&err);
        g_list_free_full(uris, g_free);
    }

    g_list_free(apps);
    if (info != nullptr) {
        g_object_unref(info);
    }
    if (file != nullptr) {
        g_object_unref(file);
    }
}

// ------------------------------------------------------------------ 剪贴板 --

void MainWindow::copySelection()
{
    const QStringList uris = selectedUris();
    if (uris.isEmpty()) {
        return;
    }
    m_clipboard = uris;
    m_clipboardCut = false;

    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString &uri : uris) {
        urls.append(QUrl(uri));
    }
    mime->setUrls(urls);
    // 与 Nautilus 等程序互通的复制/剪切标记。
    mime->setData(QStringLiteral("x-special/gnome-copied-files"),
                  (QStringLiteral("copy\n") + uris.join(QLatin1Char('\n'))).toUtf8());
    QApplication::clipboard()->setMimeData(mime);
    updateActions();
}

void MainWindow::cutSelection()
{
    const QStringList uris = selectedUris();
    if (uris.isEmpty()) {
        return;
    }
    m_clipboard = uris;
    m_clipboardCut = true;

    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString &uri : uris) {
        urls.append(QUrl(uri));
    }
    mime->setUrls(urls);
    mime->setData(QStringLiteral("x-special/gnome-copied-files"),
                  (QStringLiteral("cut\n") + uris.join(QLatin1Char('\n'))).toUtf8());
    QApplication::clipboard()->setMimeData(mime);
    updateActions();
}

// 粘贴剪贴板内容。优先读 GNOME 约定的 x-special/gnome-copied-files，
// 首行是 copy 或 cut 决定操作类型；否则退回标准 URL 列表。
// 回收站视图不提供粘贴。
void MainWindow::pasteClipboard()
{
    TabPage *tab = currentTab();
    if (tab == nullptr || inTrash()) {
        return;
    }
    const QString destDir = tab->uri();

    QStringList uris;
    bool cut = false;
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (mime != nullptr && mime->hasFormat(QStringLiteral("x-special/gnome-copied-files"))) {
        const QString raw = QString::fromUtf8(
            mime->data(QStringLiteral("x-special/gnome-copied-files")));
        const QStringList lines = raw.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (!lines.isEmpty()) {
            cut = lines.first() == QLatin1String("cut");
            uris = lines.mid(1);
        }
    } else if (mime != nullptr && mime->hasUrls()) {
        const QList<QUrl> urls = mime->urls();
        for (const QUrl &u : urls) {
            uris.append(u.toString());
        }
    } else if (!m_clipboard.isEmpty()) {
        uris = m_clipboard;
        cut = m_clipboardCut;
    }
    if (uris.isEmpty()) {
        return;
    }

    QVector<FileOp::Item> items;
    for (const QString &src : uris) {
        const QString name = scm::uriBaseName(src);
        if (name.isEmpty()) {
            continue;
        }
        QString destName = name;
        // 同一目录内复制时自动生成不重名的名称。
        if (!cut && scm::uriParent(src) == destDir) {
            destName = scm::uniqueName(destDir, name);
        }
        if (cut && scm::uriParent(src) == destDir) {
            continue;
        }
        FileOp::Item item;
        item.src = src;
        item.dest = scm::uriJoin(destDir, destName);
        items.append(item);
    }
    if (items.isEmpty()) {
        return;
    }

    runFileOp(cut ? FileOp::Move : FileOp::Copy, items, this,
              cut ? QStringLiteral("正在移动") : QStringLiteral("正在复制"),
              [this](bool) {
                  m_clipboard.clear();
                  m_clipboardCut = false;
                  refresh();
              });
}

void MainWindow::selectAllItems()
{
    TabPage *tab = currentTab();
    if (tab != nullptr) {
        tab->view()->selectAll();
    }
}

// ------------------------------------------------------------------ 文件操作 --

void MainWindow::newFolder()
{
    TabPage *tab = currentTab();
    if (tab == nullptr || inTrash()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("新建文件夹"),
                                               QStringLiteral("名称"), QLineEdit::Normal,
                                               QStringLiteral("新建文件夹"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    FileOp::Item item;
    item.dest = scm::uriJoin(tab->uri(), scm::uniqueName(tab->uri(), name.trimmed()));
    runFileOp(FileOp::MakeDir, {item}, this, QStringLiteral("正在新建文件夹"),
              [this](bool) { refresh(); });
}

void MainWindow::newFile()
{
    TabPage *tab = currentTab();
    if (tab == nullptr || inTrash()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("新建文件"),
                                               QStringLiteral("名称"), QLineEdit::Normal,
                                               QStringLiteral("新建文件.txt"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    FileOp::Item item;
    item.dest = scm::uriJoin(tab->uri(), scm::uniqueName(tab->uri(), name.trimmed()));
    runFileOp(FileOp::NewFile, {item}, this, QStringLiteral("正在新建文件"),
              [this](bool) { refresh(); });
}

void MainWindow::onRenameRequested(const QString &uri, const QString &newName)
{
    FileOp::Item item;
    item.src = uri;
    item.dest = newName;
    runFileOp(FileOp::Rename, {item}, this, QStringLiteral("正在重命名"),
              [this](bool) { refresh(); });
}

void MainWindow::renameSelection()
{
    TabPage *tab = currentTab();
    if (tab != nullptr && tab->view()->hasSelection()) {
        tab->view()->startRename();
    }
}

void MainWindow::bulkRenameSelection()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    QVector<Entry> entries = tab->view()->selectedEntries();
    if (entries.size() < 2) {
        // 少于两个时对当前目录全部条目操作更实用。
        for (const Entry &e : tab->model()->entries()) {
            entries.append(e);
        }
    }
    if (entries.isEmpty()) {
        return;
    }
    auto *dialog = new BulkRenameDialog(entries, this);
    connect(dialog, &BulkRenameDialog::renameRequested, this,
            [this](const QStringList &uris, const QStringList &names) {
                QVector<FileOp::Item> items;
                for (int i = 0; i < uris.size() && i < names.size(); ++i) {
                    FileOp::Item item;
                    item.src = uris.at(i);
                    item.dest = names.at(i);
                    items.append(item);
                }
                runFileOp(FileOp::Rename, items, this, QStringLiteral("正在重命名"),
                          [this](bool) { refresh(); });
            });
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::trashSelection()
{
    const QStringList uris = selectedUris();
    if (uris.isEmpty()) {
        return;
    }
    QVector<FileOp::Item> items;
    for (const QString &uri : uris) {
        FileOp::Item item;
        item.src = uri;
        items.append(item);
    }
    runFileOp(FileOp::Trash, items, this, QStringLiteral("正在移到回收站"),
              [this](bool ok) {
                  if (!ok) {
                      // 所在分区不支持回收站时，退回彻底删除并提示。
                      const int answer = QMessageBox::question(
                          this, QStringLiteral("无法移到回收站"),
                          QStringLiteral("该位置不支持回收站。要彻底删除吗？"));
                      if (answer == QMessageBox::Yes) {
                          deleteSelection();
                      }
                  }
                  refresh();
              });
}

void MainWindow::deleteSelection()
{
    const QStringList uris = selectedUris();
    if (uris.isEmpty()) {
        return;
    }
    if (Settings::confirmDelete()) {
        const QString text = uris.size() == 1
                                 ? QStringLiteral("确定要彻底删除“%1”吗？")
                                       .arg(scm::uriBaseName(uris.first()))
                                 : QStringLiteral("确定要彻底删除这 %1 个项目吗？")
                                       .arg(uris.size());
        if (QMessageBox::question(this, QStringLiteral("彻底删除"), text)
            != QMessageBox::Yes) {
            return;
        }
    }
    QVector<FileOp::Item> items;
    for (const QString &uri : uris) {
        FileOp::Item item;
        item.src = uri;
        items.append(item);
    }
    runFileOp(FileOp::Delete, items, this, QStringLiteral("正在删除"),
              [this](bool) { refresh(); });
}

void MainWindow::restoreSelection()
{
    TabPage *tab = currentTab();
    if (tab == nullptr || !inTrash()) {
        return;
    }
    QVector<FileOp::Item> items;
    for (const Entry &e : tab->view()->selectedEntries()) {
        FileOp::Item item;
        item.src = e.uri;
        item.origPath = e.origPath;
        items.append(item);
    }
    if (items.isEmpty()) {
        return;
    }
    runFileOp(FileOp::Restore, items, this, QStringLiteral("正在还原"),
              [this](bool) { refresh(); });
}

// 清空回收站。二次确认后把全部条目交给 FileOp::EmptyTrash 批量处理。
void MainWindow::emptyTrash()
{
    if (QMessageBox::question(this, QStringLiteral("清空回收站"),
                              QStringLiteral("确定要清空回收站吗？此操作不可撤销。"))
        != QMessageBox::Yes) {
        return;
    }
    const QVector<Entry> entries = trashstore::list();
    if (entries.isEmpty()) {
        return;
    }
    QVector<FileOp::Item> items;
    for (const Entry &e : entries) {
        FileOp::Item item;
        item.src = e.uri;
        items.append(item);
    }
    runFileOp(FileOp::EmptyTrash, items, this, QStringLiteral("正在清空回收站"),
              [this](bool) { refresh(); });
}

void MainWindow::showProperties()
{
    const QStringList uris = selectedUris();
    if (uris.isEmpty()) {
        TabPage *tab = currentTab();
        if (tab != nullptr) {
            auto *dialog = new PropertiesDialog({tab->uri()}, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->show();
        }
        return;
    }
    auto *dialog = new PropertiesDialog(uris, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

// ------------------------------------------------------------------ 搜索与书签 --

void MainWindow::findFiles()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    bool ok = false;
    const QString pattern = QInputDialog::getText(this, QStringLiteral("查找文件"),
                                                 QStringLiteral("文件名包含"), QLineEdit::Normal,
                                                 QString(), &ok);
    if (!ok || pattern.trimmed().isEmpty()) {
        return;
    }
    const QString dir = tab->isSearchMode() ? scm::uriParent(tab->uri()) : tab->uri();
    tab->setSearch(dir.isEmpty() ? scm::toUri(QDir::homePath()) : dir, pattern.trimmed());
}

void MainWindow::addBookmark()
{
    TabPage *tab = currentTab();
    if (tab == nullptr || tab->uri() == scm::trashUri()) {
        return;
    }
    m_sidebar->addBookmark(tab->uri(), scm::uriBaseName(tab->uri()));
}

void MainWindow::removeBookmark()
{
    TabPage *tab = currentTab();
    if (tab != nullptr) {
        m_sidebar->removeBookmark(tab->uri());
    }
}

void MainWindow::connectToServer()
{
    auto *dialog = new ConnectServerDialog(this);
    connect(dialog, &ConnectServerDialog::connectRequested, this,
            [this](const QString &uri, const QString &user, const QString &password) {
                auto *creds = new QPair<QString, QString>(user, password);
                GMountOperation *op = g_mount_operation_new();
                g_signal_connect(op, "ask-password", G_CALLBACK(onAskPassword), creds);
                auto *ctx = new MountCtx{this, uri};
                GFile *file = g_file_new_for_uri(uri.toUtf8().constData());
                g_file_mount_mountable(file, G_MOUNT_MOUNT_NONE, op, nullptr,
                                       onMountDone, ctx);
                g_object_unref(file);
                g_object_unref(op);
            });
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

// ------------------------------------------------------------------ 视图设置 --

void MainWindow::toggleHidden(bool on)
{
    Settings::setShowHidden(on);
    applySettings();
}

void MainWindow::setDetailView()
{
    Settings::setViewMode(0);
    applySettings();
}

void MainWindow::setIconView()
{
    Settings::setViewMode(1);
    applySettings();
}

void MainWindow::zoomIn()
{
    Settings::setIconSize(qMin(Settings::iconSize() + 8, 96));
    applySettings();
}

void MainWindow::zoomOut()
{
    Settings::setIconSize(qMax(Settings::iconSize() - 8, 16));
    applySettings();
}

void MainWindow::applySettings()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *tab = qobject_cast<TabPage *>(m_tabs->widget(i))) {
            tab->applySettings();
        }
    }
    m_actShowHidden->setChecked(Settings::showHidden());
    m_actViewDetail->setChecked(Settings::viewMode() == 0);
    m_actViewIcon->setChecked(Settings::viewMode() == 1);
    m_dock->setVisible(Settings::showSidebar());
    updateStatus();
    updateActions();
}

void MainWindow::showPreferences()
{
    auto *dialog = new PreferencesDialog(this);
    connect(dialog, &PreferencesDialog::settingsChanged, this, &MainWindow::applySettings);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::showAbout()
{
    auto *dialog = new AboutDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

// ------------------------------------------------------------------ 事件 --

void MainWindow::onStatusChanged()
{
    updateStatus();
    updateActions();
}

void MainWindow::onLoadFailed(const QString &uri, const QString &message)
{
    statusBar()->showMessage(QStringLiteral("无法打开 %1：%2")
                                 .arg(scm::toDisplayPath(uri), message), 6000);
}

void MainWindow::onContextMenu(const QPoint &globalPos)
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        return;
    }
    const bool hasSelection = tab->view()->hasSelection();
    const bool trash = inTrash();

    QMenu menu(this);
    if (hasSelection) {
        menu.addAction(m_actOpenNewTab);
        menu.addAction(m_actOpenNewWindow);
        menu.addAction(m_actOpenWith);
        menu.addSeparator();
    }
    if (trash) {
        menu.addAction(m_actRestore);
        menu.addAction(m_actDelete);
        menu.addAction(m_actEmptyTrash);
    } else {
        if (hasSelection) {
            menu.addAction(m_actCut);
            menu.addAction(m_actCopy);
        }
        menu.addAction(m_actPaste);
        menu.addSeparator();
        menu.addAction(m_actNewFolder);
        menu.addAction(m_actNewFile);
        if (hasSelection) {
            menu.addSeparator();
            menu.addAction(m_actRename);
            menu.addAction(m_actBulkRename);
            menu.addAction(m_actTrash);
            menu.addAction(m_actDelete);
            menu.addAction(m_actProperties);
        }
    }
    menu.addSeparator();
    menu.addAction(m_actSelectAll);
    menu.addAction(m_actShowHidden);
    menu.addAction(m_actRefresh);
    menu.exec(globalPos);
}

// 文件被拖放到视图或侧边栏。按拖放动作决定移动还是复制；
// 跳过源已在目标目录内的条目（原地拖放无意义），回收站不接受投放。
void MainWindow::onFilesDropped(const QStringList &uris, const QString &targetUri,
                                Qt::DropAction action)
{
    if (uris.isEmpty() || targetUri.isEmpty() || targetUri == scm::trashUri()) {
        return;
    }
    const bool move = action == Qt::MoveAction;
    QVector<FileOp::Item> items;
    for (const QString &src : uris) {
        const QString name = scm::uriBaseName(src);
        if (name.isEmpty() || scm::uriParent(src) == targetUri) {
            continue;
        }
        FileOp::Item item;
        item.src = src;
        item.dest = scm::uriJoin(targetUri, name);
        items.append(item);
    }
    if (items.isEmpty()) {
        return;
    }
    runFileOp(move ? FileOp::Move : FileOp::Copy, items, this,
              move ? QStringLiteral("正在移动") : QStringLiteral("正在复制"),
              [this](bool) { refresh(); });
}

void MainWindow::onSidebarNavigated(const QString &uri)
{
    openUri(uri);
}

void MainWindow::onSidebarAction(const QString &id, const QString &argument)
{
    Q_UNUSED(argument);
    if (id == QLatin1String("connect-server")) {
        connectToServer();
    }
}

void MainWindow::onSidebarDrop(const QStringList &uris, const QString &targetUri,
                               Qt::DropAction action)
{
    onFilesDropped(uris, targetUri, action);
}

// 关闭窗口时保存几何与状态；守护模式下只隐藏窗口不退出进程。
void MainWindow::closeEvent(QCloseEvent *event)
{
    Settings::setWindowGeometry(saveGeometry());
    Settings::setWindowState(saveState());
    QMainWindow::closeEvent(event);
}

// 事件过滤：拦截标签栏的中键按下，实现“中键关闭标签页”。
// 返回 true 表示事件已处理，不再向下传递。
bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_tabs->tabBar() && event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = m_tabs->tabBar()->tabAt(mouse->position().toPoint());
            if (index >= 0) {
                onTabCloseRequested(index);
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// ------------------------------------------------------------------ 状态 --

QString MainWindow::currentUri() const
{
    TabPage *tab = currentTab();
    return tab != nullptr ? tab->uri() : QString();
}

QStringList MainWindow::selectedUris() const
{
    TabPage *tab = currentTab();
    return tab != nullptr ? tab->view()->selectedUris() : QStringList();
}

bool MainWindow::inTrash() const
{
    return currentUri() == scm::trashUri();
}

void MainWindow::updateTabTitle(TabPage *tab)
{
    const int index = m_tabs->indexOf(tab);
    if (index >= 0) {
        m_tabs->setTabText(index, scm::uriBaseName(tab->uri()));
    }
}

void MainWindow::updateStatus()
{
    TabPage *tab = currentTab();
    if (tab == nullptr) {
        m_statusLabel->clear();
        m_freeLabel->clear();
        return;
    }
    const int total = tab->model()->rowCount();
    const QVector<Entry> selected = tab->view()->selectedEntries();

    QString text = QStringLiteral("%1 个项目").arg(total);
    if (!selected.isEmpty()) {
        quint64 size = 0;
        int files = 0;
        for (const Entry &e : selected) {
            if (!e.isDir) {
                size += e.size;
                ++files;
            }
        }
        text += QStringLiteral("，已选中 %1 个").arg(selected.size());
        if (files > 0) {
            text += QStringLiteral("（%1）").arg(scm::formatSize(size));
        }
    }
    m_statusLabel->setText(text);

    const QString path = scm::toDisplayPath(tab->uri());
    if (scm::isLocalUri(tab->uri()) && !path.contains(QLatin1String("://"))) {
        const QStorageInfo storage(path);
        if (storage.isValid()) {
            m_freeLabel->setText(QStringLiteral("可用 %1 / %2")
                                     .arg(scm::formatSize(static_cast<quint64>(storage.bytesAvailable())),
                                          scm::formatSize(static_cast<quint64>(storage.bytesTotal()))));
            return;
        }
    }
    m_freeLabel->clear();
}

// 按当前选中项与所在位置（是否回收站）刷新各动作的可用状态。
// 回收站内的可用动作与普通目录不同：只能还原、删除、查看属性。
void MainWindow::updateActions()
{
    TabPage *tab = currentTab();
    const bool hasTab = tab != nullptr;
    const bool hasSelection = hasTab && tab->view()->hasSelection();
    const bool trash = inTrash();

    if (hasTab) {
        const History &history = m_history[tab];
        m_actBack->setEnabled(history.index > 0);
        m_actForward->setEnabled(history.index + 1 < history.entries.size());
        m_actUp->setEnabled(!scm::uriParent(tab->uri()).isEmpty());
    } else {
        m_actBack->setEnabled(false);
        m_actForward->setEnabled(false);
        m_actUp->setEnabled(false);
    }

    m_actCut->setEnabled(hasSelection && !trash);
    m_actCopy->setEnabled(hasSelection);
    m_actPaste->setEnabled(hasTab && !trash);
    m_actRename->setEnabled(hasSelection && !trash);
    m_actBulkRename->setEnabled(hasSelection && !trash);
    m_actTrash->setEnabled(hasSelection && !trash);
    m_actDelete->setEnabled(hasSelection);
    m_actRestore->setEnabled(hasSelection && trash);
    m_actEmptyTrash->setEnabled(trash);
    m_actProperties->setEnabled(hasTab);
    m_actNewFolder->setEnabled(hasTab && !trash);
    m_actNewFile->setEnabled(hasTab && !trash);
    m_actFind->setEnabled(hasTab && !trash);
    m_actOpenNewTab->setEnabled(hasSelection);
    m_actOpenNewWindow->setEnabled(hasSelection);
    m_actOpenWith->setEnabled(hasSelection);
}

// ------------------------------------------------------------------ D-Bus --

// D-Bus 入口：打开一组 URI。首个 URI 在当前标签页打开，其余各开新标签页。
void MainWindow::dbusOpen(const QStringList &uris)
{
    for (const QString &uri : uris) {
        openUri(scm::toUri(uri), uris.size() > 1);
    }
    raise();
    activateWindow();
}

void MainWindow::dbusOpenAndSelect(const QString &uri, const QString &name)
{
    openUri(scm::toUri(uri));
    TabPage *tab = currentTab();
    if (tab != nullptr && !name.isEmpty()) {
        const QString target = scm::uriJoin(tab->uri(), name);
        // 目录加载完成后才能选中，连接只使用一次。
        QMetaObject::Connection *conn = new QMetaObject::Connection;
        *conn = connect(tab->model(), &FileModel::directoryLoaded, tab,
                        [tab, target, conn](const QString &, int) {
                            tab->view()->selectUri(target);
                            QObject::disconnect(*conn);
                            delete conn;
                        });
    }
    raise();
    activateWindow();
}

void MainWindow::dbusShowProperties(const QString &uri)
{
    auto *dialog = new PropertiesDialog({scm::toUri(uri)}, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::dbusShowPreferences(const QString &page)
{
    Q_UNUSED(page);
    showPreferences();
}

// D-Bus 入口：Thunar 的 BulkRename。逐个重命名，
// 与界面批量重命名共用同一套改名逻辑。
void MainWindow::dbusBulkRename(const QString &dirUri, const QStringList &names)
{
    QVector<Entry> entries;
    for (const QString &name : names) {
        Entry e;
        e.name = name;
        e.uri = scm::uriJoin(scm::toUri(dirUri), name);
        entries.append(e);
    }
    if (entries.isEmpty()) {
        return;
    }
    auto *dialog = new BulkRenameDialog(entries, this);
    connect(dialog, &BulkRenameDialog::renameRequested, this,
            [this](const QStringList &uris, const QStringList &newNames) {
                QVector<FileOp::Item> items;
                for (int i = 0; i < uris.size() && i < newNames.size(); ++i) {
                    FileOp::Item item;
                    item.src = uris.at(i);
                    item.dest = newNames.at(i);
                    items.append(item);
                }
                runFileOp(FileOp::Rename, items, this, QStringLiteral("正在重命名"),
                          [this](bool) { refresh(); });
            });
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::dbusActivate()
{
    show();
    raise();
    activateWindow();
}
