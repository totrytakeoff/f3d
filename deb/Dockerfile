# syntax=docker/dockerfile:1
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    binutils bzip2 ca-certificates curl file fonts-noto-cjk git make patchelf \
    libgl1 libegl1 libopengl0 libx11-6 libxcursor1 libxext6 libxrender1 \
 && rm -rf /var/lib/apt/lists/*

ARG CONDA_CHANNEL=https://conda.anaconda.org/conda-forge
COPY deb/conda-linux-64.lock /tmp/sdk.lock
RUN --mount=type=cache,target=/mamba/pkgs \
    curl -fL --retry 5 https://conda.anaconda.org/conda-forge/linux-64/micromamba-2.10.0-0.tar.bz2 -o /tmp/micromamba.tar.bz2 \
 && echo '9a97976244929bbae28fb1fae504e74a3e7e6d1932870e3a03321f01b7fbd07b  /tmp/micromamba.tar.bz2' | sha256sum -c - \
 && tar -xjf /tmp/micromamba.tar.bz2 -C /usr/local bin/micromamba \
 && sed "s|https://conda.anaconda.org/conda-forge|${CONDA_CHANNEL}|" /tmp/sdk.lock > /tmp/channel.lock \
 && MAMBA_ROOT_PREFIX=/mamba micromamba create -y -p /sdk -f /tmp/channel.lock \
 && find /mamba/pkgs -type d -path '*/info/licenses' -exec sh -c 'for dir do mkdir -p "/sdk/licenses/$(basename "$(dirname "$(dirname "$dir")")")"; cp -a "$dir/." "/sdk/licenses/$(basename "$(dirname "$(dirname "$dir")")")/"; done' sh {} +

ARG BUILD_JOBS=4
ARG PKG_VERSION=4.0.1-6
ENV PKG_VERSION=${PKG_VERSION}
WORKDIR /src/f3d
COPY . .
RUN BUILD_JOBS="$BUILD_JOBS" bash deb/build.sh /sdk /stage /src/build \
 && bash deb/pack.sh
