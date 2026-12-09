// SCFileManager - 侧边栏实现
// SPDX-License-Identifier: MIT
#include "sidebar.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QHeaderView>
#include <QMimeData>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>

namespace {

const int kUriRole = Qt::UserRole + 1;
const int kActionRole = Qt::UserRole + 2;

// GObject 信号回调需要静态函数，这里转发给实例。
void onMonitorChanged(GVolumeMonitor *monitor, gpointer data)
{
    Q_UNUSED(monitor);
    if (auto *bar = static_cast<SideBar *>(data)) {
        bar->reload();
    }
}

// 读 XDG 用户目录环境变量（如 XDG_DOCUMENTS_DIR），未设置时退回 ~/fallback。
QString xdgDir(const char *envName, const QString &fallback)
{
    const QByteArray env = qgetenv(envName);
    if (!env.isEmpty()) {
        return QString::fromUtf8(env);
    }
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
               .isEmpty()
           ? QDir::homePath() + QLatin1String("/") + fallback
           : QDir::homePath() + QLatin1String("/") + fallback;
}

struct MountData {
    SideBar *bar;
    QString uri;
};

// 卷挂载完成的异步回调。成功后刷新侧边栏；MountData 里带 URI 时
// 再导航过去（用于“挂载并打开”）。回调在 GIO 线程，用队列连接回界面线程。
void onVolumeMounted(GObject *source, GAsyncResult *res, gpointer data)
{
    auto *md = static_cast<MountData *>(data);
    GError *err = nullptr;
    g_volume_mount_finish(G_VOLUME(source), res, &err);
    if (err == nullptr && md->bar != nullptr) {
        QMetaObject::invokeMethod(md->bar, "reload", Qt::QueuedConnection);
        if (!md->uri.isEmpty()) {
            QMetaObject::invokeMethod(
                md->bar, [bar = md->bar, uri = md->uri]() { Q_EMIT bar->navigated(uri); },
                Qt::QueuedConnection);
        }
    } else if (err != nullptr) {
        scm::log("挂载失败: %s", err->message);
    }
    g_clear_error(&err);
    delete md;
}

} // namespace

// 构造侧边栏：隐藏表头、单列、只接受拖放。
// 订阅 GVolumeMonitor 的四个信号，挂载状态变化时自动重载。
SideBar::SideBar(QWidget *parent)
    : QTreeWidget(parent)
{
    setHeaderHidden(true);
    setColumnCount(1);
    setRootIsDecorated(true);
    setIndentation(12);
    setUniformRowHeights(true);
    setExpandsOnDoubleClick(false);
    setDragDropMode(QAbstractItemView::DropOnly);
    setAcceptDrops(true);
    setContextMenuPolicy(Qt::NoContextMenu);
    header()->setStretchLastSection(true);

    connect(this, &QTreeWidget::itemActivated, this, &SideBar::onItemActivated);
    connect(this, &QTreeWidget::itemClicked, this, &SideBar::onItemActivated);

    m_monitor = g_volume_monitor_get();
    g_signal_connect(m_monitor, "mount-added", G_CALLBACK(onMonitorChanged), this);
    g_signal_connect(m_monitor, "mount-removed", G_CALLBACK(onMonitorChanged), this);
    g_signal_connect(m_monitor, "volume-added", G_CALLBACK(onMonitorChanged), this);
    g_signal_connect(m_monitor, "volume-removed", G_CALLBACK(onMonitorChanged), this);

    reload();
}

// 析构：释放持有的 GVolume 引用。
SideBar::~SideBar()
{
    for (GVolume *v : m_volumes) {
        g_object_unref(v);
    }
    m_volumes.clear();
}

// 添加一个分组标题行（个人/设备/网络/书签），不可选中、不可放置。
QTreeWidgetItem *SideBar::addGroup(const QString &title)
{
    auto *item = new QTreeWidgetItem(this);
    item->setText(0, title);
    item->setFlags(Qt::ItemIsEnabled);
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
    item->setExpanded(true);
    return item;
}

// 在分组下添加一个位置条目。actionId 非空表示这是动作项
// （connect-server、mount），点击时不导航而是发 actionRequested。
QTreeWidgetItem *SideBar::addPlace(QTreeWidgetItem *group, const QString &label,
                                   const QString &icon, const QString &uri,
                                   const QString &actionId)
{
    auto *item = new QTreeWidgetItem(group);
    item->setText(0, label);
    item->setIcon(0, scm::themedIcon(icon, QStringLiteral("folder")));
    item->setData(0, kUriRole, uri);
    item->setData(0, kActionRole, actionId);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled);
    return item;
}

// 重建整棵树：个人位置、设备（已挂载卷 + 未挂载卷）、网络、书签。
// 已挂载卷里跳过主目录与根目录——它们已由“主目录”和“文件系统”覆盖。
void SideBar::reload()
{
    clear();
    for (GVolume *v : m_volumes) {
        g_object_unref(v);
    }
    m_volumes.clear();

    const QString home = QDir::homePath();

    QTreeWidgetItem *personal = addGroup(QStringLiteral("个人"));
    addPlace(personal, QStringLiteral("主目录"), QStringLiteral("user-home"), scm::toUri(home));
    addPlace(personal, QStringLiteral("桌面"), QStringLiteral("user-desktop"),
             scm::toUri(home + QLatin1String("/Desktop")));
    addPlace(personal, QStringLiteral("文档"), QStringLiteral("folder-documents"),
             scm::toUri(xdgDir("XDG_DOCUMENTS_DIR", QStringLiteral("Documents"))));
    addPlace(personal, QStringLiteral("下载"), QStringLiteral("folder-download"),
             scm::toUri(xdgDir("XDG_DOWNLOAD_DIR", QStringLiteral("Downloads"))));
    addPlace(personal, QStringLiteral("音乐"), QStringLiteral("folder-music"),
             scm::toUri(xdgDir("XDG_MUSIC_DIR", QStringLiteral("Music"))));
    addPlace(personal, QStringLiteral("图片"), QStringLiteral("folder-pictures"),
             scm::toUri(xdgDir("XDG_PICTURES_DIR", QStringLiteral("Pictures"))));
    addPlace(personal, QStringLiteral("视频"), QStringLiteral("folder-videos"),
             scm::toUri(xdgDir("XDG_VIDEOS_DIR", QStringLiteral("Videos"))));
    addPlace(personal, QStringLiteral("回收站"), QStringLiteral("user-trash"),
             scm::trashUri());

    QTreeWidgetItem *devices = addGroup(QStringLiteral("设备"));
    addPlace(devices, QStringLiteral("文件系统"), QStringLiteral("drive-harddisk"),
             QStringLiteral("file:///"));

    if (m_monitor != nullptr) {
        GList *mounts = g_volume_monitor_get_mounts(m_monitor);
        for (GList *l = mounts; l != nullptr; l = l->next) {
            auto *mount = static_cast<GMount *>(l->data);
            GFile *root = g_mount_get_root(mount);
            char *uri = root != nullptr ? g_file_get_uri(root) : nullptr;
            char *name = g_mount_get_name(mount);
            const QString label = QString::fromUtf8(name != nullptr ? name : "卷");
            const QString target = QString::fromUtf8(uri != nullptr ? uri : "");
            // 主目录所在的挂载点已经由“主目录”覆盖，不重复列出。
            if (!target.isEmpty() && target != scm::toUri(home)
                && target != QStringLiteral("file:///")) {
                addPlace(devices, label, QStringLiteral("drive-removable-media"), target);
            }
            g_free(uri);
            g_free(name);
            if (root != nullptr) {
                g_object_unref(root);
            }
            g_object_unref(mount);
        }
        g_list_free(mounts);

        GList *volumes = g_volume_monitor_get_volumes(m_monitor);
        for (GList *l = volumes; l != nullptr; l = l->next) {
            auto *volume = static_cast<GVolume *>(l->data);
            GMount *mount = g_volume_get_mount(volume);
            if (mount != nullptr) {
                g_object_unref(mount);
                g_object_unref(volume);
                continue;
            }
            char *name = g_volume_get_name(volume);
            const QString label = QString::fromUtf8(name != nullptr ? name : "卷");
            g_free(name);

            m_volumes.append(G_VOLUME(g_object_ref(volume)));
            auto *item = addPlace(devices, label + QStringLiteral("（未挂载）"),
                                  QStringLiteral("drive-removable-media"), QString(),
                                  QStringLiteral("mount"));
            item->setData(0, kActionRole + 1, m_volumes.size() - 1);
            g_object_unref(volume);
        }
        g_list_free(volumes);
    }

    QTreeWidgetItem *network = addGroup(QStringLiteral("网络"));
    addPlace(network, QStringLiteral("网络浏览"), QStringLiteral("network-workgroup"),
             QStringLiteral("network:///"));
    addPlace(network, QStringLiteral("连接到服务器…"), QStringLiteral("network-server"),
             QString(), QStringLiteral("connect-server"));

    m_bookmarkGroup = addGroup(QStringLiteral("书签"));
    loadBookmarks();
}

// 书签文件路径：$XDG_CONFIG_HOME/SCFileManager/bookmarks。目录不存在时创建。
QString SideBar::bookmarksPath() const
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString dir = (base.isEmpty() ? QDir::homePath() + QLatin1String("/.config") : base)
                        + QLatin1String("/SCFileManager");
    QDir().mkpath(dir);
    return dir + QLatin1String("/bookmarks");
}

// 读取书签文件。每行 “URI<TAB>标签”，缺标签时用 URI 最后一段代替。
// 书签文件不存在时先从 GTK 书签导入，避免用户已有书签丢失。
void SideBar::loadBookmarks()
{
    if (m_bookmarkGroup == nullptr) {
        return;
    }
    QFile file(bookmarksPath());
    if (!file.exists()) {
        importGtkBookmarks();
    }
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        const int tab = line.indexOf(QLatin1Char('\t'));
        const QString uri = tab < 0 ? line : line.left(tab);
        const QString label = tab < 0 ? scm::uriBaseName(uri) : line.mid(tab + 1);
        addPlace(m_bookmarkGroup, label, QStringLiteral("user-bookmarks"), uri);
    }
}

// 首次运行时把 GTK 书签导入进来，这样 xfdesktop 里已有的书签不会丢。
void SideBar::importGtkBookmarks()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString path = (base.isEmpty() ? QDir::homePath() + QLatin1String("/.config") : base)
                         + QLatin1String("/gtk-3.0/bookmarks");
    QFile src(path);
    if (!src.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    QFile dst(bookmarksPath());
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream in(&src);
    QTextStream out(&dst);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty()) {
            continue;
        }
        out << line << "\n";
    }
}

// 把书签分组的内容写回文件。
void SideBar::saveBookmarks()
{
    QFile file(bookmarksPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return;
    }
    QTextStream out(&file);
    if (m_bookmarkGroup == nullptr) {
        return;
    }
    for (int i = 0; i < m_bookmarkGroup->childCount(); ++i) {
        QTreeWidgetItem *item = m_bookmarkGroup->child(i);
        out << item->data(0, kUriRole).toString() << "\t" << item->text(0) << "\n";
    }
}

// 添加书签。已存在或 URI 为空时返回 false，不重复添加。
bool SideBar::addBookmark(const QString &uri, const QString &label)
{
    if (m_bookmarkGroup == nullptr || uri.isEmpty() || isBookmarked(uri)) {
        return false;
    }
    addPlace(m_bookmarkGroup, label.isEmpty() ? scm::uriBaseName(uri) : label,
             QStringLiteral("user-bookmarks"), uri);
    saveBookmarks();
    return true;
}

// 移除指定 URI 的书签。
bool SideBar::removeBookmark(const QString &uri)
{
    if (m_bookmarkGroup == nullptr) {
        return false;
    }
    for (int i = 0; i < m_bookmarkGroup->childCount(); ++i) {
        QTreeWidgetItem *item = m_bookmarkGroup->child(i);
        if (item->data(0, kUriRole).toString() == uri) {
            delete m_bookmarkGroup->takeChild(i);
            saveBookmarks();
            return true;
        }
    }
    return false;
}

// 判断指定 URI 是否已在书签中。
bool SideBar::isBookmarked(const QString &uri) const
{
    if (m_bookmarkGroup == nullptr) {
        return false;
    }
    for (int i = 0; i < m_bookmarkGroup->childCount(); ++i) {
        if (m_bookmarkGroup->child(i)->data(0, kUriRole).toString() == uri) {
            return true;
        }
    }
    return false;
}

// 条目被点击或回车激活。三类分支：
// connect-server → 发 actionRequested；mount → 异步挂载该卷；其余 → 发 navigated。
void SideBar::onItemActivated(QTreeWidgetItem *item, int)
{
    if (item == nullptr) {
        return;
    }
    const QString action = item->data(0, kActionRole).toString();
    const QString uri = item->data(0, kUriRole).toString();

    if (action == QLatin1String("connect-server")) {
        Q_EMIT actionRequested(action, QString());
        return;
    }
    if (action == QLatin1String("mount")) {
        const int index = item->data(0, kActionRole + 1).toInt();
        if (index >= 0 && index < m_volumes.size()) {
            auto *md = new MountData{this, QString()};
            g_volume_mount(m_volumes.at(index), G_MOUNT_MOUNT_NONE, nullptr, nullptr,
                           onVolumeMounted, md);
        }
        return;
    }
    if (!uri.isEmpty()) {
        Q_EMIT navigated(uri);
    }
}

// 拖入：只接受带 URL 的拖放（文件拖到侧边栏位置）。
void SideBar::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

// 拖动经过：指针下有条目且数据含 URL 时接受，否则忽略。
void SideBar::dragMoveEvent(QDragMoveEvent *event)
{
    QTreeWidgetItem *item = itemAt(event->position().toPoint());
    if (item != nullptr && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

// 放下：把拖入的文件 URI 列表与目标位置一起发 dropRequested，
// 由主窗口决定是复制还是移动。
void SideBar::dropEvent(QDropEvent *event)
{
    QTreeWidgetItem *item = itemAt(event->position().toPoint());
    if (item == nullptr || !event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }
    const QString target = item->data(0, kUriRole).toString();
    if (target.isEmpty()) {
        event->ignore();
        return;
    }
    QStringList uris;
    const QList<QUrl> urls = event->mimeData()->urls();
    for (const QUrl &u : urls) {
        uris.append(u.toString());
    }
    if (uris.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    Q_EMIT dropRequested(uris, target, event->dropAction());
}
