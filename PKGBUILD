# Maintainer: local build (f3d 4.0.1 + custom patches)
pkgname=f3d-clip
pkgver=4.0.1
pkgrel=2
pkgdesc="F3D viewer with draggable clipping plane, selection, hierarchy search and distance measurement"
arch=('x86_64')
url="https://github.com/f3d-app/f3d"
license=('BSD-3-Clause')
depends=('vtk' 'opencascade' 'fmt' 'freetype2' 'hdf5' 'netcdf' 'onetbb' 'zlib' 'libpng' 'gcc-libs' 'glibc' 'python' 'util-linux')
optdepends=('noto-fonts-cjk: display Chinese part names in STEP files'
            'freecad: convert SolidWorks files for swview (plus the FreeCADOpenSW add-on)')
options=('!strip')

package() {
  cp -a "${startdir}/payload/opt" "${startdir}/payload/usr" "${pkgdir}/"
}
