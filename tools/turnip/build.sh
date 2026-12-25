#!/bin/bash
# Turnip for Android (KGSL) from Mesa at a pinned revision -> work-turnip/out/libvulkan_turnip.so. Runs in .github/workflows/driver.yml.
set -euo pipefail
REV=80b500ce96678ba025c26a8e80e5eef0956897f2      # 25 December 2026, with the Adreno 725 / 730 fixes of October to December
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=$ROOT/work-turnip; mkdir -p "$W/out"; cd "$W"
NDK=${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-$(ls -d /usr/local/lib/android/sdk/ndk/* | sort -V | tail -1)}}
BIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
if [ ! -d mesa/.git ]; then
  git init -q mesa
  git -C mesa fetch -q --depth 1 https://github.com/chaotic-cx/mesa-mirror.git "$REV"
  git -C mesa checkout -q FETCH_HEAD
fi
for p in "$ROOT"/tools/turnip/*.patch; do [ -f "$p" ] && git -C mesa apply "$p"; done
cat > cross.txt <<X
[binaries]
ar = '$BIN/llvm-ar'
c = ['$BIN/aarch64-linux-android30-clang']
cpp = ['$BIN/aarch64-linux-android30-clang++']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$BIN/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=$W/pkgconfig', '/usr/bin/pkg-config']
[built-in options]
cpp_args = ['-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables']
cpp_link_args = ['-static-libstdc++']
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
X
mkdir -p pkgconfig
rm -rf b
meson setup b mesa --cross-file cross.txt -Dbuildtype=release -Dplatforms=android -Dplatform-sdk-version=34 -Dandroid-stub=true \
  -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl -Dvulkan-beta=true -Degl=disabled -Dgbm=disabled -Dglx=disabled \
  -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled -Dexpat=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dstrip=true \
  -Dandroid-libbacktrace=disabled -Dwerror=false
ninja -C b
SO=$(find b -name 'libvulkan_freedreno.so' | head -1)
cp "$SO" out/libvulkan_turnip.so
"$BIN/llvm-strip" --strip-unneeded out/libvulkan_turnip.so
patchelf --set-soname vulkan.adreno.so out/libvulkan_turnip.so
"$BIN/llvm-readelf" -d out/libvulkan_turnip.so | grep -E 'NEEDED|SONAME'
"$BIN/llvm-nm" -D --defined-only out/libvulkan_turnip.so | head
(cd out && sha256sum libvulkan_turnip.so | cut -d' ' -f1 > SHA256.txt && echo "$REV" > REVISION && ls -l)
