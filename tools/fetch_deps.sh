#!/bin/sh
# Fetch the pinned third-party sources used by the build into third_party/ (never committed):
#   - dxvk-native (zlib, Direct3D 11 -> Vulkan) at tag native-1.9.2b
#   - SDL 3.2.12 (zlib, Android window/input/gamepad/audio)
#   - libadrenotools (BSD-2-Clause, custom Vulkan driver loader)
#   - Mesa Turnip, our own build of a pinned revision (MIT, Adreno 6xx/7xx/8xx Vulkan driver)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TP=$ROOT/third_party

DXVK_REPO=https://github.com/Joshua-Ashton/dxvk-native.git
DXVK_TAG=native-1.9.2b

mkdir -p "$TP/dl"
cd "$TP"
get() { [ -s "$2" ] || curl -fsSL -o "$2" "$1"; }

if [ ! -d dxvk-native/.git ]; then
  git clone -q --depth 1 --branch "$DXVK_TAG" "$DXVK_REPO" dxvk-native
  echo "dxvk-native $DXVK_TAG"
fi

[ -d SDL3-3.2.12 ] || {
  get https://github.com/libsdl-org/SDL/releases/download/release-3.2.12/SDL3-3.2.12.tar.gz dl/SDL3-3.2.12.tar.gz
  tar xzf dl/SDL3-3.2.12.tar.gz
}

if [ ! -d libadrenotools/.git ]; then
  echo "fetch libadrenotools"
  git clone -q --depth 1 --recursive https://github.com/bylaws/libadrenotools.git libadrenotools
fi

# (built from Mesa's source by .github/workflows/driver.yml with tools/turnip/build.sh)
if [ ! -f turnip/libvulkan_turnip.so ]; then
  echo "fetch Turnip 80b500ce96"
  mkdir -p turnip
  get https://github.com/xav12k/galvan-port-3/releases/download/turnip-80b500ce96-2/libvulkan_turnip.so turnip/new.so
  echo "1163a05eac2e37f592d5719b847a36daa295cced226b0245a90e3bc0cdc5d7f7  turnip/new.so" | sha256sum -c -
  mv turnip/new.so turnip/libvulkan_turnip.so
fi

if [ ! -f stb/stb_vorbis.c ]; then
  echo "fetch stb_vorbis.c"
  mkdir -p stb
  get https://raw.githubusercontent.com/nothings/stb/master/stb_vorbis.c stb/stb_vorbis.c
fi

# PC textures on GPUs without them (gfx/dxvk/hp_bcemu.cpp): etcpak (BSD-3-Clause), with bcdec (MIT / public domain)
if [ ! -d etcpak/.git ]; then
  echo "fetch etcpak"
  git init -q etcpak
  git -C etcpak fetch -q --depth 1 https://github.com/wolfpld/etcpak.git a43d6925bee49277945cf3e311e4a022ae0c2073
  git -C etcpak checkout -q FETCH_HEAD
fi

# Frame generation: Bloodframe (MIT; no model is in it), with its two libraries
if [ ! -d bloodframe/.git ]; then
  echo "fetch bloodframe"
  git init -q bloodframe
  git -C bloodframe fetch -q --depth 1 https://github.com/ducvd89/bloodframe 2eff8c871a7dadc59dc42afd2ebaac9b6c4def79
  git -C bloodframe checkout -q FETCH_HEAD
  git -C bloodframe submodule update -q --init --depth 1 thirdparty/pe-parse thirdparty/volk
fi

echo "third_party ready"
