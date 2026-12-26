# Joy-Con motion simulator and end-to-end test

Used to fix and check Joy-Con motion (v0.8.6). Nothing here ships in the app.

- `gen4.py side layout start seconds out.bin truth.csv [seed]` - a realistic session as
  0x30 reports: arm swings about the shoulder (with their linear acceleration), fast
  Gorilla Tag strokes, twist, tremor, a drifting gyro offset, scale error, noise, and a
  slightly-off factory calibration (`out.bin.cal`). Layout `A` = the documented axes.
  Env: `SCALE`, `NOBIAS`, `CALERR`; `ideal` as the 8th argument = a perfect Joy-Con.
- `stats.py log.csv` - errors, and how often the VR hand moves the same way as the Joy-Con.
- `render.py` - the side-by-side video (before / now).

Build the tests with mingw like the host (see the commands in PLAN.md's history) and run
them under Wine; the scripts have the paths of the machine they were written on.

PS4 controllers (v0.8.7): `gen_ds4.py side x start seconds out.bin truth.csv [seed]` writes
Bluetooth 0x11 reports at 250 Hz (2% lost) and a 0x05 calibration report (`out.bin.cal`);
`psim.cpp` and `vc_ps4.cpp` are the PS4 versions of the old Joy-Con tests (removed with the Joy-Con tracking; see git history before v0.9).

`feas.py`: can a Joy-Con's accelerometer measure one stroke? (the idea behind the new
tracking in PLAN.md). `nomove.cpp`: Joy-Cons give buttons and sticks but no motion.

Joy-Con swings (v0.9.0): `gen_swing.py` makes sessions where the arm moves and the wrist
turns separately; `swing_test.cpp` compares each stroke with the truth; `vc_swing.cpp` plays
them through `VrControl` and a copy of the game's movement rules in real time.

Webcam (v0.9.1): `gen_fists.py` makes videos of two moving fists for `slot_test.cpp` (are the
hands found, and never mixed up?) and `see.cpp`; `cam_test.cpp` feeds a pretend webcam and
Joy-Cons through `VrControl`, also playing by the game's rules (`gtag_rules.h`).

`mocap_fake.cpp` replaces `host/src/mocap.cpp` in a test build of the app: a pretend person, told
what to do by `C:\\pose.txt`, for clicking through the My poses page.

Turning arms (v0.11.0): `turn_test.cpp` feeds rotations only; `gen_swing.py turn` makes raw reports for
`cam_test gorilla nocam`. The older tests turn these arms off unless `TURN` is set. `joycon_fake.cpp`
replaces `host/src/joycon.cpp` in a test build of the app (`C:\\pads.txt`: 0 = level, 1 = running).

Arm layers (v0.12.0): `layer_test.cpp` checks `turnarm.cpp` by the game's rules on any system, in a
second; with a folder it writes scenes for `layer_video.py`. `gen_swing.py climb|punch|slam` makes raw
reports for `cam_test gorilla nocam` (`TEST=run|climb|tag`; `DS4=prefix` plays PS4 reports instead).

Headset recordings (v0.13.0): `read_quest.py` reads them; `openvr_fake.cpp` is a pretend Quest in place
of `openvr_api.dll` (`C:\\quest.txt`: 0 = no SteamVR, 1 = headset on, 2 = taken off).

Loose wrists (v0.14.0): `wrist_test.cpp` runs with one wrist that rolls and tips past straight down
(`wrist_test.exe seconds case`).

Real arms (v0.15.0): `quest_fit/realfit.py` (run in its folder, with the headset recording as
`recording.txt`; needs numpy) writes `host/src/realarm_data.h` and `play.csv`. `replay_test.cpp` plays that
by the game's rules; `gen_quest.py` turns it into raw Joy-Con and DualShock reports for `cam_test gorilla
nocam` (`TURN=2` real arms, `LAYERS` 1 reach + 2 jump + 4 climb + 8 power). Recordings stay out of the repository.
