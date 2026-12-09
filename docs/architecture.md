# 架构

SCFileManager 由两个可执行文件组成：

| 可执行文件 | 源码 | 作用 |
| --- | --- | --- |
| `SCFileManager` | `main.cpp` + 13 个源文件 | Qt6 图形界面 |
| `scfm-dbus-service` | `dbuscompat.cpp` + `scm.cpp` + `trashstore.cpp` | 无界面 D-Bus 兼容服务 |

两者共用 `scm.cpp`（公共工具）与 `trashstore.cpp`（回收站），因此回收站内容在
界面与 D-Bus 调用之间保持一致。

## 分层

```
┌─────────────────────────────────────────────┐
│ mainwindow.cpp   主窗口：菜单、工具栏、状态栏 │
│ tabpage.cpp      标签页                     │
├─────────────────────────────────────────────┤
│ sidebar.cpp   pathbar.cpp   fileview.cpp    │  视图层
├─────────────────────────────────────────────┤
│ filemodel.cpp   QAbstractTableModel         │  模型层
├─────────────────────────────────────────────┤
│ ops.cpp   dialogs.cpp   settings.cpp        │  操作层
├─────────────────────────────────────────────┤
│ scm.cpp   trashstore.cpp                    │  基础层
└─────────────────────────────────────────────┘
```

## 基础层

### `scm.h` / `scm.cpp`

公共声明与 GIO/Qt 桥接。核心是 `Entry` 结构——目录项属性，模型、视图与文件操作
共用同一份数据：

| 字段 | 含义 |
| --- | --- |
| `name` | 显示名 |
| `uri` | 完整 URI |
| `isDir` / `isSymlink` / `isHidden` / `isExecutable` | 属性标志 |
| `size` / `mtime` / `mode` | 大小、Unix 秒、unix 权限位 |
| `mime` / `typeDesc` / `iconName` | content-type、本地化类型描述、主题图标名 |
| `symlinkTarget` | 符号链接目标 |
| `origPath` | 回收站条目的原始路径 |

`scm` 命名空间提供路径与 URI 互转（`toUri` / `toDisplayPath` / `uriParent` /
`uriBaseName` / `uriJoin`）、展示用格式化（`formatSize` / `formatTime` /
`formatMode`）、图标解析（优先 `GIcon`，其次按 MIME 回退）、目录内不重名的新名称
（`uniqueName`），以及 `entryFromInfo` 把 `GFileInfo` 转成 `Entry`。

调试日志通过 `scm::log` 输出，仅在 `SCM_DEBUG=1` 或 `--debug` 时启用。

### `trashstore.h` / `trashstore.cpp`

回收站存储。**直接读写 `~/.local/share/Trash`，不依赖 gvfs 的 `trash://` 后端。**
目录布局遵循 freedesktop Trash 规范（`files/` 存数据、`info/` 存 `.trashinfo`
元数据），因此 gvfs 存在时两边看到的是同一份数据。

这一层独立出来有两个原因：一是让 `scfm-dbus-service` 能与界面共用回收站；
二是让回收站在没有 gvfs 的环境里仍然可用。

## 模型层

### `filemodel.h` / `filemodel.cpp`

`QAbstractTableModel` 子类，五列：名称、大小、类型、修改时间、位置。

目录枚举在后台线程里用 GIO 同步接口完成，结果通过队列信号 `applyResult`
回到界面线程，不阻塞事件循环。`m_loadToken` 用于丢弃过期的加载结果——快速切换
目录时，旧目录的结果不会覆盖新目录。

排序、隐藏文件过滤、名称过滤都在 `rebuild()` 里重算，不重新枚举目录。

递归搜索（`setSearch`）把匹配条目平铺进同一个模型，`isSearchMode()` 供视图判断。

## 视图层

### `fileview.h` / `fileview.cpp`

封装详细列表与图标两种视图的切换、图标尺寸、拖拽启动与选中项读取。

### `pathbar.h` / `pathbar.cpp`

路径栏，点击上级目录跳转。

### `sidebar.h` / `sidebar.cpp`

侧边栏树：个人位置、设备、网络、书签。

## 操作层

### `ops.h` / `ops.cpp`

`FileOp` 是 `QThread` 子类，支持九种操作：
`Copy`、`Move`、`Trash`、`Delete`、`Restore`、`EmptyTrash`、`MakeDir`、
`NewFile`、`Rename`。

冲突处理是这套设计里最复杂的部分。工作线程遇到目标已存在时，通过
`conflictDetected` 信号把问题交给 GUI 线程，然后阻塞在 `QWaitCondition` 上等待
`answerConflict` 的答复。`setConflictPolicy` 支持"后续全部按此处理"，避免逐个弹窗。

取消通过 `GCancellable` 传播到 GIO 调用。

### `dialogs.h` / `dialogs.cpp`

属性、批量重命名、冲突确认等对话框。

### `settings.h` / `settings.cpp`

配置读写，按 `--profile` 隔离。

## 入口

### `main.cpp`

解析命令行、初始化 `Settings`、决定转发还是本地启动。

单实例逻辑：如果会话总线可用且 `org.sciencelinux.SCFileManager` 已被占用，
请求通过 `forwardToRunning` 转发给已有实例并退出。`--new-window` 绕过转发。
转发失败时照常本地启动，因此在没有会话总线的环境里也能运行。

## 构建

`CMakeLists.txt` 定义两个 `add_executable`。注意全局
`add_compile_definitions(QT_NO_KEYWORDS)`：GLIO 头文件里有名为 `signals` 的结构体
成员，必须关掉 Qt 的关键字宏，否则编译失败。

安装目标包括两个可执行文件、`SCFileManager.desktop`、`SCFileManager.svg`、
XFCE helper 描述文件、三个 D-Bus service 文件与 `scfm-dbus-service.desktop`。
