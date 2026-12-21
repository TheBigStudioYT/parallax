# Parallax

Run standalone Quest apps on a Windows PC (working name). See [PLAN.md](PLAN.md).

**Download:** get `parallax-host.exe` from the [latest release](https://github.com/TheBigStudioYT/parallax/releases/latest). Right now it opens the launcher: an app library for your APKs and a settings page. Running apps isn't built yet.

![Parallax launcher](docs/images/launcher-library.png)

Your APKs are kept in `%USERPROFILE%\Parallax\Apps` and settings in `%USERPROFILE%\Parallax\settings.ini`.

## Build on Windows

Needs [Visual Studio 2022](https://visualstudio.microsoft.com/) with the "Desktop development with C++" workload (it includes CMake).
From a "Developer Command Prompt for VS 2022":

    cmake -S . -B build
    cmake --build build --config Release

The program is at `build\host\Release\parallax-host.exe`.

## Cross-compile from Linux

    cmake -S . -B build-windows -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
    cmake --build build-windows
