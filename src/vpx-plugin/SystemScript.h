// license:GPLv3+

#pragma once

#include <filesystem>
#include <string>

namespace PinMAME {

// The system script a game's table needs from VPMU (spike2.vbs for Spike 2, cgc.vbs for Chicago Gaming's Pulp
// Fiction), by the file that defines the game's driver (PinmameGetGameSourceFile, as "spike2.c"). "" for every
// other game: they have their system scripts in VPX (WPC.VBS, S11.VBS, ...), as the Chicago Gaming WPC remakes,
// Pedretti's games and a library with all of PinMAME's games.
std::string SystemScriptFor(const std::string& sourceFile);

// The file name the plugin holds the system's script under (as spike2.vbs), "" if the plugin was built without it
std::string SystemScriptFile(const std::string& system);

// The script the plugin has VPX run (RunScript) when the table names its game: the system's script, built into the
// plugin, then the rest of controller.vbs's LoadVPMALT (the table's options, B2S.Server beside VPMU for the backglass
// and DOF), keeping the controller the table made. A table that loaded a system script itself (LoadVPMALT "",
// "spike2.vbs", ...) already has VPX's core.vbs, and is then left as it is. "" if the plugin has no script for it.
std::string SystemScriptContribution(const std::string& system);

// The system's script as the plugin holds it, "" if it was built without it. A table that loads the system script
// itself (the older start of a table's script) reads the small spike2.vbs or cgc.vbs VPMU's setup leaves in VPX's
// scripts folder, which has the plugin load it (VPMU.SystemScripts.Load): VPX runs this text in the table's script
// (RunScript), turning the CreateObject("...") calls in it into its plugins' objects, as for a script file it reads
std::string SystemScriptText(const std::string& system);

// VPX's settings folder's list of the tables to update: the tables VPMU ran that load
// spike2.vbs or cgc.vbs themselves. A line per table: the script it loads, a tab, the table's path (UTF-8); lines
// starting with '#' are notes. No file when there is none
constexpr const char* TablesToUpdateFile = "vpmu-tables-to-update.txt";

// Puts a table (its UTF-8 path) on that list with the system script it loads itself (file, as "spike2.vbs"), or takes
// it off (file "": it makes VPMU's controller and names its game now). Writes the list only when that changes it;
// false if it could not be written
bool NoteTableToUpdate(const std::filesystem::path& list, const std::string& table, const std::string& file);

}
