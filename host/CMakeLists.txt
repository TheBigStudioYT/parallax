if(NOT WIN32)
  message(FATAL_ERROR "parallax-host is Windows-only. Build on Windows or use cmake/mingw-w64.cmake.")
endif()

# WIN32 = a windowed app with no console window.
add_executable(parallax-host WIN32
  src/main.cpp
  src/launcher.cpp
  src/joydialog.cpp
    src/quickstart.cpp
    src/micoverlay.cpp
    src/swing.cpp
    src/posemap.cpp
    src/turnarm.cpp
    src/realarm.cpp
    src/questlog.cpp
    src/questpage.cpp
    src/posepage.cpp
  src/library.cpp
  src/quest.cpp
  src/proc.cpp
  src/zipread.cpp
  src/apkinfo.cpp
  src/android.cpp
  src/scene.cpp
  src/vrsetup.cpp
  src/vrcontrol.cpp
  src/mocap.cpp
  src/joycon.cpp
  src/resources.rc
  ${CMAKE_CURRENT_BINARY_DIR}/vrdriver.rc
)
target_include_directories(parallax-host PRIVATE src ${CMAKE_SOURCE_DIR}/vrdriver/src ${CMAKE_SOURCE_DIR}/third_party/onnxruntime ${CMAKE_SOURCE_DIR}/third_party/openvr)

# Embed the SteamVR driver (built first) so Parallax stays a single exe.
set(VR_DRIVER_DLL ${CMAKE_BINARY_DIR}/vrdriver/driver_parallax.dll)
set(VR_DRIVER_DIR ${CMAKE_SOURCE_DIR}/vrdriver/parallax)
configure_file(src/vrdriver.rc.in ${CMAKE_CURRENT_BINARY_DIR}/vrdriver.rc @ONLY)
add_dependencies(parallax-host driver_parallax)
target_include_directories(parallax-host PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/vrdriver.rc PROPERTIES
  OBJECT_DEPENDS "${VR_DRIVER_DLL};${VR_DRIVER_DIR}/driver.vrdrivermanifest;${VR_DRIVER_DIR}/resources/settings/default.vrsettings")
target_compile_definitions(parallax-host PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(parallax-host PRIVATE d3d11 dxgi d2d1 dwrite windowscodecs comdlg32 shell32 ole32 uuid urlmon wininet bcrypt hid mfplat mfreadwrite mfuuid mf strmiids setupapi bthprops)

# Rebuild when the baked room changes.
file(GLOB ROOM_ASSETS ${CMAKE_SOURCE_DIR}/assets/room/* ${CMAKE_SOURCE_DIR}/assets/mocap/*)
set_source_files_properties(src/resources.rc PROPERTIES OBJECT_DEPENDS "${ROOM_ASSETS}")

if(MINGW)
  # -municode for wWinMain; -static bundles the C++ runtime so no extra DLLs are needed.
  target_link_options(parallax-host PRIVATE -municode -static $<$<CONFIG:Release>:-s>)
endif()
