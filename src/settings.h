// SCFileManager - 配置存取
// SPDX-License-Identifier: MIT
#ifndef SETTINGS_H
#define SETTINGS_H

#include <QString>
#include <Qt>

// 所有配置项集中在这里，底层是一个 INI 文件：
// ~/.config/SCFileManager/settings.conf（使用 --profile 时带配置文件名）。
class Settings
{
public:
    static void init(const QString &profile = QString());
    static QString filePath();

    static bool showHidden();
    static void setShowHidden(bool on);

    static bool singleClick();
    static void setSingleClick(bool on);

    static bool confirmDelete();
    static void setConfirmDelete(bool on);

    static bool showSidebar();
    static void setShowSidebar(bool on);

    static bool showPathBar();
    static void setShowPathBar(bool on);

    // 0 详细列表，1 图标
    static int viewMode();
    static void setViewMode(int mode);

    static int iconSize();
    static void setIconSize(int size);

    // 0 名称，1 大小，2 类型，3 修改时间
    static int sortColumn();
    static void setSortColumn(int column);

    static Qt::SortOrder sortOrder();
    static void setSortOrder(Qt::SortOrder order);

    static QByteArray windowGeometry();
    static void setWindowGeometry(const QByteArray &data);

    static QByteArray windowState();
    static void setWindowState(const QByteArray &data);
};

#endif // SETTINGS_H
