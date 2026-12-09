# D-Bus 接口

`scfm-dbus-service` 是无界面服务，占用三个会话总线名，导出四个接口，共 24 个方法。
它让依赖 Thunar 的桌面组件与其他应用无需修改即可与 SCFileManager 协作。

## 总线名与接口

| 总线名 | 接口 | 方法数 |
| --- | --- | --- |
| `org.xfce.FileManager` | `org.xfce.FileManager` | 16 |
| `org.xfce.Thunar` | `org.xfce.Thunar` | 1 |
| `org.xfce.Thunar` | `org.xfce.Trash` | 4 |
| `org.freedesktop.FileManager1` | `org.freedesktop.FileManager1` | 3 |

服务文件位于 `data/dbus/`：

| 文件 | `Name=` |
| --- | --- |
| `org.xfce.FileManager.service` | `org.xfce.FileManager` |
| `org.xfce.Thunar.service` | `org.xfce.Thunar` |
| `org.xfce.Thunar.FileManager1.service` | `org.freedesktop.FileManager1` |

## `org.xfce.FileManager`

Thunar 的主接口，16 个方法。

| 方法 | 用途 |
| --- | --- |
| `DisplayFolder(uri, display, startup_id)` | 打开目录 |
| `DisplayFolderAndSelect(uri, filename, display, startup_id)` | 打开目录并选中文件 |
| `DisplayFileProperties(uri, display, startup_id)` | 显示属性对话框 |
| `DisplayApplicationChooserDialog(uri, open, preselect_default_checkbox, display, startup_id)` | 显示"用其他应用打开" |
| `DisplayPreferencesDialog(display, startup_id)` | 显示首选项 |
| `Launch(uri, display, startup_id)` | 用默认应用打开 |
| `Execute(working_directory, uri, files, display, startup_id)` | 执行命令 |
| `LaunchFiles(working_directory, filenames, display, startup_id)` | 用默认应用打开多个文件 |
| `CopyTo(working_directory, source_filenames, target_filenames, display, startup_id)` | 复制到指定目标 |
| `CopyInto(working_directory, source_filenames, target_filename, display, startup_id)` | 复制进目录 |
| `MoveInto(working_directory, source_filenames, target_filename, display, startup_id)` | 移动进目录 |
| `LinkInto(working_directory, source_filenames, target_filename, display, startup_id)` | 创建链接 |
| `UnlinkFiles(working_directory, filenames, display, startup_id)` | 删除链接 |
| `RenameFile(working_directory, filename, display, startup_id)` | 重命名 |
| `CreateFile(working_directory, filename, display, startup_id)` | 新建文件 |
| `CreateFileFromTemplate(working_directory, template_filename, display, startup_id)` | 从模板新建 |

## `org.xfce.Thunar`

| 方法 | 用途 |
| --- | --- |
| `BulkRename(working_directory, filenames, display, startup_id)` | 批量重命名 |

## `org.xfce.Trash`

| 方法 | 用途 |
| --- | --- |
| `DisplayTrash(display, startup_id)` | 打开回收站视图 |
| `EmptyTrash(display, startup_id)` | 清空回收站 |
| `MoveToTrash(source_filenames, display, startup_id)` | 移入回收站 |
| `QueryTrash()` | 查询回收站是否有内容 |

回收站操作走 `trashstore` 实现，直接读写 `~/.local/share/Trash`，
不依赖 gvfs。

## `org.freedesktop.FileManager1`

freedesktop 标准接口，3 个方法。

| 方法 | 用途 |
| --- | --- |
| `ShowFolders(URIs, startupId)` | 显示目录 |
| `ShowItems(URIs, startupId)` | 显示并选中条目 |
| `ShowItemProperties(URIs, startupId)` | 显示属性 |

## 参数约定

- **`display`** — X11 显示名，通常为空字符串
- **`startup_id`** — 启动通知 ID，通常为空字符串
- **`working_directory`** — 相对路径的基准目录
- **`filenames` / `source_filenames`** — 文件名数组（`as`），相对于
  `working_directory`
- **`URIs`** — 完整 URI 数组（`as`）

D-Bus 方法参数是一个元组，**按位置取子值**；用字典查找会失败。
这一点在 `dbuscompat.cpp` 的处理函数里有明确注释。

## 验证

服务启动后可用以下命令确认：

```bash
# 占用情况
gdbus call --session --dest org.freedesktop.DBus \
  --object-path /org/freedesktop/DBus \
  --method org.freedesktop.DBus.ListNames | tr ',' '\n' | grep -i "xfce\|FileManager"

# 接口自省
gdbus introspect --session --dest org.xfce.Thunar \
  --object-path /org/xfce/Thunar
```
