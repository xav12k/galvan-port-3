# Changelog

## v0.2.9
- Mali phones, against the black screen: the way our Fire Pro app does it, which has a picture on the same phone. No shortcuts for the depth buffer, no blending into formats the chip cannot blend, 8-bit screen buffers, the usual 64-bit picture format also on Low, and no frame generation (it was on when the screen stayed black).
- Fixed: with the limit at 60 and frame generation off, the game stayed at 30 after the transformation film (since 0.2.6).
- Less heat: on a hot phone the graphics chip is no longer held at its highest clock while it has little to do. That heat took the processor's clock down, and with it the frame rate in the city.
- The log says how hot the phone is (`[heat]`).
- A frame limit of the game's own under 30 is raised to 30 (a Dimensity 8400 stood at 15 with nothing to do).
- The log says whether the game's pictures are black (`[picture]`), to find where a black screen comes from.

## v0.2.8
- Ahead of time: the whole game code (about 369,000 functions) is translated once, before the game starts, with a percentage on the loading screen. Until now a function was translated when the game first called it, and the largest ones stopped the picture for up to 0.4 s.
- The translated code stays in a file and is read when it is needed, so the game uses no more memory. The file takes up to about 0.8 GB of storage; with less than 2 GB free it is left out and all goes on as before.
- Closing the app during that is fine: it goes on where it stopped. A damaged file is noticed, function by function.
- The log says how many functions were translated and how many were taken from the file.

## v0.2.7
- The bundled Turnip driver is built from Mesa's own source now (25 December 2026) and has the corrections of the last months for the Adreno 725 and 730.
- Frame generation takes a rest when a third of its pictures come too late: an even 30 instead of an uneven 30 to 60.
- Balanced: fewer and nearer shadows.
- The typing bar empties the game's text box before it types.

## v0.2.6
- Films (the transformation) without stutter: while one is on the screen the game runs at the film's own rate, one picture of the game for each of the film, and frame generation makes no pictures in between.
- Films are handed to the game at the size that can be seen: a quarter of the bytes for the transformation at 720.
- Each film's description is read once, not each time it is opened.

## v0.2.5
- A small keyboard button at the top opens a bar for typing into the game's own text boxes: Z (the game's console), type the text, Enter, delete.

## v0.2.4
- The game did not save on the phone ("Continue" began from the start). The log now says what the game asks of its save files and why it cancels a save (`[save]`). A save that is cancelled three times in a row because levels are still being loaded goes through.
- Test version: the game's own variables for saving, aliens and crystals are written to `saves/game_look.txt` after two and after four minutes.

## v0.2.3
- The graphics driver stopped while the city was drawn (Turnip on an Adreno 725). On Adreno 7xx and 8xx Turnip now draws straight to memory instead of in tiles. If the driver stops all the same, the next start leaves out one more of its shortcuts by itself. The log says whose work stopped the chip and which addresses it could not reach.
- Balanced and High with frame generation: a sixth less 3D scale, because the made pictures need the graphics chip too (it was full, and every third made picture came too late).
- Low and Balanced: the glow around lights is computed at half the size, and the light in smoke with fewer steps.

## v0.2.2
- The render thread no longer waits for the graphics chip's "is it hidden?" answers of the picture just before, but takes those from one picture earlier (`r.NumBufferedOcclusionQueries=2`, as Unreal does on phones).
- The log names the cause of late pictures (`[late]`): which threads worked, and what was compiled, translated, loaded or waited for; every 30 s a summary with all causes.
- DXVK's threads have their own names in the log.

## v0.2.1
- Fixed: with frame generation the picture was stretched twice (Android 12 and newer).
- Fixed: "Steady" went down to 30 although the phone had time to spare. It looks at the real frame rate now, asks for the graphics chip's highest clock before it lowers the rate, and does not go below 40.
- Every setting (also frame generation): when the pictures come too late, the graphics chip gets its highest clock.
- Less work for the graphics chip: NVIDIA's sharpening upscaler, which the game turns on, is off except on High (2 to 4 ms of every picture).
- When the graphics driver stops, the log says in which pass (if the driver has VK_AMD_buffer_marker).
- The measuring pause of the log comes every 1800 pictures instead of every 300.

## v0.2.0
- New, as a test: frame generation (GRAPHICS, "Frame generation"). The game runs at an even 30 and one made picture is shown between each two. It uses Bloodframe by ducvd89 (MIT), the engine of his Bloodborne port. The model, MAKO FG by Eugenio Segala (CC BY-NC 4.0, non-commercial use only), is not in the app: it is downloaded from its author's page when this is turned on. With an own `Lossless.dll` in `Android/media/com.galvan.volvisionmods/`, Lossless Scaling's model is used instead.
- The FPS meter shows the game's own and the made pictures.

## v0.1.9
- The even frame rate is the usual setting now: 60, 48, 40 or 30, whichever the phone can keep up (48 is new, for 120 Hz displays), and it reacts sooner: a sixth of the pictures late instead of a third. A setting of 60 from an older version is changed to it once; 60 and 30 can still be chosen.
- Speed: calls between translated functions hand over five values in registers and get three back (calls 0 to 15 % faster, usual code 7 %, in the test on an ARM server).
- The four little cores get work: background threads may run on them too. The game tries out by itself, on the phone, whether that makes the pictures slower, and keeps what is better (`[perf]` lines in the log).
- The log says which pictures the heaviest compute work reads and writes.

## v0.1.8
- Found the real reason for the 3000 draws a picture in the city: the engine asks for each *movable* object by itself whether it is hidden, and this world is made of movable objects. They go 16 to a draw now, like all others. (0.1.7's change for groups of trees had no effect and is gone.)
- New frame rate "Steady 30-60": holds 60, 40 or 30, whichever the phone can keep up without overheating.
- After an update the code is translated again on all cores (it was one).

## v0.1.7
- Much less work for the graphics chip and the render thread: one hidden-or-not box for each group of trees instead of up to 16 (up to 3000 fewer draws in a picture). The setting of 0.1.2 for this never worked: the number is fixed when the game is packed.
- Speed: multiplications to 128 bits and divisions are done in place instead of in a helper.
- Fixed: the overflow result of IMUL with two or three operands.
- The log says which parts of the engine the processor time goes to.

## v0.1.6
- Fixed: the game stopped during loading when two threads read at the same odd address at the same moment.
- Tests for the translated code with eight threads at once.

## v0.1.5
- Speed: the game's functions are cut into several pieces by Microsoft's compiler (193,875 such cuts in GALVAN); the translator took each piece for a function of its own and left the translated code at every cut. They are one function now.
- Speed: calls between game functions, calls through pointers and jumps to other functions go straight there; `switch` jumps stay inside the function; only changed registers are saved; the function's own memory is read and written without waiting.
- The translated code is made again once, at the first start after the update (with a percentage).
- License: GNU GPL v3 with a credit rule.

## v0.1.4
- The test for hidden objects of 0.1.3 is out again: the graphics driver stopped after three minutes with it, and it was not faster. Instead: one box for each group of trees.
- Less heat, this time for real: the highest clock of the graphics chip is taken back with the kernel's own call while the chip is not the limit.
- Speed: no waiting for earlier memory writes on each call of a Windows function; the table of recently called functions has 65536 places.
- If the graphics driver stops, the game closes and the launcher says so, instead of a frozen picture.

## v0.1.3
- Low: hidden objects are found with one test against a small depth picture instead of a drawn box for each of them (600 to 3400 more draws per picture in the last log). No echo filter for the sound.
- Less heat: the graphics chip only gets its highest clock while it is the limit; the sound mixer runs on the little cores.
- Speed: four times as many places in the table of recently called game functions; Windows functions and functions with a C++ handler take a shorter way.

## v0.1.2
- Mali phones: the app asks for the graphics chip's name and picks its settings: small ones (G52, G57, G68...) get fewer and smaller textures, a lower 3D scale and shorter views; middle ones start on Low and 540p. All get 32-bit scene colour and no geometry-stage light volumes. Not tested on a Mali phone yet.
- Mali: depth that a step only reads is not written back to memory (VK_EXT_load_store_op_none, where the driver has it).
- Phones without little cores (Dimensity 8400, 9300, 9400): the game's other threads use all other cores instead of three.
- From our Fire Pro port: atomic operations at odd addresses no longer end the game on Cortex-A55 / A76 / A78.
- Low, every phone: 32-bit scene colour.

## v0.1.1
- New app icon.
- Low: trees and leaves switch to simpler shapes sooner, small ones are left out earlier, no grass, a lighter edge filter. They took most of the graphics chip's time in the park.
- Speed: tail jumps and functions with a C++ handler take the short way between two game functions too.
- The intro films are found (their paths start at the program's folder). The picture layout of a film comes from the phone's decoder itself.
- The log counts vertices, triangles and pixels of every graphics step, and looks at the worker threads too.

## v0.1.0
- Films play: the transformation, the tutorials and the intro, with sound. The app has its own Windows Media Foundation player now, with the phone's hardware decoder behind it.
- Low is lighter for the graphics chip (sky, blur, light volumes, far foliage).
- The log lists the time of every step of the graphics chip, once in 300 frames.

## v0.0.9
- Speed: the Windows functions that the game calls most (thread storage, locks, memory copies, maths) no longer copy all registers there and back: 10 to 70 times less work per call.
- Speed: a call between two game functions takes a shorter way.
- Less heat: the game's processor clock (RDTSC) runs at the right speed. Idle worker threads waited in loops a thousand times too long, which kept the fast cores busy.
- The main thread stays on the fastest core unless that core is much slower than the others. The speed log itself costs far less.
- ABILITY presses LT, a new ABILITY 2 presses Y, as the game shows them.

## v0.0.8
- New touch buttons after Shadow Xavier's design: USE, LOCK ON, JUMP, ATTACK, ABILITY, TRANSFORM, DODGE, RUN, with a picture and a name.
- The star shows a whole gamepad instead, and back. Holding the star: move the buttons and choose what each one presses (gamepad button or key).
- A thumb that holds a button on the right side can also look around.

## v0.0.7
- Invisible joysticks: put the thumb anywhere on the left half to move, anywhere on the right half to look. Nothing is drawn; a hint shows until the first drag.

## v0.0.6
- Black areas in the picture (System driver): four large compute shaders were always skipped on Adreno drivers, which leaves their pictures unfinished. They run now. If a driver hangs on one, the next start skips them.
- Speed: the game's main thread, which the frame rate waits for, gets the fastest core for itself while that core is really the fastest.
- The log lists the game functions the main thread spends its time in.

## v0.0.5
- Black areas in the picture: the simple exposure method instead of the histogram one (its large compute shaders are skipped on Adreno drivers), and no local exposure.
- GALVAN's own touch controls: thin green see-through shapes drawn by code; the corner with health and the watch stays free. The FPS meter is no longer over the mission list.

## v0.0.4
- Faster game code: loads use `LDAPR` instead of `LDAR` where the CPU has it (the same order x86 promises, without waiting for older stores). The code translated so far is kept.
- The Turnip driver in the app can be used: libraries are unpacked at installation, a driver cannot be opened inside the APK.
- Lighter Low and Balanced presets (Low has no shadows).
- The log has one line every 10 s with the busiest threads, clocks, GPU load and draw calls.

## v0.0.3
- Launcher: its own layout for GALVAN (menu on both sides, the picture fills the screen) with Shadow Xavier's background.

## v0.0.2
- The start no longer crashes on the missing OpenCV library: a DLL or function that is loaded late and is not there now answers 0 and is named in the log, instead of ending the game.
- All Windows functions the game imports are there (checked with the runtime's own lookup against the game's import tables).
- C++ streams (numbers, lines, seeking), std::thread::join and the classic locale work instead of being placeholders.

## v0.0.1 (first test build)
- First start of the PC game on Android: Unreal Engine 5.6, DirectX 11, on the runtime of our Action Arcade Wrestling port.
- New Windows functions for Unreal 5.6; C++ file and text streams read past their first buffer; regular expressions.
- Graphics presets written as the game's own Engine.ini (Lumen, virtual shadow maps, Nanite and TSR are off).
