// SCFileManager - 配置存取实现
// SPDX-License-Identifier: MIT
#include "settings.h"

#include <QDir>
#include <QSettings>
#include <QStandardPaths>

namespace {

QSettings *g_settings = nullptr;

// 配置目录：$XDG_CONFIG_HOME/SCFileManager，取不到时退回 ~/.config。
// 目录不存在时创建。
QString configDir()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString dir = (base.isEmpty() ? QDir::homePath() + QLatin1String("/.config") : base)
                        + QLatin1String("/SCFileManager");
    QDir().mkpath(dir);
    return dir;
}

// 全局 QSettings 单例。尚未 init 时用默认档案兜底，避免调用方踩空指针。
QSettings &store()
{
    if (g_settings == nullptr) {
        Settings::init(QString());
    }
    return *g_settings;
}

// 读取布尔项；键不存在时返回 fallback。
bool getBool(const char *key, bool fallback)
{
    return store().value(QLatin1String(key), fallback).toBool();
}

// 写入布尔项。
void setBool(const char *key, bool value)
{
    store().setValue(QLatin1String(key), value);
}

// 读取整型项；键不存在时返回 fallback。
int getInt(const char *key, int fallback)
{
    return store().value(QLatin1String(key), fallback).toInt();
}

// 写入整型项。
void setInt(const char *key, int value)
{
    store().setValue(QLatin1String(key), value);
}

} // namespace

// 初始化配置存储。profile 为空用 settings.conf，否则用 settings-<profile>.conf，
// 便于同时跑多套互不干扰的配置。重复调用会先释放旧的 QSettings。
void Settings::init(const QString &profile)
{
    const QString name = profile.isEmpty() ? QStringLiteral("settings")
                                           : QStringLiteral("settings-") + profile;
    const QString path = configDir() + QLatin1Char('/') + name + QLatin1String(".conf");
    if (g_settings != nullptr) {
        delete g_settings;
    }
    g_settings = new QSettings(path, QSettings::IniFormat);
}

// 当前配置文件路径，供“关于”与调试输出使用。
QString Settings::filePath()
{
    return store().fileName();
}

// 视图：是否显示隐藏文件。
bool Settings::showHidden() { return getBool("view/showHidden", false); }
// 视图：设置是否显示隐藏文件。
void Settings::setShowHidden(bool on) { setBool("view/showHidden", on); }

// 行为：是否单击打开（默认双击）。
bool Settings::singleClick() { return getBool("behavior/singleClick", false); }
// 行为：设置是否单击打开。
void Settings::setSingleClick(bool on) { setBool("behavior/singleClick", on); }

// 行为：删除前是否确认。默认确认，避免误删。
bool Settings::confirmDelete() { return getBool("behavior/confirmDelete", true); }
// 行为：设置删除前是否确认。
void Settings::setConfirmDelete(bool on) { setBool("behavior/confirmDelete", on); }

// 窗口：是否显示侧边栏。
bool Settings::showSidebar() { return getBool("window/showSidebar", true); }
// 窗口：设置是否显示侧边栏。
void Settings::setShowSidebar(bool on) { setBool("window/showSidebar", on); }

// 窗口：是否显示路径栏。
bool Settings::showPathBar() { return getBool("window/showPathBar", true); }
// 窗口：设置是否显示路径栏。
void Settings::setShowPathBar(bool on) { setBool("window/showPathBar", on); }

// 视图：当前视图模式（0 详细列表，1 图标）。
int Settings::viewMode() { return getInt("view/mode", 0); }
// 视图：设置视图模式。
void Settings::setViewMode(int mode) { setInt("view/mode", mode); }

// 视图：图标尺寸（像素）。
int Settings::iconSize() { return getInt("view/iconSize", 24); }
// 视图：设置图标尺寸。
void Settings::setIconSize(int size) { setInt("view/iconSize", size); }

// 视图：排序依据的列下标。
int Settings::sortColumn() { return getInt("view/sortColumn", 0); }
// 视图：设置排序依据的列。
void Settings::setSortColumn(int column) { setInt("view/sortColumn", column); }

// 视图：排序方向。配置里用 0/1 表示，1 为降序。
Qt::SortOrder Settings::sortOrder()
{
    return getInt("view/sortOrder", 0) == 1 ? Qt::DescendingOrder : Qt::AscendingOrder;
}

// 视图：设置排序方向，降序写 1、升序写 0。
void Settings::setSortOrder(Qt::SortOrder order)
{
    setInt("view/sortOrder", order == Qt::DescendingOrder ? 1 : 0);
}

// 窗口：restoreGeometry 用的几何数据。
QByteArray Settings::windowGeometry()
{
    return store().value(QStringLiteral("window/geometry")).toByteArray();
}

// 窗口：保存几何数据。
void Settings::setWindowGeometry(const QByteArray &data)
{
    store().setValue(QStringLiteral("window/geometry"), data);
}

// 窗口：restoreState 用的工具栏与停靠区状态。
QByteArray Settings::windowState()
{
    return store().value(QStringLiteral("window/state")).toByteArray();
}

// 窗口：保存工具栏与停靠区状态。
void Settings::setWindowState(const QByteArray &data)
{
    store().setValue(QStringLiteral("window/state"), data);
}
