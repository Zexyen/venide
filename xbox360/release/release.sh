#!/bin/bash
# Builds the downloads of a release into xbox360/release/dist/. Publishing is done by hand.
#
#   xbox360/release/release.sh <version> <xwin folder>
#
# Needs Docker, a normal clone (not a git worktree) with the SDK submodule, the extracted game and
# update in xbox360/acv as in the README, and the Microsoft headers and libraries from
# `xwin splat --use-winsysroot-style --output <xwin folder>`.
# Linux is built with the SDK from source. Windows uses the SDK's own package, as its Direct3D
# shaders only build on Windows, so the commits of our fork are not in it.
set -euo pipefail
version=$1
xwin=$(realpath "$2")
here=$(dirname "$(realpath "$0")")
dist=$here/dist
sdk=rexglue-sdk-0.16.0-win-amd64.zip
sdk_sha256=1156440a4f7b765b6b2542b4fccdf530103eca9ffc0c89e8ce92d188cf0e5577

rm -rf "$dist" && mkdir -p "$dist/sdk"
curl -fLsS -o "$dist/$sdk" "https://github.com/rexglue/rexglue-sdk/releases/download/v0.16.0/$sdk"
echo "$sdk_sha256  $dist/$sdk" | sha256sum -c -
unzip -q "$dist/$sdk" -d "$dist/sdk"

docker build -q -t venide-release - < "$here/Dockerfile"
docker run --rm -i -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$here/../..:/src" -v "$xwin:/xwin:ro" \
    venide-release bash -s <<'BUILD'
set -e
cd /src/xbox360/acv
flags=-ffile-prefix-map=/src/=
cmake --preset linux-amd64 -B out/release-linux -DCMAKE_C_FLAGS=$flags -DCMAKE_CXX_FLAGS=$flags \
    -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON -DREXGLUE_GCC_INSTALL_DIR=/usr/lib/gcc/x86_64-linux-gnu/13
cmake --build out/release-linux --config Release --target rexglue acv
cmake -G "Ninja Multi-Config" -B out/release-windows -DCMAKE_TOOLCHAIN_FILE=/src/xbox360/release/windows.cmake \
    -DREXSDK_DIR=/src/xbox360/release/dist/sdk/win-amd64 \
    -DREXGLUE_TOOL=/src/xbox360/rexglue-sdk/out/linux-amd64/Release/rexglue
cmake --build out/release-windows --config Release --target acv
BUILD

acv=$here/../acv
package=$dist/sdk/win-amd64
appdir=$dist/AppDir
linux=$appdir/usr/bin
doc=$appdir/usr/share/doc/venide
windows=$dist/Venide-PC-$version-windows-x64
mkdir -p "$linux" "$appdir/usr/lib/fallback" "$doc" "$windows"
cp "$acv"/out/release-linux/Release/{acv,lib*.so*} "$here/../rexglue-sdk/out/linux-amd64/Release/rexglue" "$linux"
cp "$acv"/out/release-windows/Release/{acv.exe,*.dll} "$package/bin/rexglue.exe" "$windows"
for folder in "$doc" "$windows"; do
    sed "s/{version}/$version/" "$here/README.txt" > "$folder/README.txt"
    cp "$here/../../LICENSE" "$folder/LICENSE.txt"
    cp "$package"/bin/rexglue-{COPYING,NOTICE}.txt "$folder"
    cp -r "$package/licenses" "$folder"
    cp "$acv/fonts/OFL-Rajdhani.txt" "$folder/licenses"
done
cp "$here/AppRun" "$here/venide.desktop" "$appdir"
cp "$here/../../docs/brand/icon/venide-icon-256.png" "$appdir/venide.png"
ln -s venide.png "$appdir/.DirIcon"
if grep -rlaF "$HOME" "$appdir" "$windows"; then
    echo "release: the files above name your home folder" >&2
    exit 1
fi
cd "$dist"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e ARCH=x86_64 -e APPIMAGE_EXTRACT_AND_RUN=1 -v "$dist:/dist" \
    venide-release bash -ec "
        cp -L /usr/lib/x86_64-linux-gnu/{libstdc++.so.6,libgcc_s.so.1} /dist/AppDir/usr/lib/fallback
        cp /usr/share/doc/libstdc++6/copyright '/dist/AppDir/usr/share/doc/venide/licenses/libstdc++.txt'
        appimagetool --no-appstream /dist/AppDir /dist/Venide-PC-$version-linux-x64.AppImage"
zip -qr "$(basename "$windows").zip" "$(basename "$windows")"
sha256sum Venide-PC-*.AppImage Venide-PC-*.zip | tee SHA256SUMS.txt
