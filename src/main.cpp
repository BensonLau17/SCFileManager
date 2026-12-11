// SCFileManager - 程序入口、命令行与单实例
// SPDX-License-Identifier: MIT
#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QTimer>

#include "mainwindow.h"
#include "scm.h"
#include "settings.h"

namespace {

// 对外暴露的 D-Bus 接口，xfdesktop、exo-open 以及兼容服务都通过它驱动窗口。
class ScfmAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.sciencelinux.SCFileManager")

public:
    // D-Bus 适配器：把 MainWindow 的槽函数暴露到会话总线上，
    // 供其他应用通过 org.sciencelinux.SCFileManager 调用。
    explicit ScfmAdaptor(MainWindow *window)
        : QDBusAbstractAdaptor(window)
        , m_window(window)
    {
    }

public Q_SLOTS:
    // 打开一组 URI。
    void Open(const QStringList &uris) { m_window->dbusOpen(uris); }
    void OpenAndSelect(const QString &uri, const QString &name)
    {
        m_window->dbusOpenAndSelect(uri, name);
    }
    void ShowProperties(const QString &uri) { m_window->dbusShowProperties(uri); }
    void ShowPreferences(const QString &page) { m_window->dbusShowPreferences(page); }
    void BulkRename(const QString &dirUri, const QStringList &names)
    {
        m_window->dbusBulkRename(dirUri, names);
    }
    void NewWindow(const QString &uri)
    {
        m_window->openUri(uri, true);
        m_window->dbusActivate();
    }
    void Activate() { m_window->dbusActivate(); }
    void FindFiles() { QMetaObject::invokeMethod(m_window, "findFiles", Qt::QueuedConnection); }
    void Quit() { QApplication::quit(); }

private:
    MainWindow *m_window;
};

// 把请求转给已在运行的实例。成功返回 true。
bool forwardToRunning(const QString &method, const QVariantList &args)
{
    QDBusInterface iface(QStringLiteral(SCM_APP_ID), QStringLiteral(SCM_SERVICE_PATH),
                         QStringLiteral(SCM_APP_ID), QDBusConnection::sessionBus());
    if (!iface.isValid()) {
        return false;
    }
    QDBusReply<void> reply = iface.callWithArgumentList(QDBus::Block, method, args);
    return reply.isValid();
}

} // namespace

int main(int argc, char *argv[])
{
    // Qt 需要与 GLib 主循环协作，GIO 的异步回调才能在事件循环里触发。
    qunsetenv("QT_NO_GLIB");

    QApplication app(argc, argv);

    // Qt 默认图标主题是 hicolor，其中没有动作图标，QIcon::fromTheme 全部返回空，
    // 工具栏与侧边栏因此只剩文字。Adwaita 提供完整的 actions 与 places 图标。
    if (QIcon::themeName().isEmpty() || QIcon::themeName() == QLatin1String("hicolor")) {
        QIcon::setThemeName(QStringLiteral("Adwaita"));
    }

    QCoreApplication::setApplicationName(QStringLiteral(SCM_BINARY_NAME));
    QCoreApplication::setApplicationVersion(QStringLiteral(SCM_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("ScienceLinux"));
    QApplication::setDesktopFileName(QStringLiteral("SCFileManager"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("SCFileManager —— ScienceLinux 的文件管理器"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("文件"),
                                 QStringLiteral("要打开的目录或文件"));
    const QCommandLineOption optProfile(
        QStringList() << QStringLiteral("p") << QStringLiteral("profile"),
        QStringLiteral("使用指定的配置档案"), QStringLiteral("名称"));
    const QCommandLineOption optDaemon(
        QStringList() << QStringLiteral("d") << QStringLiteral("daemon-mode"),
        QStringLiteral("关闭窗口后继续驻留"));
    const QCommandLineOption optQuit(
        QStringList() << QStringLiteral("q") << QStringLiteral("quit"),
        QStringLiteral("退出正在运行的实例"));
    const QCommandLineOption optNewWindow(
        QStringList() << QStringLiteral("n") << QStringLiteral("new-window"),
        QStringLiteral("强制打开新窗口"));
    const QCommandLineOption optFind(
        QStringList() << QStringLiteral("f") << QStringLiteral("find-files"),
        QStringLiteral("打开查找文件"));
    const QCommandLineOption optShowPref(
        QStringLiteral("show-pref"),
        QStringLiteral("打开首选项对话框"), QStringLiteral("页面"));
    const QCommandLineOption optDesktopPref(
        QStringLiteral("desktop-pref"),
        QStringLiteral("桌面设置由 xfdesktop 负责，此选项仅打开首选项"),
        QStringLiteral("页面"));
    const QCommandLineOption optDesktop(QStringLiteral("desktop"),
                                        QStringLiteral("忽略：桌面由 xfdesktop 管理"));
    const QCommandLineOption optDesktopOff(
        QStringLiteral("desktop-off"), QStringLiteral("忽略：桌面由 xfdesktop 管理"));
    const QCommandLineOption optWallpaper(
        QStringList() << QStringLiteral("w") << QStringLiteral("set-wallpaper"),
        QStringLiteral("忽略：壁纸由 xfdesktop 管理"), QStringLiteral("文件"));
    const QCommandLineOption optWallpaperMode(
        QStringLiteral("wallpaper-mode"),
        QStringLiteral("忽略：壁纸由 xfdesktop 管理"), QStringLiteral("模式"));
    const QCommandLineOption optDebug(QStringLiteral("debug"),
                                      QStringLiteral("输出调试日志"));

    parser.addOption(optProfile);
    parser.addOption(optDaemon);
    parser.addOption(optQuit);
    parser.addOption(optNewWindow);
    parser.addOption(optFind);
    parser.addOption(optShowPref);
    parser.addOption(optDesktopPref);
    parser.addOption(optDesktop);
    parser.addOption(optDesktopOff);
    parser.addOption(optWallpaper);
    parser.addOption(optWallpaperMode);
    parser.addOption(optDebug);
    parser.process(app);

    if (parser.isSet(optDebug)) {
        scm::setDebug(true);
    }
    Settings::init(parser.value(optProfile));

    const QStringList files = parser.positionalArguments();

    // 退出正在运行的实例。
    if (parser.isSet(optQuit)) {
        if (forwardToRunning(QStringLiteral("Quit"), {})) {
            return 0;
        }
        return 0;
    }

    const bool forceNewWindow = parser.isSet(optNewWindow);
    QDBusConnection bus = QDBusConnection::sessionBus();
    const bool busAvailable = bus.isConnected();
    const bool ownName = busAvailable
                         && bus.registerService(QStringLiteral(SCM_APP_ID));

    // 已有实例且没有要求新窗口：把请求转过去后退出。转发失败说明对方不可用，
    // 这时照常在本地启动，避免在没有会话总线的环境里直接退出。
    if (busAvailable && !ownName && !forceNewWindow) {
        bool forwarded = false;
        if (parser.isSet(optShowPref) || parser.isSet(optDesktopPref)) {
            forwarded = forwardToRunning(QStringLiteral("ShowPreferences"),
                                         {parser.value(optShowPref)});
        } else if (parser.isSet(optFind)) {
            forwarded = forwardToRunning(QStringLiteral("FindFiles"), {});
        } else if (!files.isEmpty()) {
            QStringList uris;
            for (const QString &file : files) {
                uris.append(scm::toUri(file));
            }
            forwarded = forwardToRunning(QStringLiteral("Open"), {uris});
        } else {
            forwarded = forwardToRunning(QStringLiteral("Activate"), {});
        }
        if (forwarded) {
            return 0;
        }
    }

    auto *window = new MainWindow;
    auto *adaptor = new ScfmAdaptor(window);
    Q_UNUSED(adaptor);
    if (ownName) {
        bus.registerObject(QStringLiteral(SCM_SERVICE_PATH), window,
                           QDBusConnection::ExportAdaptors);
    }

    if (parser.isSet(optDaemon)) {
        app.setQuitOnLastWindowClosed(false);
    }

    window->show();

    if (!files.isEmpty()) {
        QStringList uris;
        for (const QString &file : files) {
            uris.append(scm::toUri(file));
        }
        window->dbusOpen(uris);
    }
    if (parser.isSet(optShowPref) || parser.isSet(optDesktopPref)) {
        QTimer::singleShot(0, window, [window]() { window->dbusShowPreferences(QString()); });
    }
    if (parser.isSet(optFind)) {
        QTimer::singleShot(0, window,
                           [window]() { QMetaObject::invokeMethod(window, "findFiles"); });
    }

    return app.exec();
}

#include "main.moc"
