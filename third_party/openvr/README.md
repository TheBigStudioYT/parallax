`openvr_driver.h` from Valve's OpenVR SDK (https://github.com/ValveSoftware/openvr,
`headers/openvr_driver.h`, master branch, fetched December 2026), under the BSD
3-clause license in `LICENSE`. Used to build Parallax's SteamVR driver.

`openvr_capi.h` (`headers/`) and `bin/openvr_api.dll` (`bin/win64/`) are from the same place and
under the same license. Parallax embeds the DLL to read a real headset's movements (questlog.cpp).
