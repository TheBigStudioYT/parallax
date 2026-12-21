# Parallax Virtual Headset: a SteamVR driver DLL. The launcher embeds it and installs
# it into %USERPROFILE%\Parallax\vr-driver\parallax when the person turns it on.
add_library(driver_parallax SHARED src/driver.cpp)
target_include_directories(driver_parallax PRIVATE ${CMAKE_SOURCE_DIR}/third_party/openvr src)
target_link_libraries(driver_parallax PRIVATE dxgi)
target_compile_definitions(driver_parallax PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
set_target_properties(driver_parallax PROPERTIES PREFIX "" OUTPUT_NAME driver_parallax
  RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/vrdriver LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/vrdriver)
if(MINGW)
  # No extra DLLs next to the driver.
  target_link_options(driver_parallax PRIVATE -static -static-libgcc -static-libstdc++ $<$<CONFIG:Release>:-s>)
endif()
