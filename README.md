# Parallax

Run standalone Quest apps on a Windows PC (working name). See [PLAN.md](PLAN.md).

**Download:** get `parallax-host.exe` from the [latest release](https://github.com/TheBigStudioYT/parallax/releases/latest). Right now it opens the launcher: an app library for your APKs, a Store page with links to the official stores, and a settings page, over a 3D sunset room. Click an app to run it in Android (step 1 of running Quest apps; VR apps need the VR layer, which comes next).

![Parallax launcher](docs/images/launcher-library.png)

Your APKs are kept in `%USERPROFILE%\Parallax\Apps` and settings in `%USERPROFILE%\Parallax\settings.ini`.

## Virtual headset (PC VR games without a headset)

On laptops with two graphics chips, the driver tells SteamVR and games to use the
stronger one (for example the NVIDIA card), so a game can't get stuck on the built-in chip.

The **Virtual headset** page installs Parallax's SteamVR driver (built from
`vrdriver/`, embedded in the exe). SteamVR then sees a headset, whose view fills your
main screen (Alt+Tab to get back to Parallax), and two controllers moved by your **touchpad**:

- left third: left hand. Touch lowers the hand to the ground under your finger (top
  of the pad = forward); swipe down to push yourself forward; lift to raise it.
  **Stand height** sets how far below your head the hand touches down; lower it if
  touching down throws you up.
- middle third: right hand, the same way.
- right third: look around.
- a hand with no finger on it rests in front of you and points where you look, so
  its laser can aim at menus: look at a button and press E. Raise **Laser tilt** if
  the lasers land low.
- keys: arrows look; left hand Q trigger, A grip, Z/X buttons, Tab menu; right hand
  E trigger, D grip, C/V buttons, Enter menu; Esc opens SteamVR's menu (it presses the left menu button).
- Looking up tilts where the hands land up in front of you, so they touch walls:
  swipe down to climb. Fast swipes launch you; the game turns hand speed into speed.
- **Space** slams both hands down and back, launching you toward where you look.
- **R: aim mode.** The other controls pause; slide anywhere on the touchpad to turn
  the right hand's laser, then click the touchpad to select (R again cancels).

Needs SteamVR (free on Steam) and, for the touchpad, a Precision Touchpad. Keep
Parallax open (minimized is fine) with the controls on while playing. Games are
not modified. Still, try private lobbies first and check each game's rules.

### Webcam hands (beta)

Card 4 on the **Virtual headset** page tracks your real hands with a webcam and moves the
virtual hands with them (Google's MediaPipe Hands models, run by ONNX Runtime; see
`host/src/mocap.cpp`). Keep `onnxruntime.dll` next to `parallax-host.exe` (it comes in the
zip).

- Hold your hands up about an arm's length from the camera. The picture is like a wall in
  front of you: its lower 40% (below the yellow line in the preview) is the ground. Pull
  your hands down through it to walk forward; pull fast to launch. Up high climbs walls
  when you look up. Toward the camera reaches forward a little.
- Your right hand should get the coral skeleton in the preview. If it's teal, your webcam
  sends a mirrored picture: click **Flip camera**.
- Hand positions are filtered against shake and glide smoothly between camera frames. A
  hand the camera loses mid-swing coasts on briefly (fast hands blur), then is held still
  for 1.5 s before it goes back to the touchpad.
- **Sharp camera** asks the webcam for a short exposure so fast hands blur less. It needs a
  bright room; Parallax gives the camera its automatic exposure back when it stops.
- Bend your index finger or pinch thumb and index = **trigger**; curl the other fingers
  (a fist) = **grip**. Your eyes-to-hand line aims the laser.
- **Hand movement** scales how far the virtual hands move. Space still jumps, and a hand the
  camera can't see falls back to the touchpad.

### Quick start, Restart and Update (v0.8.9)

- **Launch & set up** (top of the Virtual headset page) does everything: installs the driver,
  turns on the controls and touchpad, finds your Joy-Cons or PS4 controllers (asking about
  any it sees in Bluetooth, or helping you pair them), then starts SteamVR.
- **Restart** (bottom of the sidebar) closes Parallax and opens it again.
- **Stick drift** (v0.8.10): each stick learns where it rests and ignores small pushes
  around it (dead zone 20%, change it in card 5's Settings).
- **Gorilla Tag mode** (v0.8.11, card 5; on by itself while Gorilla Tag runs): the trigger
  (ZR/ZL, R2/L2) grabs with the whole hand, and a hand only touches the ground while you
  hold its trigger, so the swing back doesn't pull you back. Longer, bouncier strokes.
- **Arm lower offset** (v0.8.12): if your hands don't reach the ground, lower the arms:
  PS4 D-pad down / up (left Joy-Con D-pad down / right) moves them 5 cm, or type it in
  card 5's Settings.
- **Arms and walking** (v0.8.13): arms bend at the elbow (hands at your sides when you
  point down, reaching out when you point up), you move the way the controller points
  when you push, and launches are gentler.
- **Mic overlay** (v0.8.14): a mic button and a level meter in the top-right corner while
  the controls are on. Click it or press Ctrl+M to mute / unmute your mic for voice chat.
- **Real arms** (v0.15.0): Joy-Cons and PS4 controllers put your hands where real hands were when
  their controllers were turned the same way, learnt from play with a real headset.
- **Sitting mode** (v0.14.0): small wrist swings are enough, for playing at a table. Flick both wrists
  up to jump. Card 5 > Mode, or in Test my arms.
- **Record motion** (v0.13.0): if you have a Quest, play Gorilla Tag through SteamVR while Parallax
  records how your head and hands move (nothing else), to build better arms for people without one.
- **Arm layers** (v0.12.0): on top of the turning arms: punch to reach, slam both hands to jump, hold
  the triggers pointing up to climb, and faster swings push harder. Elbows stay bent and only a
  held trigger holds on. Try them in Test my arms: Run, Climb, Tag, Tunnel. Update the SteamVR driver
  (card 1) for climbing.
- **Turning arms** (v0.11.0): Joy-Cons and PS4 controllers swing your hands around your shoulders,
  using only how you turn them. Hold the triggers and swing by turns to run. Try it in
  Virtual headset > card 5 > Test my arms (no webcam needed).
- **My poses** (v0.10.0): Virtual headset > card 4 > Set up my poses. Hold a comfortable pose for
  each direction, see what the gorilla does with it, and try it in a small test space.
- **Joy-Cons + webcam** (v0.9.1): with both on, the Joy-Cons give fast swings and turning, and
  the webcam keeps each hand where it really is. Works in dimmer rooms; hands no longer swap.
- **Joy-Con swings** (v0.9.0): your hands move as far as the Joy-Cons feel your arms move,
  and turning a Joy-Con only turns the hand. Best with fast swings. **Record motion** saves
  36 s of your movement to Downloads, for tuning.
- **Controllers + webcam** (v0.8.17): turn on Webcam hands too and the camera places each
  hand (it follows a PS4's light bar, or your seen hand), while the controller turns it.
- **Gorilla Tag arms** (v0.8.16): controller centred = hands at your sides. Tip it forward
  to reach to the ground, hold the trigger and tip it back to pull yourself forward.
- **Game menu** (v0.8.15): PS4 Options (either controller) or a tap of the right Joy-Con's
  Home opens the game's menu, like Tab. Hold Home to recentre a Joy-Con.
- **Update** looks in your Downloads folder for the newest Parallax download
  (`parallax-host.zip`), and installs it and restarts if it's newer.

### Joy-Cons (motion controllers)

> **PS4 controllers too (v0.8.7):** pick *PS4 controllers* in card 5's drop-down. Plug them
> in by USB or pair them over Bluetooth (hold Share + PS until the light flashes). Each one
> is a hand: the first is left (teal light), the second right (coral); Share swaps them.
> Hold each flat like a remote with the light bar toward you; R2/L2 trigger, R1/L1 grip,
> Cross and Triangle buttons, Options menu, touchpad click recentres. The left stick is
> the hand's thumbstick; the **right stick turns and looks around** (on Joy-Cons too:
> the right Joy-Con's stick). Close DS4Windows, and
> turn off Steam's PlayStation controller support if they don't show up.

Card 5 on the **Virtual headset** page uses Nintendo Switch Joy-Cons as VR controllers
(`host/src/joycon.cpp`). Pair each one in Windows Settings > Bluetooth > Add device (hold
the small sync button on its rail until the lights run); Parallax finds them by itself.

- Hold them like remotes: top end forward, buttons up. Each Joy-Con's motion sensor gives
  its hand the real rotation, and the hand swings from your shoulder to where it points
  (Hand movement in card 4 sets the arm length). Point down through the ground to walk,
  flick fast to launch, point up to reach walls.
- ZL / ZR = trigger, L / R = grip, D-pad left / up = X / Y, A / B, - / + = menu (- opens
  SteamVR's menu), sticks = thumbsticks. Capture / Home (or **Recenter**) sets "forward".
- The laser comes straight out of the top end. SteamVR's Touch profile tilts it by its own
  angle, so if it's off, tap SR (up) or SL (down) on the side rail in game, 5 degrees a
  tap, or click **Laser angle** in card 5 (saved).
- Put each Joy-Con down for a second after it connects: it learns its gyro offset, then
  recentres. Without that the hands slowly turn.
- Parallax reads each Joy-Con's factory gyro calibration, and relearns the gyro offset
  whenever it lies still on something for a second (between rounds). **Auto-centre** (on
  by default) averages where each Joy-Con pointed over the last few seconds and eases that
  average back to straight ahead, so the small creep every gyro has never builds up, and
  your actual reaches aren't pulled.
- **Settings…** in card 5: type how many seconds auto-centre takes (0 = off) and its top
  speed, type the laser angle, and invert turn (left/right), tilt (up/down) or twist.
- A Joy-Con that stays connected but stops sending motion (a Bluetooth hiccup) is closed
  and reopened after 4 s; card 5 says "not sending, reconnecting" meanwhile.
- Turning directions follow the Joy-Con's documented sensor axes (as in the Linux driver).
  If one still moves the opposite way, tick Invert in **Settings…**.
- While you play with Joy-Cons (or webcam hands), Parallax keeps the screen saver, screen-off
  and sleep away: Windows doesn't count them as using the PC. Two minutes after they stop
  moving, Windows' own timers take over again.
- Extract the zip first: run from inside the zip and Windows copies only the exe, without
  `onnxruntime.dll`.
- Connected Joy-Cons take over from webcam hands and the touchpad. Space still jumps.
- If Steam is open, its Switch controller support can fight over the Joy-Cons: turn off
  Steam Input for Switch controllers if they act up.

Protocol from the community's reverse-engineering notes
([dekuNukem/Nintendo_Switch_Reverse_Engineering](https://github.com/dekuNukem/Nintendo_Switch_Reverse_Engineering));
the axis layout was checked against JoyShockLibrary (MIT, Julian Smart).

## Running apps (step 1)

Click an app in the Library and Parallax runs it in **Google's official Android
Emulator**, in its own window. The first time, it asks to download the emulator and
an Android 12L system image from dl.google.com (about 2 GB, after you agree to the
Android SDK terms) into `%USERPROFILE%\Parallax\android-sdk`. That image includes
Google's ARM translation, so it can run the 64-bit ARM code that Quest apps contain.

Needs: Windows 10/11 with **Windows Hypervisor Platform** turned on (Turn Windows
features on or off) and virtualization enabled in the BIOS, plus 16 GB of RAM
recommended.

What works now: flat Android apps run normally. Quest VR apps install and start,
but show nothing yet: drawing them needs Parallax's OpenXR layer, the next step.
The page also says when an app uses Meta's Platform SDK (account checks), which
will likely never run outside a real Quest.

## Import from Quest

The **Import from Quest** tile copies games you own from your own headset into the
Library over a USB cable. It uses Google's `adb` tool: Parallax uses one you already
have (Android Studio's, or one on your PATH), or offers to download Google's
[Platform-Tools](https://developer.android.com/tools/releases/platform-tools)
(about 7 MB) into `%USERPROFILE%\Parallax\platform-tools` after you agree to the
Android SDK terms. The headset needs
[developer mode](https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/)
turned on; the page walks you through it.

Each game's APK lands in `Apps\<Name>.apk`, and any split APKs and OBB game data in
`Apps\<Name>_data`. Nothing on the headset changes. Parallax copies files; it doesn't
unlock anything, so games that check your account online may not run.

![Import from Quest](docs/images/launcher-import.png)

## Build on Windows

Needs [Visual Studio 2022](https://visualstudio.microsoft.com/) with the "Desktop development with C++" workload (it includes CMake).
From a "Developer Command Prompt for VS 2022":

    cmake -S . -B build
    cmake --build build --config Release

The program is at `build\host\Release\parallax-host.exe`.

## Cross-compile from Linux

    cmake -S . -B build-windows -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
    cmake --build build-windows

## The 3D background

The launcher's background is a sunset room by the sea. All of its lighting is
pre-baked: `tools/bake_room.py` builds the scene in Blender and uses Cycles to
bake sunlight, sky light, bounce light, soft shadows, ambient occlusion, distance
haze, the sun's reflection on the sea and the light shafts through the window into
textures (`assets/room/`). At runtime the launcher only draws textured triangles
with Direct3D 11, and the camera drifts slightly with the mouse.

To re-bake (takes 15–30 minutes on a 4-core CPU; `--quick` for a fast, grainy test):

    pip install bpy
    python tools/bake_room.py

It can be turned off in Settings → 3D background.
