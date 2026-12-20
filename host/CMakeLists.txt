add_executable(parallax-host src/main.cpp)

if(MINGW)
  # Bundle the C++ runtime so the .exe runs on Windows without extra DLLs.
  target_link_options(parallax-host PRIVATE -static)
endif()
