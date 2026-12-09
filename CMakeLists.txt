cmake_minimum_required(VERSION 3.16)

project(SCFileManager VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

# GLIO 头文件里有名为 signals 的结构体成员，必须关掉 Qt 的关键字宏。
add_compile_definitions(QT_NO_KEYWORDS)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(GNUInstallDirs)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0 glib-2.0 gobject-2.0)

# 主程序：Qt6 界面 + GIO 文件与回收站支持。
add_executable(SCFileManager
    src/main.cpp
    src/scm.cpp
    src/settings.cpp
    src/filemodel.cpp
    src/fileview.cpp
    src/pathbar.cpp
    src/sidebar.cpp
    src/tabpage.cpp
    src/mainwindow.cpp
    src/ops.cpp
    src/dialogs.cpp
    src/trashstore.cpp
)

target_link_libraries(SCFileManager
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::DBus
        PkgConfig::GIO
)

# 无界面兼容服务：占用 Thunar 与 freedesktop 的总线名。
# 它与主程序共用回收站实现，保证两边的回收站内容一致。
add_executable(scfm-dbus-service
    src/dbuscompat.cpp
    src/scm.cpp
    src/trashstore.cpp
)
target_link_libraries(scfm-dbus-service
    PRIVATE
        Qt6::Core
        Qt6::Gui
        PkgConfig::GIO
)

install(TARGETS SCFileManager scfm-dbus-service
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

install(FILES data/SCFileManager.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")

install(FILES data/SCFileManager.svg
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")

install(FILES data/xfce4-helper/SCFileManager.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/xfce4/helpers")

install(FILES
    data/dbus/org.xfce.Thunar.service
    data/dbus/org.xfce.FileManager.service
    data/dbus/org.xfce.Thunar.FileManager1.service
    DESTINATION "${CMAKE_INSTALL_DATADIR}/dbus-1/services")

install(FILES data/scfm-dbus-service.desktop
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
