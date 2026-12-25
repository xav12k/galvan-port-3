# GALVAN - Android port (work in progress)

Android port made by **Shadow Xavier** (https://volvisionmods.com).

This is the code that lets the Windows build of GALVAN, the free fan game by Haez (Unreal Engine 5.6, Direct3D 11), run on
ARM64 Android: an on-device x86-64 to ARM64 translator (`jit/`), a Win64 runtime in C (`runtime/`), DXVK-Native for Direct3D 11
on Vulkan (`gfx/`) and the app with its launcher and touch controls (`android/`).

- **There is no game in here.** The game belongs to Haez: https://haezdev.itch.io/galvan. This port is not made or endorsed by him.
- **There is no release yet.** The files under Releases are locked test builds for the developer.

## License
GNU GPL v3 with a credit rule, see `LICENSE` and `NOTICE`. In short: you may use and change this code, but you must keep the
credit "Android port made by Shadow Xavier", say what you changed, and publish the source of your version under the same license.
Parts from other projects keep their own licenses (`NOTICE`, `THIRD_PARTY_NOTICES.md`).

## Build
`./build.sh --lazy` (Docker) makes `out/GalvanAndroid-Lazy-<version>.apk`. `tools/jit_test/run.sh` tests the translator.
