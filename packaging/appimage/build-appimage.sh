#!/usr/bin/env bash
# Build a portable x86_64 AppImage from the same staged files as the Ubuntu DEB.
set -euo pipefail

STAGE=${1:?Usage: build-appimage.sh <stage> <output> <version> <sdk> <runtime directory>}
OUT=${2:?}
VERSION=${3:?}
SDK=${4:?}
RUNTIME=${5:?}
ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
APPDIR=$(mktemp -d)
trap 'rm -rf "$APPDIR"' EXIT

mkdir -p "$APPDIR/usr" "$OUT"
cp -a "$STAGE/opt/f3d-clip/." "$APPDIR/usr/"
cp -a "$STAGE/usr/." "$APPDIR/usr/"
install -Dm644 /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
  "$APPDIR/usr/share/fonts/NotoSansCJK-Regular.ttc"
install -Dm644 /usr/share/doc/fonts-noto-cjk/copyright \
  "$APPDIR/usr/share/doc/f3d-clip/fonts-noto-cjk"
install -Dm644 "$RUNTIME/LICENSE" "$APPDIR/usr/share/doc/f3d-clip/appimage-runtime"

# The SW and STEP entry points can use the bundled interpreter on a bare system.
install -m755 "$SDK/bin/python3.11" "$APPDIR/usr/bin/python3.11"
ln -s python3.11 "$APPDIR/usr/bin/python3"
mkdir -p "$APPDIR/usr/lib/python3.11"
tar -C "$SDK/lib/python3.11" --exclude=site-packages --exclude=__pycache__ \
  --exclude=ensurepip --exclude=test --exclude=turtledemo --exclude=config-3.11-* -cf - . |
  tar -C "$APPDIR/usr/lib/python3.11" -xf -
bash "$ROOT/deb/bundle-libs.sh" "$SDK" "$APPDIR/usr"
 "$SDK/bin/python3" "$ROOT/deb/copy-licenses.py" "$SDK" "$APPDIR/usr" "$APPDIR/usr/share/doc/f3d-clip"

# Keep fallback copies for minimal environments, while preferring the installed
# desktop libraries so the loader and GPU driver use the same graphics stack.
mkdir -p "$APPDIR/usr/lib/host-fallback"
while read -r soname path; do
  case "$soname" in
    libGL.so.*|libGLX.so.*|libGLdispatch.so.*|libEGL.so.*|libOpenGL.so.*|\
    libX11.so.*|libX11-xcb.so.*|libxcb*.so.*|libXext.so.*|libXrender.so.*|\
    libXfixes.so.*|libXcursor.so.*|libXau.so.*|libXdmcp.so.*|libbsd.so.*|libmd.so.*)
      cp -L "$path" "$APPDIR/usr/lib/host-fallback/$soname"
      owner=$(dpkg-query -S "*/$soname" 2>/dev/null | awk -F: 'NR==1 {print $1}') || owner=
      if [ -f "/usr/share/doc/$owner/copyright" ]; then
        cp -L "/usr/share/doc/$owner/copyright" "$APPDIR/usr/share/doc/f3d-clip/$owner"
      fi
      ;;
  esac
done < <(ldconfig -p | awk '/=>/ {print $1, $NF}')

cat > "$APPDIR/AppRun" <<'APPRUN'
#!/bin/sh
set -e
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export PATH="$here/usr/bin:$PATH"
export F3D_CLIP_APPDIR="$here"

# Ubuntu desktop supplies GLVND/X11. On a bare installation, only expose the
# individual fallback libraries that the system loader cannot find.
if [ -n "${APPDIR:-}" ]; then
  missing=$(ldd "$here/usr/bin/f3d" | awk '/=> not found/ { print $1 }')
  if [ -n "$missing" ]; then
    fallback="$here/usr/lib/host-fallback"
    needed="$here/usr/lib/host-needed"
    mkdir -p "$needed"
    installed=$(/sbin/ldconfig -p | awk '/=>/ {print $1}' | sort -u)
    for library in "$fallback"/*; do
      name=${library##*/}
      if ! printf '%s\n' "$installed" | grep -Fxq "$name"; then
        ln -sf "../host-fallback/$name" "$needed/$name"
      fi
    done
    export LD_LIBRARY_PATH="$needed${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  fi
fi
exec "$here/usr/bin/f3d-clip" "$@"
APPRUN
chmod 755 "$APPDIR/AppRun"

sed -e '/^TryExec=/d' \
  -e '/^DBusActivatable=/d' \
  -e 's/^Exec=.*/Exec=AppRun %f/' \
  -e 's/^Icon=.*/Icon=f3d/' \
  "$APPDIR/usr/share/applications/f3d-clip.desktop" > "$APPDIR/f3d-clip.desktop"
cp -L "$APPDIR/usr/share/icons/hicolor/256x256/apps/f3d.png" "$APPDIR/f3d.png"
ln -s f3d.png "$APPDIR/.DirIcon"
chmod 755 "$APPDIR"
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "${APPIMAGETOOL:-appimagetool}" \
  --runtime-file "$RUNTIME/runtime-x86_64" --no-appstream \
  "$APPDIR" "$OUT/f3d-clip-${VERSION}-x86_64.AppImage"
