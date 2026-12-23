# The release build machine (scripts/release.py), for Linux and, at the end, for Windows. Ubuntu 22.04 for the C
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
        g++-12 libstdc++-12-dev cmake make ninja-build ccache python3 python3-pip pkg-config binutils file desktop-file-utils xz-utils unzip \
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
# The Windows release: llvm-mingw is the same clang 23 for Windows, with the C runtime
# Windows 10 has (UCRT); its C++ library goes into the programs. The launcher is not
# frozen (PyInstaller builds only for the system it runs on): it runs on python.org's
# own embeddable Python, less the modules it does not use (OpenSSL, SQLite).
# /opt/windows/deps: glslang again, and the Vulkan headers without the Linux ones beside them.
RUN set -e; cd /tmp; \
    wget -qO mingw.txz https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz; \
    wget -qO glslang.tgz https://github.com/KhronosGroup/glslang/archive/refs/tags/16.7.0.tar.gz; \
    wget -qO python.zip https://www.python.org/ftp/python/3.15.3/python-3.15.3-embed-amd64.zip; \
    echo "7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be  mingw.txz" | sha256sum -c -; \
    echo "68b6beb0d4575fdac61b0530a46a427993543124f751fd08954048b4bf6ec04e  glslang.tgz" | sha256sum -c -; \
    echo "7a81e95e5d28752c0a22b3eb6511738ce22749c78d58785bcd41678477b1be50  python.zip" | sha256sum -c -; \
    mkdir -p /opt/llvm-mingw /opt/windows/licences; tar xJf mingw.txz -C /opt/llvm-mingw --strip-components=1; \
    tar xzf glslang.tgz; W=/opt/llvm-mingw/bin/x86_64-w64-mingw32; \
    export CFLAGS=-ffile-prefix-map=/tmp/= CXXFLAGS=-ffile-prefix-map=/tmp/=; \
    cmake -S glslang-16.7.0 -B b -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
        -DCMAKE_C_COMPILER=$W-clang -DCMAKE_CXX_COMPILER=$W-clang++ -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/opt/windows/deps -DCMAKE_INSTALL_LIBDIR=lib \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF; \
    cmake --build b; cmake --install b; \
    cp -r /usr/include/vulkan /usr/include/vk_video /opt/windows/deps/include/; \
    cp glslang-16.7.0/LICENSE.txt /opt/windows/licences/glslang.txt; \
    unzip -q python.zip -d /opt/windows/python; cd /opt/windows/python; \
    rm libcrypto-3.dll libssl-3.dll _ssl.pyd _hashlib.pyd sqlite3.dll _sqlite3.pyd; \
    cp LICENSE.txt "/opt/windows/licences/Python 3.15 (Affogato Launcher).txt"; \
    cp /opt/llvm-mingw/LICENSE.TXT "/opt/windows/licences/LLVM runtime libraries.txt"; \
    cp /opt/llvm-mingw/x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt "/opt/windows/licences/MinGW-w64 runtime.txt"; \
    cp /opt/llvm-mingw/x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt /opt/windows/licences/winpthreads.txt; \
    rm -rf /tmp/*
ENV PATH=$PATH:/opt/llvm-mingw/bin
# The games' movies are MPEG-2. FFmpeg's decoder for it alone, unmodified and as the two
# separate libraries the LGPL asks for: a player can put their own beside the game.
# No nasm: the C code decodes 720p many times faster than it is shown.
RUN set -e; cd /tmp; \
    wget -qO ffmpeg.txz https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz; \
    echo "1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433  ffmpeg.txz" | sha256sum -c -; \
    tar xJf ffmpeg.txz; \
    OPTIONS="--disable-everything --enable-decoder=mpeg2video --enable-shared --disable-static \
        --disable-autodetect --disable-programs --disable-doc --disable-network --disable-debug --disable-x86asm \
        --disable-avdevice --disable-avfilter --disable-avformat --disable-swscale --disable-swresample"; \
    mkdir linux windows; \
    (cd linux; ../ffmpeg-9.1/configure --prefix=/opt/deps --cc=clang-23 \
        --extra-cflags=-ffile-prefix-map=/tmp/= $OPTIONS; make -j$(nproc); make install); \
    (cd windows; ../ffmpeg-9.1/configure --prefix=/opt/windows/deps --enable-cross-compile \
        --target-os=mingw32 --arch=x86_64 --cross-prefix=x86_64-w64-mingw32- --cc=x86_64-w64-mingw32-clang --host-cc=clang-23 \
        --extra-cflags=-ffile-prefix-map=/tmp/= --extra-ldflags=-static $OPTIONS; make -j$(nproc); make install); \
    for to in /opt/licences /opt/windows/licences; do \
        { printf 'libavcodec and libavutil, unmodified, from https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz\nconfigure %s\n\n' "$OPTIONS"; \
          cat ffmpeg-9.1/COPYING.LGPLv2.1; } > $to/FFmpeg.txt; \
    done; \
    rm -rf /tmp/*
