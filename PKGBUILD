# Maintainer: totrytakeoff <totrytakeoff@users.noreply.github.com>
pkgname=f3d-clip
pkgver=4.0.1
pkgrel=6
pkgdesc="F3D CAD viewer with native SolidWorks support (no FreeCAD), sectioning, measurement, and Chinese UI"
arch=('x86_64')
url="https://github.com/totrytakeoff/f3d"
license=('BSD-3-Clause' 'AGPL-3.0-only')
depends=('vtk' 'opencascade' 'fmt' 'freetype2' 'hdf5' 'netcdf' 'onetbb' 'zlib' 'libpng' 'gcc-libs' 'glibc' 'python' 'util-linux' 'noto-fonts-cjk' 'openmpi' 'ospray' 'openimagedenoise' 'gl2ps')
options=('!strip')

package() {
  cp -a "${startdir}/payload/opt" "${startdir}/payload/usr" "${pkgdir}/"
  install -Dm644 "${pkgdir}/opt/f3d-clip/share/icons/hicolor/256x256/apps/f3d.png" \
    "${pkgdir}/usr/share/icons/hicolor/256x256/apps/f3d-clip.png"
}
