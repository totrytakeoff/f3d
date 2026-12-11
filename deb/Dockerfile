FROM debian:sid
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build git ca-certificates \
    libvtk9-dev libocct-data-exchange-dev libocct-foundation-dev \
    libocct-modeling-algorithms-dev libocct-modeling-data-dev \
    libocct-ocaf-dev libocct-visualization-dev libocct-draw-dev libocct-ivtk-dev \
    libfmt-dev libhdf5-dev libnetcdf-dev libtbb-dev libgl2ps-dev \
    libfreetype-dev libpng-dev zlib1g-dev libgl-dev libx11-dev libxcursor-dev \
    fakeroot dpkg-dev file \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
RUN apt-get update && apt-get install -y --no-install-recommends fonts-noto-cjk \
 && rm -rf /var/lib/apt/lists/*
COPY . /src/f3d
RUN cmake -S /src/f3d -B /src/build -GNinja -DCMAKE_BUILD_TYPE=Release \
      -DF3D_PLUGIN_BUILD_OCCT=ON \
      -DF3D_MODULE_RAYTRACING=OFF -DF3D_MODULE_EXR=OFF -DF3D_MODULE_FFMPEG=OFF
ARG BUILD_JOBS=4
ARG PKG_VERSION=4.0.1-4
ENV PKG_VERSION=${PKG_VERSION}
RUN cmake --build /src/build --parallel "$BUILD_JOBS"
RUN DESTDIR=/stage cmake --install /src/build --prefix /opt/f3d-clip
COPY payload/usr /stage/usr
RUN bash /src/f3d/deb/pack.sh
