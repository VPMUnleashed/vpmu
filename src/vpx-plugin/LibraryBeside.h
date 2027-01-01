// license:GPLv3+

#pragma once

#include <string>

// VPMU's library (vpmu64.dll) is the one in this plugin's folder. VPX gives Windows the folder of the plugin.cfg it
// found as the place for a plugin's libraries; VPMU's setup can put VPMU in any folder the user picks, and then that
// plugin.cfg, in VPX's plugins folder, names this plugin in the other one with its full path. So on Windows the library
// is linked delayed, and loaded from beside this plugin. Linux and macOS look there by themselves (the plugin's rpath).
namespace PinMAME
{

// Before the first call to the library; false if it does not load, and why
bool LoadLibraryBeside(std::string& why);

// After the last one: VPX takes the plugin out after each table, and the library goes with it
void UnloadLibraryBeside();

}
