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

## `wwe2k14-recomp`
- **Project**: <https://github.com/Jarrodfeng/wwe2k14-recomp> (Jarrod)
- **License**: BSD-3-Clause
- **Usage**: Ideas against heat on phones, written anew here: real work and the rate of now for Android's performance hints, SDL's event wait
  (`runtime/src/android_perf.c`, `android/native/android_main.c`).

```
BSD 3-Clause License

Copyright (c) 2026, Jarrod (github.com/Jarrodfeng)

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## `WWE2K14-Android`
- **Project**: <https://github.com/UnknuwProjects/WWE2K14-Android>
- **License**: GPL-3.0
- **Usage**: The idea to go by the battery's temperature (`runtime/src/android_perf.c`, `steady.c`); no code.

## `SilksongAndroid`
- **Project**: <https://github.com/jakobkhansen/SilksongAndroid> (SilksongAndroid contributors)
- **License**: MIT
- **Usage**: The idea of the game mode settings (`android/app/src/main/res/xml/game_mode_config.xml`) and of keeping taps that are shorter
  than a picture for the triggers too (`runtime/src/xinput.c`); no code.

## Game
GALVAN is made by Haez. Ben 10 is a trademark of its owners. This is an independent, unofficial project.

## mw3-recomp

https://github.com/yassinsolim/mw3-recomp, yassinsolim, GPL-3.0. Ideas, no code: the game rests while the app is away (`user32.c`), and the screen is asked for its own 60 Hz mode when the game shows 60 pictures a second (`WdActivity.java`).

## UE4SS (RE-UE4SS)

The Bellwood version can load UE4SS (https://github.com/UE4SS-RE/RE-UE4SS, MIT License) from the player's own storage. It is not part of
this project or of the APK. `runtime/src/hooks.c` and `runtime/src/ue4ss_compat.c` are our own code.
