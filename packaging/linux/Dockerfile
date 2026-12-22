# The Linux release build machine (scripts/release.py). Ubuntu 22.04 for the C
# library: a program built here runs on glibc 2.35 and later (Debian 12,
# SteamOS, Fedora 36). clang 23 as in development; glslang is static and SDL is
# packed too, so the game needs neither installed. SDL is SDL 3 behind
# sdl2-compat, as distributions ship it: SDL 2 itself has no driver for newer
# controllers (the 2026 Steam Controller). sdl2-compat is static and loads the
# libSDL3.so.0 beside the game. SDL loads X11, Wayland, PulseAudio, PipeWire and
# ALSA at run time.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        wget gnupg ca-certificates lsb-release software-properties-common \
    && wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh && bash /tmp/llvm.sh 23 \
    && apt-get install -y --no-install-recommends \
        g++-12 libstdc++-12-dev cmake ninja-build ccache python3 python3-pip pkg-config binutils file desktop-file-utils \
        libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev libxtst-dev \
        libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev \
        libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libvulkan-dev \
    && pip3 install --no-cache-dir pyinstaller==6.16.0 \
    && rm -rf /var/lib/apt/lists/* /tmp/llvm.sh
RUN set -e; cd /tmp; \
    wget -qO sdl3.tgz https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz; \
    wget -qO sdl2.tgz https://github.com/libsdl-org/sdl2-compat/releases/download/release-2.32.76/sdl2-compat-2.32.76.tar.gz; \
    wget -qO glslang.tgz https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz; \
    wget -qO /usr/local/bin/appimagetool https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage; \
    echo "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427  sdl3.tgz" | sha256sum -c -; \
    echo "36494b2094f0db24abdc8881c00ac584dc2e2b610d32cb2ffcd6aeac61eea936  sdl2.tgz" | sha256sum -c -; \
    echo "68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e  glslang.tgz" | sha256sum -c -; \
    echo "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  /usr/local/bin/appimagetool" | sha256sum -c -; \
    chmod +x /usr/local/bin/appimagetool; \
    tar xzf sdl3.tgz; tar xzf sdl2.tgz; tar xzf glslang.tgz; \
    export CC=clang-23 CXX=clang++-23 CFLAGS=-ffile-prefix-map=/tmp/= CXXFLAGS=-ffile-prefix-map=/tmp/=; \
    cmake -S SDL3-3.4.22 -B b3 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/deps \
        -DCMAKE_INSTALL_LIBDIR=lib -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF; \
    cmake --build b3; cmake --install b3 --strip; \
    cmake -S sdl2-compat-2.32.76 -B b1 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/deps \
        -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_PREFIX_PATH=/opt/deps -DSDL2COMPAT_STATIC=ON -DSDL2COMPAT_TESTS=OFF; \
    cmake --build b1; cmake --install b1; \
    rm /opt/deps/lib/cmake/SDL2/SDL2Targets*.cmake /opt/deps/lib/libSDL2*.so*; \
    cmake -S glslang-16.7.0 -B b2 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/opt/deps \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF; \
    cmake --build b2; cmake --install b2; \
    mkdir -p /opt/licences; \
    cp SDL3-3.4.22/LICENSE.txt "/opt/licences/SDL 3.txt"; \
    cp sdl2-compat-2.32.76/LICENSE.txt /opt/licences/sdl2-compat.txt; \
    cp glslang-16.7.0/LICENSE.txt /opt/licences/glslang.txt; \
    cp /usr/share/doc/python3.10/copyright "/opt/licences/Python 3.10 (Affogato Launcher).txt"; \
    cp /usr/local/lib/python3.10/dist-packages/pyinstaller-*.dist-info/licenses/COPYING.txt \
        "/opt/licences/PyInstaller bootloader (Affogato Launcher).txt"; \
    rm -rf /tmp/*
# The libraries PyInstaller puts beside Python.
RUN for p in libexpat1 libffi8 libmpdec3 zlib1g; do cp /usr/share/doc/$p/copyright "/opt/licences/$p (Affogato Launcher).txt"; done
