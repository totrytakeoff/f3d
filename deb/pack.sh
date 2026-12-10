#!/bin/bash
set -euo pipefail

PKG=/pkg
OUT=/out
NAME=f3d-clip
VERSION=4.0.1-2
rm -rf "$PKG"; mkdir -p "$PKG/DEBIAN" "$OUT"
cp -a /stage/. "$PKG/"
chmod 755 "$PKG/usr/bin/f3d-clip" "$PKG/usr/bin/stepview" "$PKG/usr/bin/swview"
chmod 755 "$PKG/usr/share/f3d-clip/transcode_step.py" "$PKG/usr/share/f3d-clip/sw_to_gltf.py"

# 计算运行时依赖：ldd 出的库 -> dpkg 包名
DEPS=$(for f in "$PKG/opt/f3d-clip/bin/f3d" "$PKG"/opt/f3d-clip/lib/*.so*; do
         ldd "$f" 2>/dev/null | awk '{print $3}'
       done | grep '^/' | sort -u | while read -r lib; do
         dpkg -S "$lib" 2>/dev/null | cut -d: -f1
       done | sort -u | grep -v '^$' | paste -sd, -)

cat > "$PKG/DEBIAN/control" <<CTRL
Package: $NAME
Version: $VERSION
Section: graphics
Priority: optional
Architecture: amd64
Maintainer: f3d-clip local build <root@localhost>
Installed-Size: $(du -sk "$PKG" | cut -f1)
Depends: $DEPS, python3, util-linux
Recommends: fonts-noto-cjk
Suggests: freecad
Description: F3D 3D viewer with clipping plane, selection, hierarchy search and measurement
 F3D 4.0.1 rebuilt from source with local patches:
  - axis-aligned clipping plane with a draggable widget
  - click-to-select synced with the scene hierarchy, with outline and zoom
  - search box in the scene hierarchy panel
  - double-click a tree row to isolate a part
  - two-point surface distance measurement
  - swview for SolidWorks conversion through external FreeCADOpenSW
 Built against the distribution VTK/OpenCASCADE.
CTRL

dpkg-deb --build --root-owner-group "$PKG" "$OUT/${NAME}_${VERSION}_amd64.deb"
echo "== deps: $DEPS"
ls -lh "$OUT"
