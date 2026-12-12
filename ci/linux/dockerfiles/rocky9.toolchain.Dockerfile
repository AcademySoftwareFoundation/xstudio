# syntax=docker/dockerfile:1.7
#
# xSTUDIO Linux toolchain image — Rocky Linux 9
# Output: xstudio-toolchain:rocky9-<contenthash>
#
# Contains: compiler, build tools, system headers, Qt via aqt.
# Third-party libs come from vcpkg + NuGet at build time inside this image.

ARG ROCKY_IMAGE=docker.io/rockylinux/rockylinux:9

FROM ${ROCKY_IMAGE} AS toolchain

ENV DISTRO=rocky9 \
    QT_ROOT=/opt/qt

ARG JOBS=
ENV JOBS=${JOBS}

RUN dnf -y install dnf-plugins-core \
    && dnf config-manager --set-enabled crb \
    && dnf -y install epel-release \
    && dnf -y groupinstall "Development Tools" \
    && dnf -y install \
        git wget ca-certificates pkgconf-pkg-config \
        zip unzip tar xz bzip2 which file \
        autoconf automake autoconf-archive libtool nasm bison flex \
        perl perl-IPC-Cmd kernel-headers \
        python3 python3-devel python3-pip \
        python3.12 python3.12-pip \
        mono-complete \
        alsa-lib-devel pulseaudio-libs-devel \
        freeglut-devel mesa-libGL-devel mesa-libGLU-devel mesa-libEGL-devel libglvnd-devel \
        libuuid-devel freetype-devel \
        libxkbcommon-devel fontconfig-devel \
        zlib-devel openssl-devel expat-devel \
        libtiff-devel libpng-devel giflib-devel \
    && dnf clean all

COPY scripts/build-common.sh /build/scripts/build-common.sh

ARG CMAKE_VERSION
ARG NINJA_VERSION
ARG AQTINSTALL_VERSION
ARG QT_VERSION
ENV CMAKE_VERSION=${CMAKE_VERSION} \
    NINJA_VERSION=${NINJA_VERSION} \
    AQTINSTALL_VERSION=${AQTINSTALL_VERSION} \
    QT_VERSION=${QT_VERSION}
COPY scripts/build-tools.sh /build/scripts/build-tools.sh
RUN bash /build/scripts/build-tools.sh

# vcpkg's tool ports (meson >= 1.12) need Python >= 3.10 and take the first python3 on PATH.
# /usr/bin/python3 stays 3.9 for dnf; build-tools.sh above ran on it.
RUN mkdir -p /opt/vcpkg-python/bin \
    && ln -s /usr/bin/python3.12 /opt/vcpkg-python/bin/python3
ENV PATH=/opt/vcpkg-python/bin:${PATH}

# vcpkg's python3 port runs autoreconf, and CPython >= 3.12 needs autoconf >= 2.71
# (AC_PREREQ). Rocky 9 ships 2.69, so build 2.72 into /usr/local, ahead of /usr/bin.
ARG AUTOCONF_VERSION=2.72
ARG AUTOCONF_SHA256=afb181a76e1ee72832f6581c0eddf8df032b83e2e0239ef79ebedc4467d92d6e
RUN wget -q --tries=3 -O /tmp/autoconf.tar.gz \
        "https://ftpmirror.gnu.org/gnu/autoconf/autoconf-${AUTOCONF_VERSION}.tar.gz" \
    && echo "${AUTOCONF_SHA256}  /tmp/autoconf.tar.gz" | sha256sum -c - \
    && tar -xzf /tmp/autoconf.tar.gz -C /tmp \
    && cd "/tmp/autoconf-${AUTOCONF_VERSION}" \
    && ./configure --prefix=/usr/local \
    && make -j"$(nproc)" install \
    && cd / && rm -rf /tmp/autoconf.tar.gz "/tmp/autoconf-${AUTOCONF_VERSION}" \
    && /usr/local/bin/autoconf --version | head -1

WORKDIR /src/xstudio
