# Parallax

Run standalone Quest apps on a Windows PC (working name). See [PLAN.md](PLAN.md).

**Download:** get `parallax-host.exe` from the [latest release](https://github.com/TheBigStudioYT/parallax/releases/latest). Right now it opens the launcher: an app library for your APKs, a Store page with links to the official stores, and a settings page, over a 3D sunset room. Running apps isn't built yet.

![Parallax launcher](docs/images/launcher-library.png)

Your APKs are kept in `%USERPROFILE%\Parallax\Apps` and settings in `%USERPROFILE%\Parallax\settings.ini`.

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
