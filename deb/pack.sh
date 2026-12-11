#!/bin/bash
set -euo pipefail

PKG=/pkg
OUT=/out
NAME=f3d-clip
VERSION=${PKG_VERSION:-4.0.1-5}
rm -rf "$PKG"; mkdir -p "$PKG/DEBIAN" "$OUT"
cp -a /stage/. "$PKG/"
chmod 755 "$PKG/usr/bin/f3d-clip" "$PKG/usr/bin/stepview" "$PKG/usr/bin/swview"
chmod 755 "$PKG/usr/share/f3d-clip/transcode_step.py" "$PKG/usr/share/f3d-clip/sw_convert.py"
[ -f "$PKG/usr/share/f3d-clip/sw_to_gltf.py" ] && chmod 755 "$PKG/usr/share/f3d-clip/sw_to_gltf.py"

# 计算运行时依赖：ldd 出的库 -> dpkg 包名
DEPS=$(for f in "$PKG/opt/f3d-clip/bin/f3d" "$PKG/opt/f3d-clip/bin/f3d-step-tess" "$PKG"/opt/f3d-clip/lib/*.so*; do
         [ -e "$f" ] || continue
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
Maintainer: totrytakeoff <totrytakeoff@users.noreply.github.com>
Installed-Size: $(du -sk "$PKG" | cut -f1)
Depends: $DEPS, python3, util-linux, fonts-noto-cjk
Description: F3D CAD viewer with native SolidWorks support, sectioning, measurement and Chinese UI
 F3D 4.0.1 enhanced for mechanical CAD viewing:
  - native SolidWorks (.SLDPRT/.SLDASM) viewer without FreeCAD (display mesh + OCCT B-Rep)
  - Chinese UI, scene hierarchy search, multi-select, right-click context menu, top toolbar
  - dual-plane arbitrary-angle sectioning with face-normal alignment and backface contrast
  - 8 measurement modes (distance, angle, circle, rim, planes, gap, point-to-plane, hole-center)
  - part properties card with SolidWorks material/density, auto-color by part, exploded view
 Built against the distribution VTK/OpenCASCADE.
CTRL

dpkg-deb --build --root-owner-group "$PKG" "$OUT/${NAME}_${VERSION}_amd64.deb"
echo "== deps: $DEPS"
ls -lh "$OUT"
