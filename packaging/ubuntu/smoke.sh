#!/usr/bin/env bash
set -euo pipefail
format=${1:?Usage: smoke.sh <deb|appimage> <version>}
version=${2:?}
export DEBIAN_FRONTEND=noninteractive
export LIBGL_ALWAYS_SOFTWARE=1
. /etc/os-release
echo "Testing $format on $PRETTY_NAME"

case "$format" in
  deb)
    apt-get update -qq
    apt-get install -y --no-install-recommends "/packages/f3d-clip_${version}_amd64.deb"
    viewer=f3d-clip
    ;;
  appimage)
    viewer=/work/f3d-clip.AppImage
    mkdir -p /work
    install -m755 "/packages/f3d-clip-${version}-x86_64.AppImage" "$viewer"
    unset APPIMAGE_EXTRACT_AND_RUN
    test ! -e /dev/fuse
    if command -v python3 >/dev/null; then
      echo "The AppImage smoke test requires a system without Python." >&2
      exit 1
    fi
    ;;
  *) exit 2 ;;
esac

# Smoke-test the installed package or the raw AppImage against a minimal rootfs.
cache=$(mktemp -d)
chmod 777 "$cache"
export XDG_CACHE_HOME="$cache"
runuser -u nobody -- "$viewer" --version

# Only the display server and software OpenGL driver are provided by the test.
if [ "$format" = appimage ]; then
  apt-get update -qq
fi
apt-get install -y --no-install-recommends xvfb xauth libgl1-mesa-dri libglx-mesa0 libegl-mesa0
runuser -u nobody -- xvfb-run -a "$viewer" /fixture.stp --resolution=320,240 \
  --output="$cache/step.png" > "$cache/step.log" 2>&1 || { cat "$cache/step.log"; exit 1; }
cat "$cache/step.log"
test -s "$cache/step.png"
test -s /fixture.SLDPRT
runuser -u nobody -- xvfb-run -a "$viewer" /fixture.SLDPRT --resolution=320,240 \
  --output="$cache/sw.png" > "$cache/sw.log" 2>&1 || { cat "$cache/sw.log"; exit 1; }
cat "$cache/sw.log"
test -s "$cache/sw.png"
test -n "$(find "$cache/swview-native" -name sw.bin -size +0c -print -quit)"
# Request the dialog command in a running viewer without a desktop file chooser.
echo open_file_dialog > "$cache/open.txt"
runuser -u nobody -- env CTEST_OPEN_DIALOG_FILE=/fixture.SLDPRT xvfb-run -a "$viewer" \
  --command-script="$cache/open.txt" --resolution=320,240 --output="$cache/inapp.png" \
  > "$cache/inapp.log" 2>&1 || { cat "$cache/inapp.log"; exit 1; }
test -s "$cache/inapp.png"
echo "$PRETTY_NAME $format rendered STEP and SLDPRT models including in-app import"
