# SCFileManager

ScienceLinux 的默认文件管理器。基于 Qt6 与 GIO 编写，MIT 许可。

SCFileManager 的目标是成为 XFCE 桌面上 Thunar 的完整替代品：既有独立的图形界面，
也提供 Thunar 与 freedesktop 的 D-Bus 接口，因此依赖 Thunar 接口的桌面组件
（面板插件、其他应用的"在文件管理器中显示"）无需修改即可工作。

## 功能

- **多标签页浏览** — 支持标签拖拽排序、中键关闭
- **侧边栏** — 个人位置（主目录、桌面、文档、下载、音乐、图片、视频、回收站）、
  设备、网络（网络浏览、连接到服务器）与书签
- **两种视图** — 详细列表（名称、大小、类型、修改时间、位置）与图标视图
- **文件操作** — 复制、移动、重命名、批量重命名、新建文件与文件夹、回收站与还原、
  永久删除，全部带进度与冲突处理
- **递归文件名搜索** — 结果平铺在同一个视图中
- **远程位置** — 通过 gvfs 访问 FTP、SMB、SFTP、WebDAV 等
- **D-Bus 兼容层** — 提供 `org.xfce.Thunar`、`org.xfce.FileManager`、
  `org.xfce.Trash` 与 `org.freedesktop.FileManager1` 接口

## 截图

主界面（详细列表视图）：

![SCFileManager 主界面](docs/screenshot-main.png)

## 安装

### 从 deb 包

```bash
sudo apt install ./scfilemanager_1.0.0_amd64.deb
```

用 `apt install` 而不是 `dpkg -i`：本包声明 `Conflicts: thunar, thunar-data`，
apt 会自动移除 Thunar 并补齐依赖；`dpkg -i` 遇到已装的 thunar-data 会直接
报冲突拒绝安装。

安装后提供 `x-file-manager` 虚拟包，Thunar 被移除。

### 从源码

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
sudo cmake --install build
```

详细构建说明见 [docs/building.md](docs/building.md)。

## 依赖

| 类型 | 包 |
| --- | --- |
| 构建 | `cmake` (>= 3.16)、`g++`、`pkg-config`、`qt6-base-dev`、`libglib2.0-dev` |
| 运行 | `libc6` (>= 2.34)、`libglib2.0-0t64`、`libqt6core6t64`、`libqt6dbus6`、`libqt6gui6`、`libqt6widgets6`、`libxcb1`、`libxcb-cursor0`、`libxkbcommon-x11-0` |
| 推荐 | `gvfs`、`gvfs-backends`（远程位置）、`librsvg2-common`（图标栅格化） |

## 命令行

```
SCFileManager [选项] [文件或目录...]

  -p, --profile <名称>   使用指定的配置档案
  -d, --daemon-mode      关闭窗口后继续驻留
  -q, --quit             退出正在运行的实例
  -n, --new-window       强制打开新窗口，不转发给已有实例
  -f, --find-files       打开查找文件
      --show-pref [页面] 打开首选项对话框
      --desktop-pref     打开首选项（桌面由 xfdesktop 负责，此选项仅打开首选项）
      --debug            输出调试日志
  -h, --help             显示帮助
  -v, --version          显示版本

  以下选项为兼容 Thunar 调用方而保留，SCFileManager 中被忽略
  （桌面与壁纸由 xfdesktop 管理）：
      --desktop  --desktop-off  -w, --set-wallpaper <文件>  --wallpaper-mode <模式>
```

不带参数启动时，如果已有实例在运行，请求会通过 D-Bus 转发给该实例并退出；
`--new-window` 可绕过转发。转发失败时照常在本地启动，因此在没有会话总线的
环境里也能运行。

## 架构

```
src/
  scm.{h,cpp}          公共层：Entry 结构、路径/URI 互转、格式化、图标解析
  trashstore.{h,cpp}   回收站存储（freedesktop 规范，不依赖 gvfs）
  settings.{h,cpp}     配置读写
  filemodel.{h,cpp}    目录模型（后台线程枚举，队列信号回界面线程）
  fileview.{h,cpp}     详细列表与图标视图
  pathbar.{h,cpp}      路径栏
  sidebar.{h,cpp}      侧边栏
  tabpage.{h,cpp}      标签页
  mainwindow.{h,cpp}   主窗口
  ops.{h,cpp}          文件操作线程（复制/移动/回收站/删除/还原）
  dialogs.{h,cpp}      对话框
  main.cpp             入口与命令行解析
  dbuscompat.cpp       D-Bus 兼容服务（独立可执行文件 scfm-dbus-service）
```

详见 [docs/architecture.md](docs/architecture.md)。

## D-Bus 接口

`scfm-dbus-service` 占用三个总线名并导出四个接口，共 24 个方法：

| 总线名 | 接口 | 方法数 |
| --- | --- | --- |
| `org.xfce.FileManager` | `org.xfce.FileManager` | 16 |
| `org.xfce.Thunar` | `org.xfce.Thunar` | 1 |
| `org.xfce.Thunar` | `org.xfce.Trash` | 4 |
| `org.freedesktop.FileManager1` | `org.freedesktop.FileManager1` | 3 |

详见 [docs/dbus.md](docs/dbus.md)。

## 回收站

回收站直接读写 `~/.local/share/Trash`，遵循 freedesktop Trash 规范，
**不依赖 gvfs 的 `trash://` 后端**。目录布局符合规范，因此 gvfs 存在时
两者看到的是同一份数据。

## 许可

MIT，见 [LICENSE](LICENSE)。
