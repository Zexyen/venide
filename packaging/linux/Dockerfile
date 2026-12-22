# The Linux release build machine (scripts/release.py). Ubuntu 22.04 for the C
# library: a program built here runs on glibc 2.35 and later (Debian 12,
# SteamOS, Fedora 36). clang 23 as in development; SDL2 and glslang are built
# static so the game needs neither installed. SDL loads X11, Wayland,
# PulseAudio, PipeWire and ALSA at run time.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        wget gnupg ca-certificates lsb-release software-properties-common \
    && wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh && bash /tmp/llvm.sh 23 \
    && apt-get install -y --no-install-recommends \
        g++-12 libstdc++-12-dev cmake ninja-build ccache python3 python3-pip pkg-config binutils file desktop-file-utils \
        libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev \
        libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev \
        libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libvulkan-dev \
    && pip3 install --no-cache-dir pyinstaller==6.16.0 \
    && rm -rf /var/lib/apt/lists/* /tmp/llvm.sh
RUN set -e; cd /tmp; \
    wget -qO sdl2.tgz https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz; \
    wget -qO glslang.tgz https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz; \
    wget -qO /usr/local/bin/appimagetool https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage; \
    echo "5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165  sdl2.tgz" | sha256sum -c -; \
    echo "68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e  glslang.tgz" | sha256sum -c -; \
    echo "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  /usr/local/bin/appimagetool" | sha256sum -c -; \
    chmod +x /usr/local/bin/appimagetool; \
    tar xzf sdl2.tgz; tar xzf glslang.tgz; \
    export CC=clang-23 CXX=clang++-23 CFLAGS=-ffile-prefix-map=/tmp/= CXXFLAGS=-ffile-prefix-map=/tmp/=; \
    cmake -S SDL2-2.32.10 -B b1 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/deps \
        -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF; \
    cmake --build b1; cmake --install b1; \
    cmake -S glslang-16.7.0 -B b2 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/deps \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF; \
    cmake --build b2; cmake --install b2; \
    mkdir -p /opt/licences; \
    cp SDL2-2.32.10/LICENSE.txt "/opt/licences/SDL 2.txt"; \
    cp glslang-16.7.0/LICENSE.txt /opt/licences/glslang.txt; \
    cp /usr/share/doc/python3.10/copyright "/opt/licences/Python 3.10 (Affogato Launcher).txt"; \
    cp /usr/local/lib/python3.10/dist-packages/pyinstaller-*.dist-info/licenses/COPYING.txt \
        "/opt/licences/PyInstaller bootloader (Affogato Launcher).txt"; \
    rm -rf /tmp/*
# The libraries PyInstaller puts beside Python.
RUN for p in libexpat1 libffi8 libmpdec3 zlib1g; do cp /usr/share/doc/$p/copyright "/opt/licences/$p (Affogato Launcher).txt"; done
