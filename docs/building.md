# 构建与打包

## 环境

在 Debian 13（trixie）上构建与测试。

```bash
sudo apt-get install -y \
    build-essential cmake pkg-config \
    qt6-base-dev libglib2.0-dev \
    librsvg2-bin
```

- `cmake` >= 3.16
- Qt6 组件：`Core`、`Gui`、`Widgets`、`DBus`
- GIO：`gio-2.0`、`glib-2.0`、`gobject-2.0`（通过 `pkg-config` 查找）
- `librsvg2-bin` 提供 `rsvg-convert`，用于生成 PNG 图标（可选）

## 源码构建

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

产出两个可执行文件：

| 文件 | 说明 |
| --- | --- |
| `build/SCFileManager` | 图形界面 |
| `build/scfm-dbus-service` | D-Bus 兼容服务 |

### 本地安装

```bash
sudo cmake --install build
```

默认安装到 `/usr`。安装内容：

```
/usr/bin/SCFileManager
/usr/bin/scfm-dbus-service
/usr/share/applications/SCFileManager.desktop
/usr/share/applications/scfm-dbus-service.desktop
/usr/share/icons/hicolor/scalable/apps/SCFileManager.svg
/usr/share/xfce4/helpers/SCFileManager.desktop
/usr/share/dbus-1/services/org.xfce.FileManager.service
/usr/share/dbus-1/services/org.xfce.Thunar.service
/usr/share/dbus-1/services/org.xfce.Thunar.FileManager1.service
```

## 打包 deb

```bash
./pkg/build-deb.sh
```

脚本做四件事：

1. 配置、编译、安装到暂存目录 `build/scfilemanager_1.0.0_amd64/`
2. 用 `rsvg-convert` 把 SVG 图标栅格化成 48/64/128 三个尺寸的 PNG
   ——主题缓存按尺寸查找图标，纯 SVG 在部分主题下不会被 GTK 拾取
3. 写入 `DEBIAN/control`、`postinst`、`postrm`
4. `dpkg-deb --build` 产出 `scfilemanager_1.0.0_amd64.deb`

### 包元数据

| 字段 | 值 |
| --- | --- |
| `Package` | `scfilemanager` |
| `Version` | `1.0.0` |
| `Architecture` | `amd64` |
| `Section` | `utils` |
| `Priority` | `optional` |
| `Provides` | `x-file-manager` |
| `Conflicts` / `Replaces` | `thunar`、`thunar-data` |
| `Recommends` | `gvfs`、`gvfs-backends`、`librsvg2-common` |

`Conflicts` 与 `Replaces` 让 SCFileManager 可以直接替换 Thunar。
必须同时声明 `thunar-data`——`org.xfce.FileManager.service` 等 D-Bus 服务文件
由该包提供，只声明 `thunar` 会导致文件覆盖冲突。

### 维护者脚本

- **`postinst`** — `configure` 时刷新桌面数据库与图标缓存
- **`postrm`** — `remove` / `purge` 时同样刷新

两者都用 `command -v` 守卫，缺少 `update-desktop-database` 或
`gtk-update-icon-cache` 时静默跳过，不会让安装失败。

## 验证安装

```bash
sudo apt install ./scfilemanager_1.0.0_amd64.deb
```

不要用 `dpkg -i`：本包声明 `Conflicts: thunar, thunar-data`，apt 能自动移除
Thunar 并补齐依赖，而 `dpkg -i` 遇到已装的 thunar-data 会直接报冲突拒绝安装。

```bash
# 文件清单
dpkg -L scfilemanager

# 依赖是否齐全
ldd /usr/bin/SCFileManager | grep "not found"

# D-Bus 服务是否可用
gdbus introspect --session --dest org.xfce.Thunar \
  --object-path /org/xfce/Thunar
```

## 卸载

```bash
sudo dpkg -r scfilemanager          # 保留配置
sudo dpkg -P scfilemanager          # 清除配置
```

卸载后需要恢复 Thunar：

```bash
sudo apt-get install -y thunar
```
