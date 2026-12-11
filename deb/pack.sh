#!/usr/bin/env bash
set -euo pipefail

STAGE=${1:-/stage}
OUT=${2:-/out}
VERSION=${PKG_VERSION:-4.0.1-6}
PKG=$(mktemp -d)
trap 'rm -rf "$PKG"' EXIT
mkdir -p "$PKG/DEBIAN" "$OUT"
cp -a "$STAGE/." "$PKG/"
chmod 755 "$PKG"

mkdir -p "$PKG/usr/share/applications" "$PKG/usr/share/icons/hicolor/256x256/apps"
cp "$PKG/opt/f3d-clip/share/icons/hicolor/256x256/apps/f3d.png" \
  "$PKG/usr/share/icons/hicolor/256x256/apps/f3d-clip.png"
sed -e 's/^Name=.*/Name=F3D-Clip/' -e 's/^TryExec=.*/TryExec=f3d-clip/' \
  -e 's/^Exec=.*/Exec=f3d-clip %f/' -e 's/^Icon=.*/Icon=f3d-clip/' \
  "$PKG/opt/f3d-clip/share/applications/f3d.desktop" > "$PKG/usr/share/applications/f3d-clip.desktop"

cat > "$PKG/DEBIAN/control" <<CTRL
Package: f3d-clip
Version: $VERSION
Section: graphics
Priority: optional
Architecture: amd64
Maintainer: totrytakeoff <totrytakeoff@users.noreply.github.com>
Installed-Size: $(du -sk "$PKG" | cut -f1)
Depends: libc6 (>= 2.35), libgl1, libegl1, libopengl0, libgl1-mesa-dri, libglx-mesa0, libegl-mesa0, libx11-6, libxcursor1, libxext6, libxrender1, python3, util-linux, fonts-noto-cjk
Description: F3D CAD viewer with native SolidWorks support, sectioning, measurement and Chinese UI
 Includes private VTK and OpenCASCADE libraries built for the Ubuntu 22.04
 runtime baseline.
CTRL

dpkg-deb --build --root-owner-group -Zxz -z3 "$PKG" "$OUT/f3d-clip_${VERSION}_amd64.deb"
