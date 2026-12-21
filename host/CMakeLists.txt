if(NOT WIN32)
  message(FATAL_ERROR "parallax-host is Windows-only. Build on Windows or use cmake/mingw-w64.cmake.")
endif()

# WIN32 = a windowed app with no console window.
add_executable(parallax-host WIN32
  src/main.cpp
  src/launcher.cpp
  src/library.cpp
  src/quest.cpp
  src/proc.cpp
  src/zipread.cpp
  src/apkinfo.cpp
  src/android.cpp
  src/scene.cpp
  src/resources.rc
)
target_compile_definitions(parallax-host PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(parallax-host PRIVATE d3d11 dxgi d2d1 dwrite windowscodecs comdlg32 shell32 ole32 uuid urlmon wininet bcrypt)

# Rebuild when the baked room changes.
file(GLOB ROOM_ASSETS ${CMAKE_SOURCE_DIR}/assets/room/*)
set_source_files_properties(src/resources.rc PROPERTIES OBJECT_DEPENDS "${ROOM_ASSETS}")

if(MINGW)
  # -municode for wWinMain; -static bundles the C++ runtime so no extra DLLs are needed.
  target_link_options(parallax-host PRIVATE -municode -static $<$<CONFIG:Release>:-s>)
endif()
