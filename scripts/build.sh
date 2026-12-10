#!/usr/bin/env bash
# Build the checked-out project and publish its runtime for bin/f3d-clip.
set -euo pipefail

ROOT=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
BUILD=${1:-"$ROOT/build"}
JOBS=${BUILD_JOBS:-4}
FF="$ROOT/.deps/fast_float"
GL="$ROOT/.deps/gl2ps"

[[ -f "$ROOT/CMakeLists.txt" ]] || { echo 'Project sources were not found.' >&2; exit 1; }
mkdir -p -- "$BUILD" "$FF" "$GL"
BUILD=$(cd -- "$BUILD" && pwd -P)

if [[ ! -f "$FF/usr/share/cmake/FastFloat/fast_float-targets.cmake" ]]; then
    url=$(pacman -Sp --print-format '%l' fast_float)
    curl --fail --location --output "$FF/package.tar.zst" "$url"
    bsdtar -xf "$FF/package.tar.zst" -C "$FF"
fi
mkdir -p "$FF/cmake"
cat > "$FF/cmake/FastFloatConfig.cmake" <<CMAKE
include("$FF/usr/share/cmake/FastFloat/fast_float-targets.cmake")
set(FastFloat_FOUND TRUE)
CMAKE
cat > "$FF/cmake/FastFloatConfigVersion.cmake" <<'CMAKE'
set(PACKAGE_VERSION "9.0.0")
set(PACKAGE_VERSION_COMPATIBLE TRUE)
set(PACKAGE_VERSION_EXACT FALSE)
CMAKE

if [[ ! -f "$GL/usr/lib/libgl2ps.so" ]]; then
    url=$(pacman -Sp --print-format '%l' gl2ps)
    curl --fail --location --output "$GL/package.tar.zst" "$url"
    bsdtar -xf "$GL/package.tar.zst" -C "$GL"
fi

cmake -S "$ROOT" -B "$BUILD" -GNinja \
    -DCMAKE_BUILD_TYPE=Release \
    -DF3D_PLUGIN_BUILD_OCCT=ON \
    -DF3D_MODULE_RAYTRACING=OFF \
    -DF3D_MODULE_EXR=OFF \
    -DF3D_MODULE_FFMPEG=OFF \
    -DFastFloat_DIR="$FF/cmake" \
    -DCMAKE_EXE_LINKER_FLAGS="-L$GL/usr/lib -lgl2ps -Wl,-rpath,$GL/usr/lib"
cmake --build "$BUILD" --parallel "$JOBS"

STAGE=$(mktemp -d "$BUILD/stage.XXXXXXXX")
DESTDIR="$STAGE" cmake --install "$BUILD" --prefix /opt/f3d-clip
patchelf --set-rpath '$ORIGIN/../lib' "$STAGE/opt/f3d-clip/bin/f3d"
cp -a "$GL/usr/lib/"libgl2ps.so* "$STAGE/opt/f3d-clip/lib/"
python3 - "$ROOT/payload" "$STAGE/opt" "$BUILD/previous-opt" <<'PY'
from pathlib import Path
import shutil
import sys

payload, staged, previous = map(Path, sys.argv[1:])
payload.mkdir(exist_ok=True)
if previous.exists():
    shutil.rmtree(previous)
current = payload / "opt"
if current.exists():
    current.rename(previous)
try:
    shutil.copytree(staged, current, symlinks=True)
except Exception:
    if current.exists():
        shutil.rmtree(current)
    if previous.exists():
        previous.rename(current)
    raise
PY
printf 'Runtime ready at %s\n' "$ROOT/bin/f3d-clip"
