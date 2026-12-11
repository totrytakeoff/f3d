#!/usr/bin/env bash
# Copy only the shared libraries used by ELF files in the staged installation.
set -euo pipefail
export LC_ALL=C

SDK=${1:?Usage: bundle-libs.sh <sdk> <prefix>}
PREFIX=${2:?}
LIB="$PREFIX/lib"

# Keep the system's GL dispatch stack and X11 client libraries with its GPU drivers.
use_system_library() {
  case "$1" in
    ld-linux*.so*|libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|librt.so.*|\
    libresolv.so.*|libutil.so.*|libGL.so.*|libGLX.so.*|libGLdispatch.so.*|\
    libEGL.so.*|libOpenGL.so.*|libX11.so.*|libX11-xcb.so.*|libxcb*.so.*|\
    libXext.so.*|libXrender.so.*|libXfixes.so.*|libXcursor.so.*|libXau.so.*|libXdmcp.so.*) return 0 ;;
    *) return 1 ;;
  esac
}

is_dynamic_elf() {
  [[ $(head -c4 "$1" | od -An -tx1) == ' 7f 45 4c 46' ]] &&
    readelf --dynamic "$1" 2>/dev/null |
      awk '/^Dynamic section at offset/ {dynamic=1} END {exit !dynamic}'
}

dependencies() {
  local target
  while IFS= read -r -d '' target; do
    is_dynamic_elf "$target" || continue
    LD_LIBRARY_PATH="$LIB:$SDK/lib" ldd "$target" |
      awk '/=> \/[^ ]+/ {print $1, $3} /=> not found/ {print > "/dev/stderr"; missing=1} END {exit missing}' || return 1
  done < <(find "$PREFIX" -type f -print0)
}

DEPS=$(dependencies | sort -u)
while read -r soname source; do
  [[ -n $soname && $source == "$SDK/lib/"* ]] || continue
  use_system_library "$soname" && continue
  [[ ! -e "$LIB/$soname" ]] || continue
  cp -L "$source" "$LIB/$soname"
done <<< "$DEPS"

# Each ELF has its own RUNPATH, including transitive libraries and dynamically loaded plugins.
while IFS= read -r -d '' target; do
  is_dynamic_elf "$target" || continue
  relative=$(realpath --relative-to="$(dirname -- "$target")" "$LIB")
  patchelf --set-rpath "\$ORIGIN/$relative" "$target"
done < <(find "$PREFIX" -type f -print0)

# The standalone package must stay compatible with the Jammy loader.
while IFS= read -r -d '' target; do
  is_dynamic_elf "$target" || continue
  newest=$(readelf --version-info "$target" | awk '/Name: GLIBC_[0-9]/ {for (i=1;i<NF;i++) if ($i=="Name:") print $(i+1)}' | sort -Vu | tail -1)
  if [[ -n "$newest" && $(printf '%s\n' GLIBC_2.35 "$newest" | sort -V | tail -1) != GLIBC_2.35 ]]; then
    echo "$target requires $newest, newer than Ubuntu 22.04" >&2
    exit 1
  fi
done < <(find "$PREFIX" -type f -print0)
