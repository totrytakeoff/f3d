#!/usr/bin/env bash
set -euo pipefail
target=${1:?Usage: get-appimagetool.sh <path>}
curl -fL --retry 5 \
  https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
  -o "$target"
echo "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  $target" | sha256sum -c -
chmod 755 "$target"
