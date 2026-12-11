# Maintainer: totrytakeoff <totrytakeoff@users.noreply.github.com>
pkgname=f3d-clip
pkgver=4.0.1
pkgrel=4
pkgdesc="F3D CAD viewer with native SolidWorks support (no FreeCAD), sectioning, measurement, and Chinese UI"
arch=('x86_64')
url="https://github.com/totrytakeoff/f3d"
license=('BSD-3-Clause' 'AGPL-3.0-only')
depends=('vtk' 'opencascade' 'fmt' 'freetype2' 'hdf5' 'netcdf' 'onetbb' 'zlib' 'libpng' 'gcc-libs' 'glibc' 'python' 'util-linux' 'noto-fonts-cjk')
options=('!strip')

package() {
  cp -a "${startdir}/payload/opt" "${startdir}/payload/usr" "${pkgdir}/"
}
