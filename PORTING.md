# How GALVAN was brought to Android, and how to do the next Unreal game

For someone (person or AI) who has this repository but was not there. The CHANGELOG says what each version fixed.

## The idea
We do not have the game's source code and do not rebuild it. The app loads the player's own Windows .exe and runs it:

1. **Loader** (`runtime/src/modules*.c`): maps the PE file at its own address, binds its DLL imports to our C functions.
2. **Translator** (`jit/`, Rust, Cranelift): x86-64 machine code to ARM64, function by function when first called, kept in a cache file. `ahead.rs` translates what it finds in the exe before the first start.
3. **Windows in C** (`runtime/src/`): files, threads, sync, CRT, user32, XInput, XAudio2, Media Foundation. Only what the game asks for.
4. **Graphics** (`gfx/`): Direct3D 11 goes to native DXVK, which speaks Vulkan. Frame generation, pacing and driver workarounds are here.
5. **App** (`android/`): Java launcher with a WebView page, `WdActivity` (the game), `PadView` (touch controls), `GameImporter`/`GameFinder` (find the player's files), an Engine.ini written per quality preset.

The APK never contains game files.

## The order that worked
Each step has a log line that proves it.

1. List the exe's imports, compare with the names our runtime has, write the missing ones **all at once**, not one per build.
2. Change every name and path tied to the game (next section). The launcher opens and finds the files.
3. The exe loads, imports bind, the entry point runs. Expect crashes: read the first one, not the last.
4. Unreal reaches `D3D11CreateDevice`, then the first `presents`. A black picture with presents counting is good progress.
5. Menu, sound, input, films. Then a level.
6. Only then speed, heat, Mali, frame generation, touch design, languages.

After every build: one log from a real phone. Say plainly what was not tested on one.

## What is tied to GALVAN and must change
- Exe name and path: `modules_lazy.c`, `modules.c`, `ucrt.c`, `core.c`, `ue5_compat.c`, `k32_misc.c` (search for `Galvan-Win64-Shipping`).
- File names and folders: `GameImporter.java`, `Launcher.java`, `GameText.java` (search for `Galvan/`).
- **Fixed addresses inside the exe. They are wrong for any other exe and can crash it.** Turn off first: `game_unlock.c`, `game_look.c`, `game_text.c`, the letters patch in `w64_jit.c`, the script detector in `prof.c`, and the "hidden or not" patch (`[compat]` in the log). Search for `0x14`.
- Cheat codes (`Codes.java`), the unlock buttons, translated texts, and Engine.ini keys that only UE 5 knows (Lumen, Nanite, Virtual Shadow Maps).
- App name, icon, `Updater.java` (REPO), signing, and `applicationId` in Gradle. The Java package `com.galvan.volvisionmods` is also in the JNI function names in `android_main.c`, so leave it at first.

## Building: read this before the first build
`.github/workflows/build.yml` **encrypts the APK** with `ci/build-lock.pem`. Only the holder of the private key can open it, so a green build gives nobody else an APK. For a new game: make the new repository **private**, take out the `openssl cms` step, and upload the plain APK as a pre-release.

Without a keystore of your own, `tools/build.sh` makes one inside the build folder. If it is not the same next time, Android refuses to install over the last version. Make **one** key for the game and keep it as repository secrets (`WD_KEYSTORE*`), never in a public repository.

`tools/audit_clean_tree.py` helps keep game files and secrets out. Keep it.

## Lessons that cost days
- Memory order: keep `SE64_JIT_TSO=3`. The relaxed levels gained about 2 % in our test.
- Some buttons must be **held**; a tap shorter than one frame is lost. In menus the finger must be a real mouse.
- Low FPS with the graphics chip under 70 % busy is a processor problem, usually the main thread; a lower resolution does not help.
- Heat decides the frame rate after about 3 minutes, so a first-minute number says little. A steady 30 with made pictures beats an unsteady 45.
- Imported drivers can crash. Offer the built-in one after a crash.
- Mali needs its own settings (`Gpu.java`).
- Put facts in the log (settings, driver, thread load, heat, late pictures). Most fixes here came from a log.

## UNDEFEATED: known facts
- Unreal Engine **4.18** (CL 3832480), exe from 2019, Direct3D 11, x86-64, image base 0x140000000, exe 44 MB, game 2.33 GB. No Steam or DRM found.
- 689 imports. Not in this runtime: `_Inf` and 7 `wininet` functions (try "no internet" answers first).
- Different from GALVAN: XAudio2_7 (made through `CoCreateInstance`, an older interface than 2.9), X3DAudio1_7, XAPOFX1_5, DirectSound, PhysX3/APEX DLLs (load the game's own, like tbb12 here), a Media Foundation session for films.
- Object layouts differ from UE 5.6: nothing from `game_unlock.c` applies.
- The readme forbids redistribution. No game files anywhere, no public release before the makers agree.

### Five phases
1. New private repository, names changed, GALVAN parts off, unlocked build. The APK opens, the launcher finds the files.
2. Missing functions and old DLLs; the exe loads and reaches Direct3D.
3. First picture, menu, sound, controller.
4. Playable: touch controls and launcher in this game's own look, saves, films.
5. Speed, heat, Mali, frame generation, credits, the makers' answer, release.
