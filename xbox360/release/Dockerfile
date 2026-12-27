# The build machine of release.sh. Ubuntu 22.04 for its C library, so that the AppImage runs on glibc 2.35
# and later. libstdc++ 13, like the packages of the ReXGlue SDK.
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        wget gnupg ca-certificates lsb-release software-properties-common git file \
        ninja-build build-essential python3 python3-pip desktop-file-utils xz-utils zip unzip \
        libgtk-3-dev libx11-xcb-dev libxss-dev libxtst-dev \
        libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev libdecor-0-dev \
        libasound2-dev libpulse-dev libpipewire-0.3-dev \
    && add-apt-repository -y ppa:ubuntu-toolchain-r/test && apt-get install -y g++-13 libstdc++-13-dev \
    && pip3 install --no-cache-dir cmake==3.31.6 \
    && wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh && bash /tmp/llvm.sh 22 \
    && ln -s /usr/bin/clang-22 /usr/local/bin/clang && ln -s /usr/bin/clang++-22 /usr/local/bin/clang++ \
    && wget -qO /usr/local/bin/appimagetool \
        https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage \
    && echo "ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0  /usr/local/bin/appimagetool" | sha256sum -c - \
    && chmod +x /usr/local/bin/appimagetool
