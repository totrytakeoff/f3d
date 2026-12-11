FROM alpine:3.21 AS build
RUN apk add --no-cache bash alpine-sdk util-linux file autoconf automake libtool \
    xz eudev-dev gettext-dev linux-headers meson zstd-dev zstd-static zlib-dev \
    zlib-static clang musl-dev mimalloc-dev curl
WORKDIR /runtime
ARG RUNTIME_REV=fedfad51acc2860b2916a1eef32ba4a500ff31ef
RUN curl -fL --retry 5 "https://codeload.github.com/AppImage/type2-runtime/tar.gz/${RUNTIME_REV}" -o source.tar.gz \
 && echo 'e27ea3c837e9c660e1a9a2993b673ae93bbb53077330efba8654031e302d4e8e  source.tar.gz' | sha256sum -c - \
 && tar xf source.tar.gz --strip-components=1 \
 && sed -i "s/^wget /curl -fLO --retry 5 --retry-all-errors /" scripts/common/install-dependencies.sh \
 && bash scripts/common/install-dependencies.sh
COPY packaging/appimage/extract-by-default.patch /tmp/runtime.patch
RUN patch -p1 < /tmp/runtime.patch \
 && printf '%s\n' "${RUNTIME_REV}-f3d-clip" > src/runtime/version \
 && bash scripts/build-runtime.sh
FROM scratch
COPY --from=build /runtime/out/runtime-x86_64 /runtime-x86_64
COPY --from=build /runtime/LICENSE /LICENSE
