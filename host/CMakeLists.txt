if(NOT WIN32)
  message(FATAL_ERROR "parallax-host is Windows-only. Build on Windows or use cmake/mingw-w64.cmake.")
endif()

# WIN32 = a windowed app with no console window.
add_executable(parallax-host WIN32
  src/main.cpp
  src/launcher.cpp
  src/library.cpp
)
target_compile_definitions(parallax-host PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(parallax-host PRIVATE d2d1 dwrite comdlg32 shell32 ole32)

if(MINGW)
  # -municode for wWinMain; -static bundles the C++ runtime so no extra DLLs are needed.
  target_link_options(parallax-host PRIVATE -municode -static)
endif()
