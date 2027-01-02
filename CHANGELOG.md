# Changelog

## v0.3.44

- Ben stays as he is until his model's mod pack is in place.

## v0.3.43

- New mod: Ben's model (Classic Ben or Classic Ben 2) from a mod pack in Download/Galvan/Mods.

## v0.3.42

- The log names each character's model, its skeleton and Ben's bones.

## v0.3.41

- The game is found by its exe wherever it is kept on the phone.
- The game can move to Download/Galvan with one tap.
- Albedo mode turns the Omnitrix screens red too.

## v0.3.39

- Mod menu: Albedo mode, with white hair, a red jacket, red eyes, a red and black Omnitrix, and red for the aliens' green.
- Mod menu: white hair for Ben, and new colours for his shirt and his eyes.
- Mod menu: Galaxy sky, a night sky of stars with a purple moon.

## v0.3.35

- Omnitrix colours on the wrist too, and new hair colours.
- Cool mode is stronger: it lowers the speed when the phone is hot.
- New heat test in the mod menu.

## v0.3.34

- Mod menu with three pages: graphics, city and sky, style.
- New: Omnitrix colours, picture styles, brightness, more weather, every hour of the day and more alien sizes.
- New: save your own mode, surprise mode, reset, and codes to share your settings with friends.
- New: movie mode, and a cool mode that helps when the phone gets hot.
- BEST LOOK is lighter, and changing trees and grass no longer stops the game.
- The app finds updates more often.

## v0.3.33

- New: MOD MENU in the launcher. Turn it on to get a MOD MENU button in the game.
- Mod menu: shadows, glow, clouds and fog, fire and smoke, burn marks, trees and grass, sharpness, NPCs and AI cars.
- Mod menu, new and still being tested: time of day, weather, alien size, and hiding the signs on the screen.
- Many more people and cars in the city. If the game gets slow, lower them in the MOD MENU.
- Heat and speed fixes: the picture gets a little smaller when the phone is warm, and fire powers should slow the game down less.
- The screen runs at 60 Hz when the game shows 60 pictures a second.
- The game rests when you leave the app.
- Fixed the picture being too big for the screen with frame generation on.
- Smaller buttons in the launcher, and a REPORT button.

## v0.3.32

- Faster when Heatblast uses his fire.
- Faster when a lot of the city is on the screen.
- Many more people and cars in the city.
- The game rests when you leave the app.

## v0.3.31

- Less battery use: the screen runs at 60 Hz when the game shows 60 pictures a second.

## v0.3.30

- Heat: when the phone gets warm, the game draws fewer pixels until it has cooled down. The sharpening stays on.
- Powers that fill the screen with fire or light should slow the game down less.

## v0.3.29

- Fixed the picture being too big for the screen with frame generation on.
- Logs now show the game's own error message and the game's packed files when it closes by itself.

## v0.3.28

- Game files: auto detect finds the game by its exe, and finds the Engine folder even when it was moved.
- Logs now show what happened just before the game closes by itself.

## v0.3.27

- Memory fix for phones with 4 GB, which may stop the game closing at start.
- A warning shows when the phone storage is almost full.
- Game files: a .zip of the game is now found too, whatever its name, and the app unpacks it for you.
- Logs and problem reports now include more details, so problems can be found faster.

## v0.3.26

- Fixed a crash at start on some phones.

## v0.3.25

- New in LOGS: Report a problem. Your processor and your log are added by themselves. Add a picture of the problem, write what went wrong, and press SEND. Your mail app opens with everything in it, ready to send to the developer.
- A report needs all three: the processor, the log and a picture. If one is missing, the form says what is missing.
- If there is no log yet, play the game once first, then report.

## v0.3.24

- Sharper picture: AMD's FSR 1 sharpening (RCAS) is added at the end of every picture. Edges and text look clearer, without bright outlines around them.
- Less heat: the game draws about 10% fewer pixels on Low, Balanced and High (not on small Mali phones). The sharpening keeps the picture looking clear, and the graphics chip has less work, so the phone stays cooler for longer.
- Low no longer sharpens twice: Unreal's own sharpening is off, because FSR 1 does it better.

## v0.3.23

- Heat: characters that cannot be seen are no longer animated. The aliens one was before stay in the game, hidden, and all of them went on: every transformation made the phone work more.
- Heat: while the pictures are in time, the game's threads ask for slower cores (where the phone allows it). The graphics chip's highest clock is asked for much less often.
- Frame generation 30 -> 60 on a hot phone that cannot hold 30: an even 20, shown at 40, until it has cooled down.
- New switch in GRAPHICS: Low-end phone. 540p, the lightest settings, one traffic car of six, one person in a crowd.
- Health bars, key hints, waypoints and distances look around a few times a second instead of in every picture.

## v0.3.22

- The city: the traffic's timers no longer run several times in a picture when the phone is slow; scripts that only look around do it a few times a second.
- Low: two of three traffic cars are parked out of sight, a crowd has 3 people instead of 8.
- Quick taps on ATTACK 2 and RUN are not lost at a low frame rate. Android's game modes are supported (ideas: SilksongAndroid).
- The app's own search for cars in 0.3.20 and 0.3.21 went on for minutes and took up to a sixth of a core: gone.

## v0.3.21

- The app knows the battery's temperature: from 41 degrees on it goes to 30 pictures a second shown at 60 before the phone slows itself down, and does not try for more until it is cooler (idea: WWE2K14-Android by UnknuwProjects).
- The phone is told how much work a picture really is, and for which rate, on phones that take such hints (from wwe2k14-recomp by Jarrod).
- The search for the game's words, a test tool, no longer runs while playing.
- Low: a sharper picture (70 instead of 60 percent, full textures, light sharpening).

## v0.3.20

- New button UNLOCK POWERS: the features of the Omnitrixes (ultimate forms, master control and the others) and the powers of the aliens.
- The menu's preview picture really is smaller now (0.3.18 used a wrong name and the game refused).
- Low: at most 5 cars that drive themselves instead of 15, no small physics on bodies, fewer sounds at once.
- The log names the game's scripts that the main thread spends its time in.

## v0.3.19

- New cheat codes; the old ones no longer work. The Omnitrixes have a code of their own.

## v0.3.18

- The game's menus: a finger is a real mouse now. It presses as long as it is down, so buttons that must be held (UNLOCK in the store) and sliders work.
- While a menu is open, the action buttons go away and the small ones move to the corner, so that nothing covers the menu.
- The menu's preview picture was drawn at 1980x1080 whatever the resolution was; it is half as wide and high now, which should make the menu faster.
- The Omnitrixes are opened together with the aliens.
- Touch buttons follow the game's own key list: ABILITY 1 to 4, ATTACK 2, LOCK ON and RUN.
- Less work in the background while playing (the test lists are no longer written).

## v0.3.17

- CHEAT CODES: one touch button instead of "Max crystals" and "Unlock all aliens". It opens a box to type a code in.

## v0.3.16

- "Max crystals": a touch button that raises the crystals to 9,999,999 with the game's own function for rewards. Powers and aliens in the
  game's menu are bought with them.

## v0.3.15

- GAME MENU: a touch button for the game's own menu (map, Omnitrix, characters, missions, collectables), which the PC has on the G key.
- "Unlock all aliens" moved next to it: it was under the FPS counter.

## v0.3.14

- The game's text was invisible in Hindi and in the other languages whose letters the game has no font for (Arabic, Persian, Russian, Tamil,
  Punjabi). Unreal's step for such letters is off in a finished game; it is switched on now and takes a font of the phone.

## v0.3.13

- Six more languages, in the launcher, on the touch buttons and in the app's messages: Portuguese (Brazil), Spanish (Latin America) next to
  Spanish (Spain), Turkish, Russian, Tamil and Punjabi. That makes 13 with English.
- The game's text can use the phone's font for Tamil, Punjabi, Russian and letters with marks, where the game has no letters of its own.
- The language list has two columns.

## v0.3.12
- "Unlock all aliens" is a round button of its own in the row at the top, with an open padlock and its name below. It can be moved and resized like the others. It is gone from the typing bar.
- When all are unlocked, a second tap asks whether to try the other aliens too: those that the game has not switched on yet but that have a character. They can look stiff or miss powers.
- ULTIMATE: a touch button for the ultimate form (LB). The round buttons had none.
- The log lists which key and gamepad button does what ("[keys]"), read from the game's own lists, so that the touch buttons can be named after them.

## v0.3.11
- The game files are found by themselves: on the first start a pop-up says "Finding GALVAN game files, please wait", then "Files found, you can play now". If there is no game, it says to check the game folder, and names missing files or an archive that has to be unpacked first.
- The game is played from the folder it was found in, on the phone or the SD card. Nothing is copied and nothing is written there. Android asks once for access to all files; without it, a folder can be chosen as before.
- GAME FILES has "Find game files" to look again.

## v0.3.10
- UNLOCK ALL ALIENS works another way: each alien is unlocked as the game's own vending machine does it. In 0.3.9 the button changed nothing. If the game's way fails, the mark "unlocked" is added by the engine itself.
- 42 aliens can be unlocked; 26 more are in the game's list but not finished, and are left alone.
- If there is no saved game yet, the game is asked to save after unlocking.

## v0.3.9
- UNLOCK ALL ALIENS: a button in the typing bar (the keyboard button at the top) gives the game its own command "Unlock All", without its console and without typing. If the command does nothing, the aliens are unlocked one by one. A message says how many are unlocked, and the log says what happened.

## v0.3.8
- Indonesian and Filipino: launcher, touch buttons, messages and the game's own words.
- Turnip on Adreno 7xx: shaders without the early preambles that can spoil the next draw (shapes in the wrong place for a moment). The first start after the update prepares the shaders again.

## v0.3.7
- Frame generation also starts with the phone's own Qualcomm driver ("System").
- The game's own words can be shown in the chosen language, once there is a list of them.
- Heat: the graphics chip no longer gets its highest clock for minutes because of one short stop or while it is not the limit; that made the phone hot and the processor slow.

## v0.3.6
- Alien powers: the particle programs are prepared in the background as soon as the game makes them. Before, the picture stopped until each was ready, up to half a second the first time.
- Alien powers with frame generation from 60 to 120: the made pictures pause within a second when the game gets slower, and come back when it is over.
- The log says what a sudden drop of the FPS came from.
- The game's own texts are collected while it runs (LOGS, Save the game's texts), so that they can be translated too.
- The app speaks English, Hindi, Spanish, Arabic and Persian: launcher, touch buttons and messages. It follows the phone's language; the button at the top left of the launcher changes it.

## v0.3.5
- Frame generation from 60 to 120: when the graphics chip cannot keep up, only the made pictures pause and the game stays at 60. Before, the game went down to 30 at once. 30 shown at 60 is the last step.
- Frame generation from 60 to 120: shorter waits for the chip's answers about hidden objects.
- The log no longer calls pictures late that were on time at 30 FPS.

## v0.3.4
- Frame generation from 60 to 120 for strong phones with a 120 Hz screen: tap Frame generation once more (Off, 30 → 60, 60 → 120). When the phone cannot hold 60, it is shown 30 at 60 until it can. Not tested on a phone yet.

## v0.3.3
- An imported graphics driver that crashes the game, or stops: the launcher offers the built-in Turnip or the system's driver for the next start. The imported one stays in the list. (The idea: Ultimate_Spider_Man_Android.)
- Processors before ARMv8.4 (Cortex-A55, A76, A78: Dimensity 6300, 7050, 8100, Snapdragon 7 Gen 1 and others): no address test before each ordered access to memory any more; the few that are not aligned are repaired when they happen, as on newer processors since 0.2. Not tested on such a phone yet. Their translated code is made again at the first start. (The idea: outlast-re.)
- Touch controls: each button has its own size (pencil, then tap the button), and GRID places buttons on a grid. On GREEN PAD a tap changes a part's size. (The idea: Grand Theft Auto 2 Recompiled for Android.)

## v0.3.2
- Mali: frame generation can be turned on again. It was switched off in 0.2.9 as a suspect for the black screen, whose cause was another one (0.3.1). On a Mali-G720 it had started and made its pictures all along; how they look there is not tested yet.

## v0.3.1
- Mali, the cause of the black screen with nothing but texts: Arm's shader compiler took DXVK's check "is a texture bound here?" for no at every read of more than one colour channel, so all pictures and most numbers of the 3D world were read as zero. Letters have one channel and were seen. The check is left out on Mali; an empty slot still gives zero. Known from dxvk-mali-android (github.com/brayan6264/dxvk-mali-android), DXVK-Sarek and bionic-vulkan-wrapper.

## v0.3.0
- From FF7Recomp for Android (github.com/bhuiyah/ff7-recomp-android): smaller descriptor pools, because some graphics drivers clean a whole pool for every batch of work; and a crash is handed on to Android, so that the log shows why the app closed the last times and what the driver said.
- Mali, still black in 0.2.9 (only texts are seen): when the picture is black, the log now says which drawing step turned black and whether its textures, shapes and numbers arrived (gfx/dxvk/hp_look.cpp). Shaders are no longer made in the background there, so nothing is left out.
- A new look for the touch buttons: clear glass in black metal, with sharp white pictures that glow green (claw cuts, flying arrows); TRANSFORM is a dial with DNA.
- A CUSTOMIZE button (a pencil at the top): style, size, visibility, moving the buttons and choosing what each one presses. Holding the star still works too.
- 6 styles for the touch buttons, chosen inside the game (CUSTOMIZE, then STYLE): GALVAN, Glass, Neon, Flat, Clear, and GREEN PAD, a whole gamepad in black gloss with sticks that are seen; all its parts can be moved.
- The size of the buttons (80 to 120) and how well they are seen (30 to 100) can be chosen there too.
- The touch buttons are drawn again only when one is pressed, no longer with every move of a thumb.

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
