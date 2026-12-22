# Joy-Con motion simulator and end-to-end test

Used to fix and check Joy-Con motion (v0.8.6). Nothing here ships in the app.

- `gen4.py side layout start seconds out.bin truth.csv [seed]` - a realistic session as
  0x30 reports: arm swings about the shoulder (with their linear acceleration), fast
  Gorilla Tag strokes, twist, tremor, a drifting gyro offset, scale error, noise, and a
  slightly-off factory calibration (`out.bin.cal`). Layout `A` = the documented axes.
  Env: `SCALE`, `NOBIAS`, `CALERR`; `ideal` as the 8th argument = a perfect Joy-Con.
- `jsim.cpp` - fast check: reports -> `JoyCons` -> the same recentre / auto-centre steps
  as `VrControl`; prints direction error against the truth.
- `vc.cpp` - end to end, in real time: two Joy-Cons -> `JoyCons` -> `VrControl` -> the
  shared memory the SteamVR driver reads; logs VR hands against the truth.
- `stats.py log.csv` - errors, and how often the VR hand moves the same way as the Joy-Con.
- `render.py` - the side-by-side video (before / now).

Build the tests with mingw like the host (see the commands in PLAN.md's history) and run
them under Wine; the scripts have the paths of the machine they were written on.

PS4 controllers (v0.8.7): `gen_ds4.py side x start seconds out.bin truth.csv [seed]` writes
Bluetooth 0x11 reports at 250 Hz (2% lost) and a 0x05 calibration report (`out.bin.cal`);
`psim.cpp` and `vc_ps4.cpp` are the PS4 versions of `jsim.cpp` and `vc.cpp`.
