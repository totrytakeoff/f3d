#!/usr/bin/env bash
set -euo pipefail

pacman -Syu --noconfirm --needed \
  cmake ninja git patchelf vtk opencascade fmt freetype2 \
  hdf5 netcdf onetbb zlib libpng python util-linux noto-fonts-cjk \
  fast_float gl2ps nlohmann-json libxcursor mesa openmpi ospray openimagedenoise

useradd -m builder
cp -a /src /home/builder/f3d
chown -R builder:builder /home/builder/f3d /out

su - builder -c 'bash -euo pipefail << "EOF"
cd /home/builder/f3d
FF_ARG=""
if [ ! -f /usr/share/cmake/FastFloat/FastFloatConfig.cmake ] && [ -f /usr/share/cmake/FastFloat/fast_float-targets.cmake ]; then
  mkdir -p /tmp/ff-cmake
  printf "include(\"/usr/share/cmake/FastFloat/fast_float-targets.cmake\")\nset(FastFloat_FOUND TRUE)\n" > /tmp/ff-cmake/FastFloatConfig.cmake
  printf "set(PACKAGE_VERSION \"9.0.0\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\nset(PACKAGE_VERSION_EXACT FALSE)\n" > /tmp/ff-cmake/FastFloatConfigVersion.cmake
  FF_ARG="-DFastFloat_DIR=/tmp/ff-cmake"
fi
cmake -S . -B build -GNinja \
  -DCMAKE_BUILD_TYPE=Release \
  -DF3D_PLUGIN_BUILD_OCCT=ON \
  -DF3D_MODULE_RAYTRACING=OFF \
  -DF3D_MODULE_EXR=OFF \
  -DF3D_MODULE_FFMPEG=OFF \
  $FF_ARG \
  -DCMAKE_EXE_LINKER_FLAGS="-lgl2ps"
cmake --build build --parallel "$(nproc)"
rm -rf payload/opt
DESTDIR="$PWD/payload" cmake --install build --prefix /opt/f3d-clip
patchelf --set-rpath "\$ORIGIN/../lib" payload/opt/f3d-clip/bin/f3d
PKGDEST=/out makepkg -f --nodeps
cp packaging/aur/PKGBUILD /out/PKGBUILD
(cd packaging/aur && makepkg --printsrcinfo > /out/.SRCINFO)
EOF'
