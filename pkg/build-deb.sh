#!/bin/sh
# 构建 scfilemanager 的 deb 包。
# 用法：./pkg/build-deb.sh
#
# 在 Debian 13 上执行，需要：
#   cmake、g++、pkg-config、qt6-base-dev、libglib2.0-dev
#   librsvg2-bin（提供 rsvg-convert，用于生成 PNG 图标；缺失时只打包 SVG）
set -e

VER=1.0.0
ARCH=amd64
PKG=scfilemanager_${VER}_${ARCH}
ROOT=build/$PKG
BUILD=build/cmake

rm -rf build
mkdir -p "$BUILD" "$ROOT/DEBIAN"

cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$BUILD" -j"$(nproc)"
DESTDIR="$PWD/$ROOT" cmake --install "$BUILD"

# 主题缓存按尺寸查找图标，纯 SVG 在部分主题下不会被 GTK 拾取，
# 因此额外生成几个常用尺寸的 PNG。
if command -v rsvg-convert >/dev/null 2>&1; then
    for s in 48 64 128; do
        dir="$ROOT/usr/share/icons/hicolor/${s}x${s}/apps"
        mkdir -p "$dir"
        rsvg-convert -w "$s" -h "$s" data/SCFileManager.svg -o "$dir/SCFileManager.png"
    done
else
    echo "警告：未找到 rsvg-convert，未生成 PNG 图标。" >&2
    echo "      部分图标主题按尺寸查找图标，纯 SVG 可能不被 GTK 拾取。" >&2
    echo "      安装 librsvg2-bin 后重新打包可补上 48/64/128 三个尺寸。" >&2
fi

cat > "$ROOT/DEBIAN/control" <<EOF
Package: scfilemanager
Version: $VER
Section: utils
Priority: optional
Architecture: $ARCH
Depends: libc6 (>= 2.34), libglib2.0-0t64, libqt6core6t64, libqt6dbus6,
 libqt6gui6, libqt6widgets6, libxcb1, libxcb-cursor0, libxkbcommon-x11-0
Recommends: gvfs, gvfs-backends, librsvg2-common
Provides: x-file-manager
Conflicts: thunar, thunar-data
Replaces: thunar, thunar-data
Maintainer: 刘皓宇 <bensonliu@hnu.edu.cn>
Homepage: https://github.com/BensonLau17/SCFileManager
Description: SCFileManager - ScienceLinux 的文件管理器
 SCFileManager 是 ScienceLinux 的默认文件管理器，基于 Qt6 与 GIO 编写。
 .
 功能：
  * 多标签页浏览，支持拖拽排序与中键关闭
  * 侧边栏：个人位置、设备、网络与书签
  * 详细列表与图标两种视图
  * 复制、移动、重命名、批量重命名、回收站与还原
  * 递归文件名搜索
  * 通过 gvfs 访问 FTP、SMB、SFTP、WebDAV 等远程位置
  * 提供 org.xfce.Thunar、org.xfce.FileManager 与
    org.freedesktop.FileManager1 的 D-Bus 兼容接口
EOF

cat > "$ROOT/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    command -v update-desktop-database >/dev/null 2>&1 && \
        update-desktop-database -q /usr/share/applications || true
    command -v gtk-update-icon-cache >/dev/null 2>&1 && \
        gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
EOF
chmod 0755 "$ROOT/DEBIAN/postinst"

cat > "$ROOT/DEBIAN/postrm" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "remove" ] || [ "$1" = "purge" ]; then
    command -v update-desktop-database >/dev/null 2>&1 && \
        update-desktop-database -q /usr/share/applications || true
    command -v gtk-update-icon-cache >/dev/null 2>&1 && \
        gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor || true
fi
EOF
chmod 0755 "$ROOT/DEBIAN/postrm"

dpkg-deb --build --root-owner-group "$ROOT" "$PKG.deb" >/dev/null
echo "生成: $PKG.deb"
dpkg-deb -I "$PKG.deb" | head -20
