#!/usr/bin/env bash
# Build a portable x86_64 AppImage from a staged /opt/f3d-clip + /usr tree.
# Usage: build-appimage.sh <stage_dir> <out_dir> <version>
set -euo pipefail

STAGE=${1:?usage: build-appimage.sh <stage_dir> <out_dir> <version>}
OUT=${2:?usage: build-appimage.sh <stage_dir> <out_dir> <version>}
VERSION=${3:-4.0.1-5}

APPDIR=$(mktemp -d /tmp/f3d-clip-appdir.XXXXXX)
trap 'rm -rf "$APPDIR"' EXIT

mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share" "$OUT"
cp -a "$STAGE/opt/f3d-clip/." "$APPDIR/usr/"
cp -a "$STAGE/usr/share/f3d-clip" "$APPDIR/usr/share/"
cp -a "$STAGE/usr/bin/stepview" "$STAGE/usr/bin/swview" "$APPDIR/usr/bin/"
chmod 755 "$APPDIR/usr/bin/stepview" "$APPDIR/usr/bin/swview" \
          "$APPDIR/usr/share/f3d-clip/transcode_step.py" \
          "$APPDIR/usr/share/f3d-clip/sw_convert.py"

# Bundle CJK font if available on build host
mkdir -p "$APPDIR/usr/share/fonts"
for font in /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
            /usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc; do
  if [ -f "$font" ]; then
    cp -L "$font" "$APPDIR/usr/share/fonts/NotoSansCJK-Regular.ttc"
    break
  fi
done

# Bundle non-core shared libraries required by f3d, f3d-step-tess, and bundled .so files
is_excluded() {
  case "$(basename "$1")" in
    linux-vdso.so*|ld-linux*.so*|libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|libresolv.so*|\
    libGL.so*|libGLX.so*|libGLdispatch.so*|libEGL.so*|libOpenGL.so*|libdrm.so*|libgbm.so*|\
    libX11.so*|libX11-xcb.so*|libxcb*.so*|libXext.so*|libXrender.so*|libXfixes.so*|libXdamage.so*|\
    libXxf86vm.so*|libXau.so*|libXdmcp.so*|libwayland-*.so*|libxkbcommon.so*|\
    libfontconfig.so*|libfreetype.so*|libz.so*|libstdc++.so*|libgcc_s.so*|libgomp.so*|\
    libdbus-1.so*|libsystemd.so*|libudev.so*)
      return 0 ;;
    *) return 1 ;;
  esac
}

collect_libs() {
  local target=$1
  ldd "$target" 2>/dev/null | awk '/=> \// {print $3}' | while read -r lib; do
    [ -f "$lib" ] || continue
    is_excluded "$lib" && continue
    local base
    base=$(basename "$lib")
    if [ ! -e "$APPDIR/usr/lib/$base" ]; then
      cp -L "$lib" "$APPDIR/usr/lib/$base"
    fi
  done
}

collect_libs "$APPDIR/usr/bin/f3d"
collect_libs "$APPDIR/usr/bin/f3d-step-tess"
# Two passes to catch transitive dependencies of bundled libs
for _pass in 1 2; do
  for so in "$APPDIR"/usr/lib/*.so*; do
    [ -f "$so" ] && collect_libs "$so"
  done
done

# Wrapper f3d-clip inside AppDir
cat > "$APPDIR/usr/bin/f3d-clip" <<'WRAP'
#!/bin/sh
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
export LD_LIBRARY_PATH="$HERE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
if [ -f "$HERE/share/fonts/NotoSansCJK-Regular.ttc" ]; then
  exec "$HERE/bin/f3d" --font-file="$HERE/share/fonts/NotoSansCJK-Regular.ttc" "$@"
fi
exec "$HERE/bin/f3d" "$@"
WRAP
chmod 755 "$APPDIR/usr/bin/f3d-clip"

# AppRun dispatches .sldprt/.sldasm -> swview, .step/.stp -> stepview, others -> f3d-clip
cat > "$APPDIR/AppRun" <<'APPRUN'
#!/bin/sh
set -e
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export PATH="$HERE/usr/bin:$PATH"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

if [ "$#" -ge 1 ]; then
  ext=$(printf '%s' "${1##*.}" | tr 'A-Z' 'a-z')
  case "$ext" in
    sldprt|sldasm)
      exec "$HERE/usr/bin/swview" "$@"
      ;;
    step|stp)
      exec "$HERE/usr/bin/stepview" "$@"
      ;;
  esac
fi
exec "$HERE/usr/bin/f3d-clip" "$@"
APPRUN
chmod 755 "$APPDIR/AppRun"

cat > "$APPDIR/f3d-clip.desktop" <<'DESK'
[Desktop Entry]
Type=Application
Name=F3D-Clip CAD Viewer
Comment=Fast CAD viewer for STEP and SolidWorks with sectioning and measurement
Exec=AppRun %F
Icon=f3d
Categories=Graphics;3DGraphics;Engineering;
Terminal=false
DESK

cp -L "$APPDIR/usr/share/icons/hicolor/256x256/apps/f3d.png" "$APPDIR/f3d.png"
ln -sf f3d.png "$APPDIR/.DirIcon"

# Ensure appimagetool is available
APPIMAGETOOL=${APPIMAGETOOL:-appimagetool}
if ! command -v "$APPIMAGETOOL" >/dev/null 2>&1; then
  APPIMAGETOOL=/tmp/appimagetool-x86_64.AppImage
  if [ ! -x "$APPIMAGETOOL" ]; then
    curl -fSL -o "$APPIMAGETOOL" \
      https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
    chmod +x "$APPIMAGETOOL"
  fi
fi

chmod -R a+rX "$APPDIR"
chmod 755 "$APPDIR" "$APPDIR/AppRun"

ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$APPIMAGETOOL" --no-appstream \
  "$APPDIR" "$OUT/f3d-clip-${VERSION}-x86_64.AppImage"
ls -lh "$OUT/f3d-clip-${VERSION}-x86_64.AppImage"
