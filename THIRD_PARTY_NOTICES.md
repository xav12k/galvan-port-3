# Third-Party Notices

The code of this repository is under the GNU GPL v3 with additional terms (`LICENSE`, `NOTICE`); it is based on watch-dogs-android (MIT, `LICENSES/MIT-watch-dogs-android.txt`). It contains **no** game files.

Building the Android APK fetches and links the following open-source third-party projects:

## Cranelift (`cranelift-codegen`, `cranelift-frontend`)
- **Project**: Bytecode Alliance / Wasmtime — <https://github.com/bytecodealliance/wasmtime>
- **License**: Apache License 2.0 with LLVM Exception
- **Usage**: On-device x86-64 → ARM64 / x86-64 code generation in the clean-room Lazy JIT (`jit/`).

## `iced-x86`
- **Project**: <https://github.com/icedland/iced>
- **License**: MIT License
- **Usage**: x86-64 instruction decoding in `jit/`.

## DXVK Native 1.9.2b
- **Project**: <https://github.com/Joshua-Ashton/dxvk-native> (upstream <https://github.com/doitsujin/dxvk>)
- **License**: zlib/libpng License
- **Usage**: Direct3D 11 & DXGI translation layer over Vulkan (with Android WSI in `gfx/dxvk/`).

## SDL3 (3.2.12)
- **Project**: <https://github.com/libsdl-org/SDL>
- **License**: zlib License
- **Usage**: Android Activity/window lifecycle, touch/mouse/gamepad input, and audio playback (`android/`).

## `libadrenotools`
- **Project**: <https://github.com/bylaws/libadrenotools>
- **License**: BSD-2-Clause License
- **Usage**: Custom Vulkan driver loading on Android (Auto-Turnip on Adreno 6xx / legacy Adreno 7xx <Vk1.3 and user-imported `.zip`/`.so` drivers).

## Mesa Turnip (Freedreno Vulkan Driver)
- **Project**: Mesa 3D (<https://gitlab.freedesktop.org/mesa/mesa>) / AdrenoToolsDrivers packaging
- **License**: MIT License
- **Usage**: Optional bundled open-source Vulkan driver for Qualcomm Adreno 6xx, 7xx and 8xx GPUs (`libvulkan_turnip.so`), built from Mesa revision 80b500ce96678ba025c26a8e80e5eef0956897f2 by `tools/turnip/build.sh`, without changes.

## `stb_vorbis` / `stb`
- **Project**: <https://github.com/nothings/stb>
- **License**: MIT / Public Domain (Unlicense)
- **Usage**: Runtime utility headers.

## `etcpak` and `bcdec`
- **Project**: <https://github.com/wolfpld/etcpak> (Bartosz Taudul), <https://github.com/iOrange/bcdec> (Sergii Kudlai)
- **License**: BSD-3-Clause; MIT / Public Domain (Unlicense)
- **Usage**: BC textures converted to ETC2 / EAC on GPUs without BC formats (`gfx/dxvk/hp_bcemu.cpp`).

## Game
GALVAN is made by Haez. Ben 10 is a trademark of its owners. This is an independent, unofficial project.
