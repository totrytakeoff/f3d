#!/usr/bin/env bash
set -euo pipefail

SDK=${1:?Usage: build.sh <sdk> <stage> <build>}
STAGE=${2:?}
BUILD=${3:?}
ROOT=$(cd -- "$(dirname -- "$0")/.." && pwd)
export PATH="$SDK/bin:$PATH"
export PKG_CONFIG_PATH="$SDK/lib/pkgconfig"

cmake -S "$ROOT" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_C_COMPILER="$SDK/bin/x86_64-conda-linux-gnu-cc" \
  -DCMAKE_CXX_COMPILER="$SDK/bin/x86_64-conda-linux-gnu-c++" \
  -DCMAKE_PREFIX_PATH="$SDK" \
  -DCMAKE_C_FLAGS="-idirafter $SDK/include" -DCMAKE_CXX_FLAGS="-idirafter $SDK/include" \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$SDK/lib" \
  -DCMAKE_FIND_ROOT_PATH="$SDK" \
  -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
  -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
  -DCMAKE_INSTALL_PREFIX=/opt/f3d-clip \
  -DF3D_PLUGIN_BUILD_OCCT=ON \
  -DF3D_MODULE_RAYTRACING=OFF -DF3D_MODULE_EXR=OFF -DF3D_MODULE_FFMPEG=OFF
cmake --build "$BUILD" --parallel "${BUILD_JOBS:-4}"
DESTDIR="$STAGE" cmake --install "$BUILD"
cp -a "$ROOT/payload/usr" "$STAGE/"
find "$STAGE/usr" -type d -name __pycache__ -prune -exec rm -rf {} +
chmod 755 "$STAGE"/usr/bin/{f3d-clip,stepview,swview}
rm -rf "$STAGE/opt/f3d-clip/include" "$STAGE/opt/f3d-clip/lib"/{cmake,pkgconfig}
bash "$ROOT/deb/bundle-libs.sh" "$SDK" "$STAGE/opt/f3d-clip"
license_dir="$STAGE/usr/share/doc/f3d-clip"
install -Dm644 "$ROOT/LICENSE.md" "$license_dir/copyright"
install -m644 "$ROOT/THIRD_PARTY_LICENSES.md" "$license_dir/"
"$SDK/bin/python3" "$ROOT/deb/copy-licenses.py" "$SDK" "$STAGE/opt/f3d-clip" "$license_dir"
