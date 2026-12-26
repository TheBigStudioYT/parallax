# Parallax — Project Plan

> **Working name.** Don't use "Horizon", "Quest" or "Meta" in the final product name; they are Meta trademarks.

## 1. Goal

Run standalone Quest 3 apps (Android APKs) on a Windows PC, with:

- **VR mode:** play through any PC VR headset via OpenXR (SteamVR, Meta Link, etc.).
- **Desktop mode:** play flat on a monitor with keyboard/mouse or gamepad standing in for the headset and controllers.
- **Mocap:** feed real full-body tracking (SlimeVR, Vive trackers, or a plain webcam) into games that use Quest body tracking.

Parallax is a **compatibility layer** (in the spirit of Wine/Proton), not a hardware emulator. We don't emulate the XR2 Gen 2 chip or boot Meta's firmware. We run the app's Android code and reimplement the Meta-specific APIs it calls.

## 2. Ground rules (legal and ethical)

These are part of the design, not afterthoughts:

1. **No Meta code or firmware is copied or redistributed.** All Meta-API support is written clean-room from public documentation (the OpenXR registry and Meta's public developer docs).
2. **Users supply their own APKs**, extracted from content they own or built themselves. Parallax never downloads, hosts or shares apps.
3. **No DRM or entitlement bypass.** The Meta Platform SDK's entitlement checks are never faked. Apps that require them are marked unsupported.
4. Use open-source components with compatible licenses, and track every dependency's license in `THIRD_PARTY.md`.

## 3. Architecture

```
┌──────────────────────── Windows PC ─────────────────────────────────┐
│                                                                     │
│  ┌──────────── Android guest (emulator / VM) ──────────────┐        │
│  │  Quest APK (arm64 → x86_64 via ARM translation)         │        │
│  │     │  OpenXR calls (+ XR_FB_* / XR_META_* extensions)  │        │
│  │     ▼                                                   │        │
│  │  Parallax Runtime  (OpenXR runtime, Monado-based)       │        │
│  │     • core OpenXR + Meta extension implementations      │        │
│  │     • swapchains backed by guest GPU (gfxstream)        │        │
│  └─────┬───────────────────────────────▲───────────────────┘        │
│        │ frames + layer info            │ poses, input, body joints │
│        ▼                                │                           │
│  ┌──────────────── Parallax Host (Windows, C++) ──────────────┐     │
│  │  • OpenXR *app* talking to SteamVR / Meta Link runtime     │     │
│  │  • Desktop mode: flat window + KB/mouse → fake HMD/ctrl    │     │
│  │  • Mocap hub: SlimeVR / VMC / webcam pose → body skeleton  │     │
│  └────────────────────────────────────────────────────────────┘     │
└─────────────────────────────────────────────────────────────────────┘
```

### Components

| Component | What it does | Starting point |
|---|---|---|
| **Guest environment** | Runs arm64 Android apps on x86_64 Windows | Android Emulator (AVD) x86_64 image with ARM translation; later maybe a custom AOSP image |
| **Parallax Runtime** | OpenXR runtime inside Android that apps load | Fork of **Monado** (Boost license, already supports Android) |
| **Bridge protocol** | Moves poses and input in, frames out | Custom low-latency protocol over the emulator's pipe/gRPC or virtio; shared GPU memory later |
| **Parallax Host** | Windows app that is a normal OpenXR client to SteamVR, or a flat window | C++20, OpenXR SDK, D3D11/Vulkan |
| **Mocap hub** | Merges tracker/camera data into a Quest-format body skeleton | SlimeVR server / VMC protocol input; MediaPipe Pose for webcam |
| **Compat database** | Tracks per-app status, needed extensions and workarounds | JSON in repo, community-editable later |

### Things to know about how Quest apps load OpenXR

- Most modern Quest apps use OpenXR through either the **Khronos loader** or **Meta's own loader** bundled in the APK.
- The Khronos Android loader finds the active runtime through the standard *runtime broker*. Parallax installs as that runtime.
- Apps that bundle Meta's loader may only look for Meta's runtime. For those we need a **loader shim**, a Parallax-supplied `libopenxr_loader.so` that the user's APK is repacked to use locally. Research spike R3 decides how.
- Legacy **VrApi** apps (pre-2022) are out of scope for v1.

## 4. Phases

### Phase 0: Research spikes (≈ 3–4 weeks)

Each spike ends in a short write-up in `docs/spikes/`.

| # | Question | Pass criteria |
|---|---|---|
| R1 | Can the Android Emulator run an arm64 OpenXR APK with an installable runtime and acceptable GPU (Vulkan/GLES) support? | `hello_xr` (Android, arm64) starts and reaches `xrCreateSession` against a stub runtime |
| R2 | How do we get rendered frames out of the guest fast? | Measure (a) readback + copy and (b) host-side texture sharing through gfxstream. Record latency and FPS for each |
| R3 | How do Meta-loader apps find their runtime? | A test app with Meta's loader loads Parallax's runtime via the shim |
| R4 | Which OpenXR extensions do real Quest apps ask for? | A logging runtime records `xrEnumerateInstanceExtensionProperties` and `xrCreateInstance` requests from 10+ APKs you own; produce a frequency table |
| R5 | Windows on ARM (Snapdragon X) PCs could run arm64 code natively, with no translation. Worth a secondary target? | Yes/no recommendation |

### Phase 1: MVP, "hello_xr on SteamVR" (≈ 2–3 months)

- Monado-based Parallax Runtime installed in the Android guest.
- Bridge v1: poses and controller input into the guest; frames out via readback (slow is fine).
- Parallax Host: OpenXR client on Windows that shows guest frames in a real headset.
- Desktop mode: flat window, WASD + mouse look moves the virtual head, and keys drive virtual controllers.
- Controller interaction profiles: `/interaction_profiles/oculus/touch_controller` and `/interaction_profiles/meta/touch_controller_plus` (Quest 3), remapped to whatever the PC controllers are.

**Done when:** `hello_xr` and one Godot or Unity sample you built for Quest run in a PC headset with head and controller tracking, at any frame rate.

### Phase 2: Performance (≈ 2–3 months)

- Zero-copy (or single-copy) frame path chosen from R2.
- Pose prediction and timing so motion-to-photon latency stays under 30 ms (target 20 ms).
- Support the common rendering features: multiview, foveation requests (accept and ignore at first), `XR_FB_display_refresh_rate`, `XR_FB_color_space`.

**Done when:** a sample scene holds 72–90 FPS at Quest-level resolution on a mid-range GPU.

### Phase 3: Meta extension coverage (ongoing)

Order of work comes from the R4 frequency table. Likely early wins:

| Extension(s) | Plan |
|---|---|
| `XR_EXT_hand_tracking`, `XR_FB_hand_tracking_aim/mesh/capsules` | From PC hand tracking (Index knuckles, Leap/Ultraleap) or synthesized from controllers |
| `XR_FB_passthrough` | **v1 (decided): stub.** Report passthrough as available and draw a solid color (black by default) where it would appear. Apps asking for raw camera frames get a blank feed. Later: virtual room, or the host headset's own passthrough if available |
| `XR_FB_scene`, `XR_FB_spatial_entity*` | A user-configurable fake room (walls, floor, desk), saved per setup |
| `XR_FB_body_tracking`, `XR_META_body_tracking_full_body` | Driven by the mocap hub (Phase 4); estimated from head and hands until then |
| `XR_META_performance_metrics`, misc. | Plausible values or no-op |

Also in this phase: the compat database and a test matrix of open-source and self-built apps.

### Phase 4: Mocap, the unique feature (≈ 2–3 months)

- **Inputs:** SlimeVR (via its server's output), the VMC protocol (covers many tracker setups), SteamVR trackers, and a webcam via MediaPipe Pose (33 landmarks).
- **Solver:** retarget any input onto the Quest body-tracking joint sets (70 joints for `XR_FB_body_tracking` and 84 joints for full body), with IK to fill gaps and smoothing for webcam noise.
- **Calibration:** a T-pose plus height and arm-span step in the host UI.
- **Bonus:** inject leg tracking into games that only expect upper-body data, as an opt-in.

**Done when:** a test app that visualizes the body-tracking API shows correct full-body motion from (a) SlimeVR and (b) a single webcam.

### Touchpad controls (planned)

Play arm-movement VR games (the kind where you move by pushing off the ground with
your hands) with nothing but a laptop touchpad. The touchpad is split into three
zones, one finger in each:

![Touchpad zones sketch](docs/images/touchpad-zones-sketch.png)

| Zone | Controls | How |
|---|---|---|
| Left third | Left hand | Finger position = hand position (absolute): left/right = sideways, up/down = height |
| Middle third | Right hand | Same as the left hand |
| Right third | Head / look | Drag to turn and look around (relative, like a mouse) |

How it works:
- Windows Precision Touchpads report each finger separately (up to 5) with exact
  positions. Parallax reads them as raw HID input (`RegisterRawInputDevices`,
  digitizer usage page 0x0D, touchpad usage 0x05, parsed with the `HidP_*` API).
- Each finger is assigned to the zone it first lands in and keeps controlling that
  hand even if it drifts over a zone line.
- Lifting a finger leaves that hand where it was, so you can "re-grab" like
  lifting a mouse.
- While a game runs, the mouse pointer is hidden and held in place so touches don't
  move it.

Open questions:
- Hand depth (reaching forward/back): hold a key to switch the up/down axis to
  forward/back, or tie it to how many fingers are down?
- Grip and trigger: tap in a zone, or a second finger in the same zone?
- Windows' own three- and four-finger gestures can't be blocked by apps; Parallax
  should tell the person how to turn them off while playing.

### Launcher background (done, v0.2.0)

A pre-baked 3D sunset room by the sea, drawn behind the launcher. `tools/bake_room.py`
bakes all lighting, shadows, AO, haze, sea reflections (with real 3D swells) and
the window light shafts into textures with Blender Cycles; the launcher draws only
textured triangles (Direct3D 11) and moves the camera slightly with the mouse.

### Import from Quest (done, v0.4.0)

The launcher copies installed apps from the person's own headset over USB with
`adb` (`pm list packages -3`, `pm path`, `adb pull`, plus `/sdcard/Android/obb/<pkg>`).
adb is found locally or downloaded from Google with the person's consent.
System apps (`com.oculus.*`, `com.meta.*`, ...) are hidden. No DRM is touched: entitlement
checks still apply when the app runs, so Platform SDK titles stay unsupported.

### Running apps, step 1 (done, v0.5.0)

Clicking a Library app runs it in Google's Android Emulator (downloaded on first use:
stable emulator + `system-images;android-32;google_apis;x86_64`, which has ARM
translation, `ro.ndk_translation`). Parallax creates its own AVD, boots it on port
5584, installs with `adb install`/`install-multiple` (plus OBB data) and opens the app
by its LAUNCHER, Quest VR or OpenXR category. Its own zip/inflate and binary-manifest
reader (`zipread.cpp`, `apkinfo.cpp`) tells VR apps, OpenXR vs VrApi and Platform SDK
use apart. Next: our OpenXR runtime inside the image (step 3), then drawing Android
inside the Parallax window instead of the emulator's.

### Virtual headset for SteamVR (v0.6.0)

`vrdriver/` is an OpenVR driver DLL (headers vendored in `third_party/openvr`, BSD-3)
with a desktop-window HMD (both eyes drawn full-window, IPD 0) and two controllers
using SteamVR's bundled Touch input profile so games' existing bindings apply. Poses
come from the launcher through shared memory (`vrlink.h`); the launcher reads the
Precision Touchpad as raw HID with RIDEV_INPUTSINK and maps the three zones from the
sketch. Built with MinGW: SteamVR calls two struct-returning methods (GetPose,
ComputeDistortion) with MSVC's this/return-buffer order, so those vtable slots are
patched with MSVC-order adapters. Installed with SteamVR's `vrpathreg adddriver`.

v0.6.1: the HMD's display covers the whole main screen (its real size and refresh
rate). With a 1280x720 window SteamVR showed "Headset Error -202" (compositor not
fullscreen) and never readied the headset. The launcher compares the installed DLL with
the one it carries and offers "Update driver" when they differ.

v0.6.7: laptops with two graphics chips. The main screen is wired to the built-in
chip, so a game could start on Intel while SteamVR's compositor ran on the NVIDIA card;
every frame was refused (VRCompositorError 102, TextureIsOnWrongDevice) and the game
sat on its loading screen. The driver now sets Prop_GraphicsAdapterLuid_Uint64 to the
hardware adapter with the most dedicated video memory, so SteamVR and games both use it.

### Webcam hand tracking for the virtual headset (v0.7.0, beta)

Both hands are tracked with a regular webcam and move the controllers directly
(host/src/mocap.cpp). Pipeline, as MediaPipe Hands: Media Foundation reads the camera
(RGB32, NV12 or YUY2, near 640x480) -> palm detector (192x192, 2016 SSD anchors) when fewer
than two hands are tracked -> 21-joint landmark model (224x224) on a rotated crop per hand,
whose joints give next frame's crop. Models are MediaPipe's lite tflite files converted to
ONNX (assets/mocap/), run with ONNX Runtime 1.20.1 loaded from onnxruntime.dll by full path
(Windows 11 has its own, older copy). About 11 ms per frame for two hands on a desktop CPU.

Mapping (host/src/vrcontrol.cpp): picture position -> left/right and up/down; apparent hand
size against its ~20 s average -> forward reach; eye-to-hand line -> controller aim.
v0.7.1, after the first real test felt bad: positions go through a 1-euro filter; a lost hand
is held for 1.5 s instead of snapping to the resting pose (the camera loses hands at the
bottom edge, and the snap read as a huge stroke); the lower 40% of the picture is the
ground, and moving further down slides the hand back along it instead of into it, so
pulling down the picture walks you forward (depth from hand size alone was too weak and
noisy); a Flip camera setting for webcams that send a mirrored picture (that can't be
detected from the picture: mirroring keeps a right-hand shape on the left).
v0.7.2, "doesn't like quick movements and jitters a bit": the tracker predicts each hand's
crop from its speed and widens it when fast, re-runs the palm detector in the same frame a
hand is lost, and looks for a second hand every other frame (synthetic test, hand sliding
70/100 px per frame: kept in 20/20 frames, was 15 and 12). The controls glide between camera
frames instead of chasing (steady hand speed), filter less when fast and more when still,
and let a swing coast up to 0.08 s / 15 cm through a lost frame. Sharp camera sets a short
manual exposure (IAMCameraControl) for less motion blur, the main cause left. Gestures
from joint distances in palm lengths: index curl or thumb-index pinch -> trigger, middle/
ring/little curl -> grip. Hands the camera loses fall back to the touchpad. Keep it only if
fast Gorilla Tag-style strokes feel right in testing; webcams are weak at depth and add delay.

### Joy-Cons as motion controllers (v0.8.0)

Webcam hands were "ok" in SteamVR but barely worked in Gorilla Tag, so: Switch Joy-Cons over
Bluetooth HID (host/src/joycon.cpp). Subcommands 0x40 (IMU on) and 0x03/0x30 (full 60 Hz
reports, 3 IMU samples 5 ms apart); buttons, sticks, accel (0.000244 g/digit) and gyro
(0.070 dps/digit). Axes: X along the Joy-Con to its top, Z out of the face on L / the back
on R (factory flat offsets +-4081 on Z). A Mahony filter levels the gyro with the
accelerometer (trusted only near 1 g), gyro offset is learnt while still, and a check that
tilting moves "up" the way the gyro says flips the gyro sign if a controller disagrees.
Position: a 3DOF arm model (shoulder + 0.7 m along where it points, scaled by Hand
movement), with the same ground slide as webcam hands. Tested only with simulated reports
(Python generates 0x30 reports for scripted motion; orientation and hand positions match).

v0.8.1: first user test said hands "move wrong and rotate wrong". The axis mapping matches
JoyShockLibrary's, but the gyro offset was only learnt while the reading was within 4 dps of
the current offset (starting at 0), so a Joy-Con with a bigger offset never learnt it and
kept turning. Now "still" means a steady reading (within 2 dps of its recent average) near
1 g; the first offset is taken at once and restarts the orientation, and the hand
recentres. Joy-Con lasers get their own angle (default 20 degrees, SR/SL nudge 5 degrees in
game, saved as [JoyCon] Aim) to line the laser up with the top end.

v0.8.2: next report: "I move it left, it goes right" (yaw reversed). Open-source drivers
disagree on the gyro's signs relative to the accelerometer (JoyShockLibrary: same axes;
BetterJoy: Y and Z reversed), and the old whole-gyro sign check can't see a single reversed
axis. Now each gyro axis checks itself: when turning about one axis clearly dominates, its
predicted change of "up" (-w x up) is compared with the accelerometer's; 40 net
disagreements flip that axis. Starts with yaw and pitch reversed (BetterJoy's layout, fits
the report). Yaw is only checkable while the Joy-Con is tilted. Simulated with all four
sign layouts and a 3-4 dps offset: the three plausible ones end on the true direction.

v0.8.3: the screen saver came on mid-game (Joy-Cons aren't Windows input). While a Joy-Con
moves (>2 degrees, a button or its stick) or the webcam sees a hand, every 20 s the
controls loop calls SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) and,
if Windows has seen no input for 20 s, injects a zero mouse move (SendInput), which resets
the idle timer the screen saver uses. Stops 2 minutes after the last movement.

v0.8.4: "I have to recentre every minute." The offset learner accepted "held still"
(gyro within 2 dps of its 0.1 s average, offset within 6 dps) and took 2% a sample, so a
hand turning slowly and steadily was learnt as offset, and yaw (which the accelerometer
can't check) crept. Now the offset is learnt only when it lies on something: gyro within
1.2 dps of its average and the accelerometer within 15 mg of its average for 1 s; the mean
of that stretch is the offset. The loose test is used once, for a first estimate. Plus
Auto-centre: the heading eases back to forward at 1/25 per second (weighted by how level
it points). Simulated 60 s with table start, hand wobble and slow 3 dps turns: old 10-15
degrees off, new within about 1 degree.

v0.8.5: "my arms froze" (in Gorilla Tag). Likely a Joy-Con connection that stayed open
but stopped sending: the read loop kept re-asking for reports but never reopened, and the
hand fell back to the still resting pose. Now 4 s without a motion report closes the
handle and the scanner reopens it; card 5 shows "not sending". Also: a Settings window
(plain Win32 controls, joydialog.cpp) for typed values: auto-centre time constant and
speed cap, laser angle, and invert turn / tilt / twist (the Joy-Con's relative orientation
is split into yaw, pitch, roll (Y-X-Z), the chosen ones are negated and put back together,
so movement follows too). Saved as [JoyCon] CenterTime, CenterMax, InvertTurn/Tilt/Twist.

v0.8.6: "they don't work correctly and drift away". Built a realistic simulator (arm
swings about the shoulder with their linear acceleration, 1.6 Hz strokes up to ~390 dps
and ~4.6 g, twist, tremor, offset +-2.5 dps drifting up to 0.6 dps a minute, +-2% scale,
noise, factory calibration a little off) and ran it end to end through JoyCons and
VrControl in real time. v0.8.5 there: 53-63 degrees mean error, the VR hand turned the
same way as the Joy-Con in only 18-24% of moves. Causes and fixes:
- Gyro signs: v0.8.2's default (yaw and pitch reversed) and its per-axis self-check were
  wrong; the self-check misvotes during swings. The Linux hid-nintendo driver documents
  the axes (X to the triggers, Y left, Z out of the buttons; right Joy-Con Y and Z
  negated; gyro the same as the accelerometer, right-handed), matching JoyShockLibrary and
  the original v0.8.0 mapping. Fixed to that; no self-check.
- Scale: 0.070 dps a count (LSM6DS3 datasheet, Linux driver). BetterJoy's 0.061 is off by
  15%, which turns swings into 5-20 degrees of heading error.
- Offset: the stored factory calibration (SPI 0x6020, or the user's at 0x8026 if marked
  B2 A1) is read on connect: zero point and scale 936 / (sens - origin). The loose
  "held still" guess is only used without it. No more orientation restarts (they
  recentred to wherever the Joy-Con lay).
- Mahony gains tuned on the simulator: kp 3, ki 0.02 (the integral barely matters: heading
  error is unobservable).
- Auto-centre now eases the ~5 s average heading (not the current one) back to forward,
  1/6 a second, at most 3 degrees a second. With a perfect Joy-Con it costs ~1-2 degrees;
  with realistic errors it halves the heading error.
Result on unseen seeds, end to end: 4.0-4.5 degrees mean direction error (95% under 7-8,
worst 8-13), heading within 7 degrees over the minute, same-direction 100% of moves.

### Phase 5: Usability (ongoing)

- Launcher: add APK → check compatibility → one-click launch.
- Per-app profiles: controller remaps, resolution, mocap on/off.
- Installer, logs, crash reports, docs.

## 5. Tech stack

- **Languages (decided):**
  | Part | Language | Why |
  |---|---|---|
  | Runtime (Android) | **C** + C++ | Monado, which we fork, is written in C. OpenXR is a C API, and the runtime must be a native `.so` |
  | Host (Windows) | **C++20** | OpenXR SDK, Vulkan/D3D11 and low-latency code |
  | Bridge protocol | **C++20** with a plain C header | Shared by the runtime and host |
  | Android glue | **Kotlin** | Runtime broker, service and install glue (small) |
  | Mocap | **Python** prototype, then **C++** | MediaPipe is quick to try in Python; final solver lives in the host |
  | Launcher UI (Phase 5) | C++ (Qt or Dear ImGui); C# optional | Decide later; not on the critical path |
  | Tooling and scripts | **Python** | APK inspection, test runners |
  Meta doesn't require any language for apps (games use Unity/C#, Unreal/C++, Godot or native C++), but whatever they're written in, they all reach us through OpenXR's C API, so it doesn't matter to us.
- **Graphics:** Vulkan first (Quest apps are mostly Vulkan now), GLES later. D3D11/Vulkan on the host.
- **Build:** CMake + Android NDK, vcpkg on Windows. CI on GitHub Actions (Windows + Linux runners).
- **Key dependencies:** OpenXR SDK, Monado, Android Emulator / AOSP, MediaPipe, SlimeVR (protocol only).

## 6. Proposed repo layout

```
parallax/
├── runtime/        # Monado fork + Meta extension modules (Android)
├── host/           # Windows host: OpenXR client, desktop mode, UI
├── bridge/         # shared protocol definitions + transport
├── mocap/          # input adapters, solver, calibration
├── tools/          # extension logger (R4), APK inspector, loader shim
├── compat/         # app compatibility database
├── docs/           # architecture, spikes, contributor guide
└── PLAN.md
```

## 7. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Frame transfer from guest to host is too slow | Unplayable in VR | R2 first; desktop mode stays useful at lower FPS; consider a custom AOSP image with direct host GPU access |
| ARM→x86 translation is too slow for heavy games | Low FPS | Target light/medium apps first; evaluate Windows on ARM (R5) |
| Apps depend on the Meta Platform SDK (accounts, entitlement) | App won't start | Mark unsupported; never bypass |
| Meta loader can't be redirected | Many apps unusable | Loader shim (R3) |
| Meta changes APIs and extensions | Ongoing breakage | Compat database, versioned extension modules |
| Legal challenge | Project shutdown | Clean-room rules in §2, no distribution of Meta content, take legal advice before a public launch |
| Scope (this is a huge project) | Burnout | Strict phase gates; recruit contributors after Phase 1 shows it works |

## 8. Open questions

1. Primary dev machine: GPU, CPU (x86 or ARM), which PC headset?
2. Solo or recruiting contributors? (This affects license choice: MIT/Apache-2.0 vs. GPL.)
3. Which 3–5 apps you legally own should be the first targets?
4. Is desktop (non-VR) mode a first-class goal or a debug tool?

## 9. Next steps

1. Answer the open questions.
2. Set up the dev environment: Android Studio + NDK, the Android Emulator, OpenXR SDK, SteamVR.
3. Build Khronos `hello_xr` for Android arm64 and start spike **R1**.
4. Write the extension-logger runtime for spike **R4**.

v0.8.7: PS4 controllers (DualShock 4) as a stand-in while the Joy-Cons are flat. Card 5 is
now "Motion controllers" with a drop-down (Joy-Cons / PS4 controllers), saved as
[JoyCon] Controller (0 / 1). Report layout, calibration (feature 0x02 USB, 0x05 Bluetooth,
which also switches Bluetooth to full 0x11 reports with motion) and lightbar output from
the Linux hid-playstation driver and SDL's hidapi PS4 driver. Motion axes are the
controller's own (x right, y up out of the touchpad, z toward you, gyro right-handed, per
SDL), so no remapping. Same fusion as the Joy-Cons (now one shared fuse()); the time step
comes from the pad's 5.33 us sensor clock. Each pad is a whole hand (first = left, teal
light; second = right, coral); Share swaps them. Buttons become that hand's Joy-Con bits:
L2/R2 trigger, L1/R1 grip, Cross primary, Triangle secondary, Options menu, L3/R3 stick
click, PS / touchpad click recentre, Circle / Square laser angle. Simulated 60 s sessions
(gen_ds4.py: 250 Hz, 2% lost reports, offsets, scale error) end to end through VrControl:
about 5.5 degrees mean direction error, worst ~13, turn and tilt the right way in 100% of
moves. Not yet tried on real PS4 controllers.

v0.8.8: the user's idea (tried and found easy): the right stick turns your view. PS4: left
stick = the hand's thumbstick, right stick = look (either pad). Joy-Cons: the right
Joy-Con's stick = look (no longer sent to the game). Same view turn as the arrow keys,
squared for fine aiming, up to ~2.5 rad/s yaw and 1.5 rad/s pitch at full tilt.

v0.8.9: one-click "Launch & set up" (Quick start card on the Virtual headset page):
installs / updates the driver, turns on the controls, and if no Joy-Con / PS4 controller
is reading, lists Bluetooth devices whose names look like controllers (Joy-Con, Wireless
Controller, DualShock, Pro Controller, ...: BluetoothFindFirstDevice) and asks about each
("is this the one?"; yes switches the controller kind to match and waits 30 s for it);
with none, offers Bluetooth settings (keeps looking for 2 min) or touchpad only; then
starts SteamVR (steam://rungameid/250820). Sidebar: Restart (starts a new copy with
--wait-pid, closes this one) and Update (newest parallax*.zip / parallax-host*.exe in
Downloads; version from a PARALLAX_VERSION= mark, or the UTF-16 "v0.x.y" in older builds;
the running exe is renamed to parallax-host.old.exe, the new one written, restart; the
old copy is deleted at the next start). Tested in Wine: the setup questions, update from
a zip (replaced, restarted, cleaned up).

v0.8.10: stick drift. Each stick (Joy-Con, PS4 left and right) learns where it rests: at
connect (if within 0.4 of the middle) and whenever it sits dead still (within 2 counts)
for 1.5 s inside 0.45 of the middle, the centre eases onto it (0.5 s). Round dead zone
around that centre, default 20%, typed in Settings ([JoyCon] StickDeadZone); the range is
rescaled to the room left toward the edge, so a full push still reads 1.0. Test
(tools/joycon_sim/drift.cpp): a stick resting at +0.27/-0.15 never moves anything; full
push 1.00; one that settles at +0.35 after a push stops within ~2 s.

v0.8.11: Gorilla Tag mode (card 5: auto / on / off; auto = while "Gorilla Tag.exe" runs,
checked every 2 s; [JoyCon] GorillaMode). Found why "my hand grips the ground and I come
right back": the arm model kept any hand pointing below the ground sliding along it, so
the return swing dragged forward on the floor too. In Gorilla Tag mode a motion-controller
hand only touches the ground while its trigger (ZL/ZR, L2/R2) is held; otherwise it stays
12 cm above it, and on release it lifts at once and comes forward over ~1/3 s. The
trigger (and L/R, L1/R1) grabs with the whole hand (grip + trigger). Arms 1.45x longer
(more movement per swing) and a 1.3x firmer push while pressing. Harness gt.cpp: normal
mode keeps the hand at ground height on the return swing; Gorilla Tag mode lifts it to
ground + 12 cm, and the pressed stroke is 1.24 m instead of 0.73 m.

v0.8.12: "the hands don't touch the ground". Motion-controller arms had their ground 0.55
m below the head (shoulders 0.3 below), well above Gorilla Tag's floor. New arm lower
offset (default 0.35 m) lowers the shoulders and that ground together: pressed hands now
reach ~0.12 m with the head at 1.1 m (gt.cpp). Typed in Settings ([JoyCon]
ArmLowerOffset) or nudged 5 cm a press in play: PS4 D-pad down / up, left Joy-Con D-pad
down / right.

v0.8.13: "I launch up, not where I want; arms always stick out; the main trouble is the
direction I walk". (1) Arms have an elbow: upper arm 0.32 m, forearm 0.38 m (x reach x
hand gain, x1.2 in Gorilla Tag). Pointing down the upper arm hangs and the forearm follows
the controller (hands at your sides); pointing up past level (-15 to +25 degrees,
smoothstep) swings the upper arm up too, reaching out (arm.cpp: -90 deg -> 0.05 m in
front, 0 deg -> 0.66 m, +20 deg -> 0.85 m). (2) Launch: Gorilla Tag arms 1.2x (were
1.45x), no extra push, presses only 3 cm into the ground, hovers 6 cm above it (was 12),
and for 0.3 s after a press or release the hand eases down / up (down at ~2 m/s, not one
jump) - a hand slammed into the ground was bouncing you upward. (3) Direction: a planted
hand slides back opposite to where the controller points (flat), not opposite the view,
so you go the way you point and push (dir.cpp: pointing 40 deg right, the hand slides
back-left: you move forward-right); pointing nearly straight down falls back to the view.

v0.8.14: mic overlay (micoverlay.cpp): a small topmost, no-activate layered window in the
top-right corner while the controls are on (card 2: Mic overlay on/off, [VR] MicOverlay).
Mic button mutes / unmutes Windows' default capture device (IAudioEndpointVolume
SetMute; games' voice chat uses it); Ctrl+M (RegisterHotKey) does it from inside the
game. Speaker + 8-bar meter from the endpoint's peak meter (IAudioMeterInformation,
declared by hand: not in MinGW's headers), -40..0 dB, so it shows what the others hear;
it only moves while something (the game) is using the mic. Grey with a slash when no
mic is found. Checked in Wine (no audio device there: the "no mic" look only).

v0.8.15: game menu on the controllers. Checked "Tab doesn't work": Tab / Esc still set the
left hand's menu bit in the shared memory (rd.cpp reader against the real exe), so the
keyboard side is fine. But the controllers' menu buttons went to their own hand, and the
right hand's is SteamVR's system button. Now PS4 Options (either pad) and a tap of the
right Joy-Con's Home press the left hand's menu (what Tab presses; the game's menu); hold
Home 0.8 s to recentre (was a press). Left Joy-Con - and right + unchanged. menu.cpp
checks each.

v0.8.16: arms rebuilt on Gorilla Tag's own locomotion rules (Another-Axiom/GorillaLocomotion,
MIT: a touching hand sticks and the body moves by minus its motion; leaving the ground
with a fast average body speed launches). The user's drawing: controller centred = elbows
bent, hands at your sides. Tip forward / down: the hand reaches out to the ground in front
(0.10 m at centre, 0.56 m at 30 deg, 0.79 m at 60); tip up: forward and up; turn: the arm
swings (heading from the controller's right side, clear even pointing down). Trigger held:
hand onto the ground (or a wall, if pressed while reaching up) and tipping back drags it
back, behind you past centre. While down it never moves forward (that threw you
backward), and on letting go it lifts first (120 ms) then swings forward. row.cpp copies
the locomotion rules: 5 strokes 15.7 m, pointing 40 deg right goes 36 deg right, no
backward speed, upward at most 0.18 m/s.

v0.8.17: "the controller's rotation should only turn the hand; the location should come from
the tracker". Controller + webcam: the camera places the hand, the controller turns it and
gives the buttons. PS4 light bars are tracked by the webcam (Mocap::findLights: bright,
saturated green / magenta pixels on a 16 px grid, busiest cell, centroid around it; sizes
stand in for palm size, so the same depth / ground mapping as webcam hands). The light
colours changed from teal / coral to green / magenta (skin and rooms are close to coral).
lights.cpp: 20 synthetic pictures with skin, an orange shirt and a dull plant, both lights
found within 1 px, none found when no controller is in view. A light bar takes priority
over a seen hand for that side; lost for 250 ms, the controller's own arm (v0.8.16) takes
over. Joy-Cons with webcam hands get the seen hand's position the same way. In Gorilla Tag
mode the camera-placed hand stays 8 cm above the ground unless its trigger is held.
lt2.cpp checks it end to end.

## Joy-Con tracking, second try (first version built in v0.9.0)

Removed after v0.8.17 at the user's request: Joy-Con motion decoding, stored calibration,
auto-centre, inverts, laser nudges, and rotation-to-arm mapping. Joy-Cons are buttons and
sticks only until this is built. PS4 motion is unchanged. (Old code: git, 43010ab. Axes
worth keeping: left c = (-sy, sz, -sx), right c = (sy, -sz, -sx).)

Why the old way felt bad: it turned the controller's ANGLE into a hand position, so moving
your arm without turning your wrist did nothing, and turning your wrist moved the hand.

New way: measure each stroke. A motion sensor can't hold a position for long, but over one
fast swing (0.2-0.5 s) its accelerometer can measure the movement itself.
feas.py (simple model, constant tilt error): 0.5 m strokes of 0.2-0.5 s within about 1%
when the hand is momentarily still first; 4% at 1 s. Real hands will be worse, mostly from
tilt error that changes during the swing.

1. Recorder: a button that saves 30 s of raw Joy-Con data to a file, with on-screen prompts
   (hold still, push back, reach, both hands, twist only). Tune on that, not on guesses.
2. Rotation: rotates the hand only. Accelerometer trusted only when it reads about 1 g.
   Accelerometer range set to 16 g (subcommand 0x41): a 0.5 m stroke in 0.2 s peaks at 8 g.
3. Location: gravity removed, integrated twice; speed zeroed whenever the hand is still; a
   soft spring home (hands at your sides, elbows bent) that is weak during a swing.
4. Gorilla Tag: trigger held = hand planted, body moves opposite the measured stroke, and
   release speed is the measured speed. Forward swing with the trigger up can't grab.
5. Replay the recordings through row.cpp (the game's movement rules) and pass before release:
   stroke direction within 20 degrees, length within 25%, twist-only moves the hand < 5 cm,
   no backward launches.

v0.9.0 builds 1-4 (swing.h/.cpp, the Joy-Con branch in vrcontrol.cpp, the Record motion
button). Step 5 waits for a real recording; everything so far is simulated.
- SwingTracker: gravity out with the fused orientation, integrate, stop when still (70 ms
  window; 150 ms longer while moving or pushed), leftover acceleration re-learnt (1.5 s),
  speed fades (0.8 s), pushes under 0.6 m/s^2 ignored. Levelling is 10x gentler while
  moving: at full strength it turned slow pushes into tilts and lost them.
- Simulated (gen_swing.py, swing_test.cpp; arm and wrist move separately): non-stop 0.25 s
  strokes 85-108% of true length, direction off 4-8 degrees typically, 19 at worst 10%;
  single 0.3 s pushes 69-85%; slow 0.8 s pushes unreliable (4-80%); violent wrist twisting
  strays 10-22 cm (goal was 5); still hands 1-3 cm.
- End to end (vc_swing.cpp, the game's rules): 12 s of strokes went 30-34 m, within 7
  degrees of straight ahead, no backward speed, up at most 0.31 m/s.
- Copies that ignore the +-16 g command are detected from gravity.
- Hands of every controller now update every ~5 ms (were 16 ms: GetTickCount64).
- Recording file: header line, steps_ms line, then one report a line in hex: u32 LE
  microseconds, u8 side, 49 bytes.

### v0.9.1: Joy-Cons and webcam together
Webcam-only play was reported as tangled and jerky. Found and fixed:
- Dark pictures: the palm finder saw hands in 2-5% of dim test frames, now 82-88% (a hand is
  off screen for about 12%). Dark frames are stretched and averaged, and shrinking averages
  pixels instead of skipping them.
- Which hand is whose was asked of the picture every frame; a hand lost and found again came
  back as the other one. Now it's decided once and kept (assignSides). Impossible jumps are
  ignored, and the arms can't cross.
- Timing: GetTickCount64 (16 ms steps) timed the camera frames, and Sleep(4) is really about
  16 ms on Windows (Wine hid this, so v0.9.0's "every 5 ms" was wrong there). Now a
  high-resolution timer. Not measured on real Windows yet.
- Joy-Cons + webcam: the measured swing moves the hand, the webcam pulls it to its real place,
  compared with where the hand was 45 ms earlier. Sizes come from the palm (9.5 cm).
- Simulated typical error, sideways / up / forward: slow pushes 3 / 2 / 8 cm (Joy-Con alone 10 /
  3 / 17), fast strokes 4 / 3 / 6, twisting 1 / 2 / 1. Game rules, both Joy-Cons, 19 s: 59 m,
  10 degrees off the pushed direction, never backward, arms never crossed.
Tests: gen_fists.py + slot_test.cpp (tracker), cam_test.cpp (webcam and Joy-Cons), see.cpp.

### v0.10.0: "My poses", and webcam hands that reach the ground
Reported after v0.9.1: the preview tracks well, the game hands don't. Found:
- Webcam hands touched down at the stand height (0.55 m below the head) without the arm lower
  offset (0.35 m) the controllers got after "the hands don't touch the ground". By the game's
  rules with the ground there, webcam-only walking moved 0 m; now 9-12 m in 10 s (simulated).
- Without a trigger, a hand swinging forward low dragged the body back. Now a hand grabs the
  ground only while it pulls back or pushes down.
My poses (user's idea; posemap.h, posepage.cpp, gorillasim.h): hold a comfortable pose for rest,
forward, back, left, right, up, down; what the camera sees becomes a blend of them (non-negative
least squares with a small ridge, so it is smooth and unique). A gorilla shows each direction and
then you; poses the camera can't tell apart are refused with a reason; a test space runs the
game's movement rules; any pose can be redone. "Save a report" writes positions only, no pictures.
Recenter = "I'm in my rest pose now". Joy-Cons use the blend for the webcam's part.
Tests: cam_test walk / gorilla poses; mocap_fake.cpp replaces the webcam to click through the UI.
Still no recording from a real setup.

### v0.11.0: turning arms
Webcam hands were given up on by the user; the user's idea instead: controllers give only rotation,
and each hand turns round an origin. The origin is the shoulder (VrControl::setTurnArms, on by
default for Joy-Cons and PS4 pads; the older arms stay behind a button).
- Arm angle = 35 degrees below ahead when level, plus Arm turn (1.5) x the tip. The arm is 1.25 x
  the shoulder's height, so its lower part sweeps about 0.9 m of ground. Heading steers.
- Held trigger: on the ground while swinging back, lifted by itself 6 degrees into the swing
  forward. No position is measured, so nothing drifts but the heading (auto-centred as before).
- Simulated (turn_test.cpp): 37 m in 6 s, heading within 5 degrees of where both point, never
  backward, 0 m from only twisting. Raw Joy-Con reports with sensor errors (gen_swing.py turn,
  cam_test gorilla nocam with TURN=1): 200 m in 40 s, 5 degrees off.
- Tipping UP while pulling back (as in the old "strokes" data) lifts the hand: it must be tipped down.
- Test my arms: the test space without a webcam. The sim runs in VrControl at 90 steps a second;
  run by the screen's frames it showed 2.8 m where the game would give over 20.

### v0.12.0: layers on the turning arms
The user found v0.11.0 the easiest so far but short on things to do. Turning stays in charge
(turnarm.h/.cpp); each layer does one thing and has its own switch in Test my arms.
- Reach: a punch (thrust the way the controller points, while it isn't turning) stretches the arm.
- Jump: both hands slam down within 0.15 s, triggers held; height by the slam's speed.
- Climb: trigger pressed while pointing up. A wall holds a hand only while it presses in, and
  pressing pushes you off, so the hand reaches out until it touches, then barely presses. Touch in
  the real game comes from its controller buzz: the driver now passes it on (vrlink buzzes; the
  driver must be updated; not yet seen working in the real game). Without it climbing is weaker.
- Speed push: each bit of a pull counts 0.6 to 1.5 times by how fast the arm swings.
The user's checks, all in layer_test.cpp (simulated):
- Elbow always bent: 114 degrees at most when running, 130 ever (a jump's push aside).
- No braking: a hand lets go when its pull fades. Triggers held after a run: glides 2.5 m (was 0.3).
- Only the trigger holds: waving 15 s without it, 35 cm from a wall: 0.2 s of contact, moved 6 cm.
- Small moves are enough: 10 degrees either way walks at 0.6 m/s. Backward speed 0 throughout.
- Not reaching out: hands average 9-14 cm ahead. A 90 cm tunnel at 0.7-2 swings a second: no contact.
Speeds 0.4-6.6 m/s for 0.3-2.5 swings a second; climbing 3.5-4.3 m of a 4 m wall in 10 s.
Raw Joy-Con and PS4 signals: 5 slams 5 jumps, 67 m of running 0 false ones.
GorillaSim fix: as in the game, a hand that touched at any point in a frame still counts as touching.

### v0.13.0: learning from a real headset
In the game the arms of v0.12.0 were straight: the gorilla's arms are shorter than the 0.88 m
assumed. The user has a Quest 3, so instead of guessing:
- Record motion (questpage.cpp, questlog.cpp) joins a running SteamVR as a background app through
  Valve's openvr_api.dll (embedded) and saves headset and hand poses at 60 a second, with raw
  Joy-Con / PS4 reports if they're held along with the Quest controllers. Steps are read out
  (Windows speech), since the page can't be seen in the headset. 5 min 40 s; saves by itself.
- The Parallax driver has to be off meanwhile (Use my Quest / Back to Parallax).
- tools/joycon_sim/read_quest.py reads the files. Tested with openvr_fake.cpp, not a real Quest.
To measure from the recordings: rest pose, reach and elbow room, where strokes bottom out below
the head, swing speeds, release timing, climbing and tagging moves; and, from the second one,
which hand movement goes with which Joy-Con signal. Then retune turnarm.cpp and test against it.

### iPhone as a controller: first real data (2026-12-22)
One 19 s CamTrackAR recording by the user (ARKit, 60 a second; tools/joycon_sim/read_hfcs.py):
- Fast swings, 1.3-1.7 a second, up to 3.4 m/s and 600 degrees/s, 60 cm high: tracked smoothly.
- Its weak spot is just after them: the position snaps back by about 15 cm in one frame (twice),
  with smaller steps for 0.3 s, as ARKit corrects what drifted. Would have to be blended in.
- Turning arms check: a fixed point plus an arm turned by the phone explains 81-85% of the fast
  swings, 10 cm typical miss, but with a 32-39 cm arm: people swing from the elbow, not the shoulder.
  One person, one recording: confirm with the Quest recordings before retuning turnarm.cpp.
- CamTrackAR only records. ZIG SIM PRO (App Store, $3.99, last seen updated 2021) lists ARKit device
  tracking over UDP as JSON at 60 a second. Own app: buildable on GitHub's Macs, but free Apple
  signing lasts 7 days. Nothing chosen yet.
- Table test (second recording): after 5 s of fast swings the phone corrected itself by some 40 cm in
  steps. Back on the table it read 16 cm from the start, but the marker had fallen off and the spot was
  put back from memory, so only the height counts: 11 cm off, on the same table.
  Slow pushes had no jumps (not checked against the tape). So ARKit is no substitute for a VR
  controller in fast play. Turning about a fixed point missed by 12 cm on the same swings (35 cm
  arm), 5 cm once the phone's own drift is taken out: the elbow-centred turning arms look as good
  and need no phone. Next: the Quest recordings, then move the arms' origin to the elbow.

### v0.13.1: recentring one hand left the other turned
Reported: the left hand runs well, the right one's rotation differs. Capture (and a PS4 pad's own
touchpad) recentred only its own hand, while the instructions said to press just that. Any
recentre now does both. Test my arms shows where each hand points and warns if they differ by 35
degrees; the arms report has each hand's heading. Whether this was all of it: to be confirmed.

### v0.14.0: loose wrists, and sitting mode
Still reported after v0.13.1: the left arm runs well, the right one doesn't, with no drift at rest.
Reproduced with wrist_test.cpp (same code for both hands, only the right wrist looser):
- Direction was read from the controller's right side, so rolling the wrist in 30 degrees threw
  the arm 27-34 degrees sideways in each swing. Now read near level and kept through the swing: 0.
- Auto-centring counted a controller tipped past straight down as pointing behind you and turned the
  hand: 4 degrees after 10 s, 10 after 60 s. Now it only looks near level: 0.
The user's right wrist hasn't been measured, so whether this was the cause is not confirmed.
Sitting mode (user's idea: tables, cafes): each degree counts 2.7 times more, the middle of a swing
is just below level, short pokes reach, and a flick up of both wrists jumps (nothing to hit).
Simulated: 11 degrees either way runs at 4.1 m/s (standing 0.4); shaky hands held still move 0 m.

### v0.14.1: reaching all the way up
Reported: can't reach up. Straight up needed the controller tipped 83 degrees, and without the
trigger the arm kept its tucked length: 45 degrees up reached eye level, 19 cm above the head at most.
- Beyond 17 degrees up each degree counts 2.6 times, and the arm unfolds: 45 degrees up is now
  51 cm above the head, trigger or not (sitting: 35).
- A trigger pressed while pointing steeply up keeps the hand up there (a branch) instead of sending
  it 60 cm forward to find a wall; if it touches nothing, the next grab looks for a wall.
Flat-wall climbing (simulated, wobbly hands): 2.6-5.1 m on average, before 3.3-4.2: less even.
Running, jumping, tunnel, sitting: unchanged. Not simulated: hanging from a branch.

### v0.15.0: real arms, learnt from a real headset
The user recorded 345 s of Gorilla Tag with a Quest (Steam; hands tracked 98%). Measured:
- Hands rest about 30 cm below the head and 25 cm in front; pushes land 73-80 cm below, last 0.2 s, and
  go from 25 cm in front to 12 (left) or 32 cm (right) behind; hands reach 3 to 8 m/s.
- Shoulder to hand: 36-39 cm typically, 66-70 at most. The turning arms used 60 to 80: too straight.
- From the controller's turning alone a quadratic curve finds the hand within 10-13 cm (typical, on
  halves it wasn't fitted to); small neural networks and motion sensors did no better.
Real arms (realarm.h, turnarm.cpp; the default; Arms button for the older two) use that curve. A hand
holds the ground while it is low and going back, and hands over smoothly, so nothing drags.
Replaying the recording as raw sensor reports (gen_quest.py, cam_test with TURN=2) found two more bugs:
- Joy-Con and DualShock tilt came loose in hard swings (right hand 10-16 degrees off, 30-45 at worst):
  levelling needs calm moments. Now the averaged push of a second or two is taken as up: 3-4 degrees.
  This is likely the right hand the user kept reporting: it swung about twice as hard as the left.
- The climb layer grabbed in ordinary swings with the triggers held. Real arms climb only from a
  trigger pressed while pointing up.
45 s of real play, new against v0.14: left 93% against 61% (how well back-and-forth speed matches), right 89%
against 17%; typical miss 14 cm against 36 and 52. The curve saw this same recording, and it is one
person's play. Weaker than before: gentle walking (30 degree swings 1.9 m/s, before 2.8), flat walls (2-4.6 m in 10 s).
