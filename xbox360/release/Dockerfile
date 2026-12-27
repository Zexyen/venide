# The build machine of release.sh. Ubuntu 24.04 and libstdc++ 13, like the packages of the ReXGlue SDK.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        wget gnupg ca-certificates lsb-release software-properties-common git file \
        cmake ninja-build build-essential g++-13 libstdc++-13-dev python3 xz-utils zip unzip \
        libgtk-3-dev libx11-xcb-dev libxss-dev libxtst-dev \
        libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev libdecor-0-dev \
        libasound2-dev libpulse-dev libpipewire-0.3-dev \
    && wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh && bash /tmp/llvm.sh 22 \
    && ln -s /usr/bin/clang-22 /usr/local/bin/clang && ln -s /usr/bin/clang++-22 /usr/local/bin/clang++
