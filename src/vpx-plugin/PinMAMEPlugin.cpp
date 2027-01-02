// license:GPLv3+

#include "common.h"
#include "plugins/MsgPlugin.h"
#include "plugins/LoggingPlugin.h"
#include "plugins/ScriptablePlugin.h"
#include "plugins/ControllerPlugin.h"
#include "plugins/VPXPlugin.h" // Optional: locating PinMAME files along a VPX table, adding a system script to its script

#include "Rom.h"
#include "Roms.h"
#include "Settings.h"
#include "GameSettings.h"
#include "Game.h"
#include "Games.h"
#include "ControllerSettings.h"
#include "Controller.h"
#include "SystemScript.h"
#include "LibraryBeside.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <cassert>
#include <charconv>
#include <mutex>

#include "plugins/PluginStrings.h"

namespace PinMAME
{

///////////////////////////////////////////////////////////////////////////////////////////////////
// Scriptable object definitions

#define PSC_VAR_SET_VPMU_Rom(variant, value) PSC_VAR_SET_object(Rom, variant, value)
PSC_CLASS_START(VPMU_Rom, Rom)
   PSC_PROP_R(string, Name)
   PSC_PROP_R(int32, State)
   PSC_PROP_R(string, StateDescription)
   PSC_PROP_R(int32, Length)
   PSC_PROP_R(int32, ExpLength)
   PSC_PROP_R(int32, Checksum)
   PSC_PROP_R(int32, ExpChecksum)
   PSC_PROP_R(int32, Flags)
   //PSC_FUNCTION0(void, Audit) // not yet supported (2 functions with the same name, matched by their arguments)
   PSC_FUNCTION1(void, Audit, bool)
PSC_CLASS_END()

#define PSC_VAR_SET_VPMU_Roms(variant, value) PSC_VAR_SET_object(Roms, variant, value)
PSC_CLASS_START(VPMU_Roms, Roms)
   PSC_FUNCTION1(void, Audit, bool)
   PSC_PROP_R(string, StateDescription)
   PSC_PROP_R(int32, State)
   PSC_PROP_R(bool, Available)
   PSC_PROP_R(int32, Count)
   PSC_PROP_R_ARRAY1(VPMU_Rom, Item, int32)
   PSC_PROP_R_ARRAY1(VPMU_Rom, Item, string)
PSC_CLASS_END()

#define PSC_VAR_SET_VPMU_Settings(variant, value) PSC_VAR_SET_object(Settings, variant, value)
PSC_CLASS_START(VPMU_Settings, Settings)
   PSC_PROP_RW_ARRAY1(int, Value, string)
PSC_CLASS_END()

#define PSC_VAR_SET_VPMU_GameSettings(variant, value) PSC_VAR_SET_object(GameSettings, variant, value)
PSC_CLASS_START(VPMU_GameSettings, GameSettings)
   PSC_PROP_RW_ARRAY1(int, Value, string)
PSC_CLASS_END()

#define PSC_VAR_SET_VPMU_Game(variant, value) PSC_VAR_SET_object(Game, variant, value)
PSC_CLASS_START(VPMU_Game, Game)
   PSC_PROP_R(string, Name)
   PSC_PROP_R(string, Description)
   PSC_PROP_R(string, Year)
   PSC_PROP_R(string, Manufacturer)
   PSC_PROP_R(string, CloneOf)
   PSC_PROP_R(VPMU_Roms, Roms)
   PSC_PROP_R(bool, IsSupported)
   PSC_PROP_R(VPMU_GameSettings, Settings)
PSC_CLASS_END()

PSC_CLASS_START(VPMU_Games, Games)
PSC_CLASS_END()

PSC_CLASS_START(VPMU_ControllerSettings, ControllerSettings)
PSC_CLASS_END()

PSC_ARRAY1(VPMU_ByteArray, uint8, 0)
#define PSC_VAR_SET_VPMU_ByteArray(variant, value) PSC_VAR_SET_array1(VPMU_ByteArray, variant, value)
#define PSC_VAR_VPMU_ByteArray(variant) PSC_VAR_array1(uint8_t, variant)

PSC_ARRAY1(VPMU_IntArray, int32, 0)
#define PSC_VAR_SET_VPMU_IntArray(variant, value) PSC_VAR_SET_array1(VPMU_IntArray, variant, value)

// Map a an array of struct to a 2 dimensions array of int32_t
PSC_ARRAY2(VPMU_StructArray, int32, 0, 0)
#define PSC_VAR_SET_VPMU_StructArray2(structType, fieldName1, fieldName2, variant, value) { \
      const unsigned int nDimensions = 2; \
      const std::vector<structType>& vec = (value); \
      const size_t size0 = vec.size(); \
      ScriptArray* array = static_cast<ScriptArray*>(malloc(sizeof(ScriptArray) + nDimensions * sizeof(int) + size0 * (2 * sizeof(int32_t)))); \
      array->Release = [](ScriptArray* me) { free(me); }; \
      array->lengths[0] = static_cast<unsigned int>(vec.size()); \
      array->lengths[1] = 2; \
      int32_t* pData = reinterpret_cast<int32_t*>(&array->lengths[2]); \
      for (size_t i = 0; i < size0; i++, pData += 2) { \
         pData[0] = vec[i].fieldName1; \
         pData[1] = vec[i].fieldName2; \
      } \
      (variant).vArray = array; \
   }
#define PSC_VAR_SET_VPMU_StructArray3(structType, fieldName1, fieldName2, fieldName3, variant, value) { \
      const unsigned int nDimensions = 3; \
      const std::vector<structType>& vec = (value); \
      const size_t size0 = vec.size(); \
      ScriptArray* array = static_cast<ScriptArray*>(malloc(sizeof(ScriptArray) + nDimensions * sizeof(int) + size0 * (3 * sizeof(int32_t)))); \
      array->Release = [](ScriptArray* me) { free(me); }; \
      array->lengths[0] = static_cast<unsigned int>(vec.size()); \
      array->lengths[1] = 3; \
      int32_t* pData = reinterpret_cast<int32_t*>(&array->lengths[2]); \
      for (size_t i = 0; i < size0; i++, pData += 3) { \
         pData[0] = vec[i].fieldName1; \
         pData[1] = vec[i].fieldName2; \
         pData[2] = vec[i].fieldName3; \
      } \
      (variant).vArray = array; \
   }

#define PSC_PROP_R_StructArray2(type, fieldName1, fieldName2, name) \
   members.push_back( { { #name }, { "VPMU_StructArray" }, 0, { }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_VPMU_StructArray2(type, fieldName1, fieldName2, *pRet, static_cast<_BindedClass*>(me)->Get##name()); } });

#define PSC_PROP_R_StructArray3(type, fieldName1, fieldName2, fieldName3, name) \
   members.push_back( { { #name }, { "VPMU_StructArray" }, 0, { }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_VPMU_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<_BindedClass*>(me)->Get##name()); } });
#define PSC_PROP_R_StructArray3_2(type, fieldName1, fieldName2, fieldName3, name, arg1, arg2) \
   members.push_back( { { #name }, { "VPMU_StructArray" }, 2, { { #arg1 }, { #arg2 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_VPMU_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<_BindedClass*>(me)->Get##name(PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]))); } });
#define PSC_PROP_R_StructArray3_3(type, fieldName1, fieldName2, fieldName3, name, arg1, arg2, arg3) \
   members.push_back( { { #name }, { "VPMU_StructArray"}, 3, { { #arg1 }, { #arg2 }, { #arg3 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_VPMU_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<_BindedClass*>(me)->Get##name( PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]), PSC_VAR_##arg3(pArgs[2]) )); } } );
#define PSC_PROP_R_StructArray3_4(type, fieldName1, fieldName2, fieldName3, name, arg1, arg2, arg3, arg4) \
   members.push_back( { { #name }, { "VPMU_StructArray" }, 4, { { #arg1 }, { #arg2 }, { #arg3 }, { #arg4 } }, \
      [](void* me, int, ScriptVariant* pArgs, ScriptVariant* pRet) { \
         PSC_VAR_SET_VPMU_StructArray3(type, fieldName1, fieldName2, fieldName3, *pRet, static_cast<_BindedClass*>(me)->Get##name( PSC_VAR_##arg1(pArgs[0]), PSC_VAR_##arg2(pArgs[1]), PSC_VAR_##arg3(pArgs[2]), PSC_VAR_##arg4(pArgs[3]) )); } } );


PSC_CLASS_START(VPMU_Controller, Controller)
   // Overall setup
   PSC_PROP_R(string, Version)
   PSC_PROP_RW(string, GameName)
   PSC_PROP_R(string, ROMName)
   PSC_PROP_RW(string, SplashInfoLine)
   PSC_PROP_RW(bool, HandleKeyboard)
   PSC_PROP_RW(int32, HandleMechanics)
   PSC_PROP_R(VPMU_Settings, Settings)
   PSC_PROP_RW_ARRAY1(int32, SolMask, int)
   // Run/Pause/Stop
   PSC_FUNCTION0(void, Run)
   PSC_FUNCTION1(void, Run, int32)
   PSC_FUNCTION2(void, Run, int32, int)
   PSC_PROP_W(double, TimeFence)
   PSC_PROP_R(bool, Running)
   PSC_PROP_RW(bool, Pause)
   PSC_FUNCTION0(void, Stop)
   PSC_PROP_RW(bool, Hidden)
   // Emulated machine state access
   PSC_PROP_RW_ARRAY1(bool, Switch, int)
   PSC_PROP_W_ARRAY1(int32, Mech, int)
   PSC_PROP_R_ARRAY1(int32, GetMech, int)
   PSC_PROP_R_ARRAY1(bool, Lamp, int)
   PSC_PROP_R_ARRAY1(bool, Solenoid, int)
   PSC_PROP_R_ARRAY1(int32, GIString, int)
   PSC_PROP_RW_ARRAY1(int32, Dip, int)
   PSC_PROP_R(VPMU_ByteArray, NVRAM)
   PSC_PROP_R_StructArray3(PinmameNVRAMState, nvramNo, oldStat, currStat, ChangedNVRAM);
   PSC_FUNCTION2(int32, ReadMemory32, double, int32)
   PSC_FUNCTION2(int32, ReadMemory8, double, int32)
   PSC_FUNCTION2(VPMU_ByteArray, ReadMemory, double, int)
   PSC_PROP_R_StructArray2(PinmameLampState, lampNo, state, ChangedLamps);
   PSC_PROP_R_StructArray2(PinmameGIState, giNo, state, ChangedGIStrings);
   PSC_PROP_R_StructArray2(PinmameSolenoidState, solNo, state, ChangedSolenoids);
   PSC_PROP_R_StructArray2(PinmameSoundCommand, sndNo, sndNo, NewSoundCommands); // 2nd field is unused
   PSC_PROP_R_StructArray3_2(PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int);
   PSC_PROP_R_StructArray3_3(PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int, int);
   PSC_PROP_R_StructArray3_4(PinmameLEDState, ledNo, chgSeg, state, ChangedLEDs, int, int, int, int);
   PSC_PROP_R(int, RawDmdWidth)
   PSC_PROP_R(int, RawDmdHeight)
   PSC_PROP_R(VPMU_ByteArray, RawDmdPixels)
   PSC_PROP_R(VPMU_IntArray, RawDmdColoredPixels)
   // Overall information
   PSC_PROP_R_ARRAY1(VPMU_Game, Games, string)
   // Deprecated properties
   PSC_PROP_RW(bool, DoubleSize)
   PSC_PROP_RW(bool, LockDisplay)
   PSC_PROP_RW(bool, ShowFrame)
   PSC_PROP_RW(bool, ShowDMDOnly)
   PSC_PROP_RW(bool, ShowTitle)
   PSC_PROP_RW(int, FastFrames)
   PSC_PROP_RW(bool, IgnoreRomCrc)
   PSC_PROP_RW(bool, CabinetMode)
   PSC_PROP_RW(int, SoundMode)
   PSC_FUNCTION0(void, ShowOptsDialog)
   PSC_FUNCTION1(void, ShowOptsDialog, int32)
   // Custom property to allow host to identify the object as the plugin version
   PSC_PROP_R(bool, IsPlugin)
PSC_CLASS_END()

// VPMU.SystemScripts, which the small spike2.vbs and cgc.vbs VPMU's setup leaves in VPX's scripts folder make: for a
// table that loads the system script itself, the older start of a table's script (LoadVPMALT "", "spike2.vbs", 3.61).
// Load has VPX run the plugin's own copy in the table's script, as if the file held it (see SystemScripts::Load)
class SystemScripts final
{
public:
   PSC_IMPLEMENT_REFCOUNT()
   void Load(const string& system);
};

PSC_CLASS_START(VPMU_SystemScripts, SystemScripts)
   PSC_FUNCTION1(void, Load, string)
PSC_CLASS_END()


///////////////////////////////////////////////////////////////////////////////////////////////////
// Plugin interface

static const MsgPluginAPI* msgApi = nullptr;
static ScriptablePluginAPI* scriptApi = nullptr;
static unsigned int getScriptApiMsgId = 0;
static unsigned int getVpxApiMsgId = 0;

static uint32_t endpointId;

// Sample rate PinMAME renders at: the host output rate, so that the host does not resample it again, if within the range of
// PinMAME's 'samplerate' option, else VPinMAME's 48000 default (also used if the host does not tell)
static int GetSampleRate()
{
   GetAudioOutputMsg output { .target = CTLPI_AUDIO_TARGET_BACKGLASS, .sampleRate = 0 };
   const unsigned int getAudioOutputMsgId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_AUDIO_GET_OUTPUT_MSG);
   msgApi->BroadcastMsg(endpointId, getAudioOutputMsgId, &output);
   msgApi->ReleaseMsgID(getAudioOutputMsgId);
   return (output.sampleRate >= 8000 && output.sampleRate <= 96000) ? static_cast<int>(output.sampleRate) : 48000;
}

static Controller* controller = nullptr;
static Controller* runCmdController = nullptr; // Controller created by a run command, owned by the plugin until stopped

PSC_ERROR_IMPLEMENT(scriptApi); // Implement script error

LPI_IMPLEMENT_CPP // Implement shared log support

MSGPI_FOLDER_VAL_SETTING(pinMAMEPathProp, "PinMAMEPath", "PinMAME Folder", "Folder that contains PinMAME subfolders (roms, nvram, ...)", true, "", 1024);
MSGPI_BOOL_VAL_SETTING(cheatProp, "Cheat", "Cheat Mode", "Enable the PinMAME cheat option (applied when a game starts)", true, false);
MSGPI_BOOL_VAL_SETTING(microphoneProp, "Microphone", "Microphone", "Let a game that listens to its player (Beetlejuice: say his name three times) use Windows' default microphone while it runs. What it hears stays on this computer and is not recorded (applied when a game starts)", true, true);
MSGPI_BOOL_VAL_SETTING(updateNoticeProp, "UpdateNotice", "Table Update Notice", "Show a notice each time a table that loads spike2.vbs or cgc.vbs itself starts (the older start of a table's script: it runs, but should be updated)", true, true);

void PINMAMECALLBACK OnLogMessage(PINMAME_LOG_LEVEL logLevel, const char* format, va_list args, void* const pUserData)
{
   va_list args_copy;
   va_copy(args_copy, args);
   int size = vsnprintf(nullptr, 0, format, args_copy);
   va_end(args_copy);
   if (size > 0) {
      string buffer(size + 1, '\0');
      vsnprintf(buffer.data(), size + 1, format, args);
      buffer.pop_back(); // remove null terminator
      if (buffer.starts_with("Average FPS:"s))
      {
         // Skip as the FPS does not correspond to anything here
      }
      else if (logLevel == PINMAME_LOG_LEVEL_INFO)
      {
         LOGI(buffer);
      }
      else if (logLevel == PINMAME_LOG_LEVEL_ERROR)
      {
         LOGE(buffer);
      }
   }
}


#ifdef _WIN32
///////////////////////////////////////////////////////////////////////////////////////////////////
// Visual PinMAME folders (Windows registry), used when no other PinMAME folder is defined

// A string value from the registry (expanded if needed), or an empty string if it is missing
static std::wstring ReadRegistryString(HKEY root, const wchar_t* subKey, const wchar_t* name, REGSAM view)
{
   HKEY hKey;
   if (RegOpenKeyExW(root, subKey, 0, KEY_QUERY_VALUE | view, &hKey) != ERROR_SUCCESS)
      return {};
   std::wstring value;
   DWORD size = 0;
   LSTATUS status = RegGetValueW(hKey, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, nullptr, &size);
   while (status == ERROR_SUCCESS || status == ERROR_MORE_DATA)
   {
      value.resize(size / sizeof(wchar_t) + 1);
      size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
      status = RegGetValueW(hKey, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, value.data(), &size);
      if (status == ERROR_SUCCESS)
      {
         value.resize(wcsnlen(value.c_str(), value.size()));
         break;
      }
   }
   RegCloseKey(hKey);
   return status == ERROR_SUCCESS ? value : std::wstring();
}

// Visual PinMAME's install folder: the one of the registered VPinMAME controller (any bitness), as long as its dll still exists
static std::filesystem::path GetVPinMAMEInstallPath()
{
   for (const REGSAM view : { (REGSAM)0, (REGSAM)KEY_WOW64_64KEY, (REGSAM)KEY_WOW64_32KEY })
   {
      const std::filesystem::path dllPath = ReadRegistryString(HKEY_CLASSES_ROOT, L"CLSID\\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\\InprocServer32", nullptr, view);
      if (std::error_code ec; !dllPath.empty() && std::filesystem::is_regular_file(dllPath, ec))
         return dllPath.parent_path();
   }
   return {};
}

// Visual PinMAME's folder settings (each one may list several folders separated by ';'), indexed by PINMAME_FILE_TYPE,
// empty if not set. Visual PinMAME writes all of them on its first run, defaulting to subfolders of its install folder
static std::array<std::filesystem::path, PINMAME_FILE_TYPE_HIGHSCORE + 1> GetVPinMAMEFolders()
{
   static constexpr const wchar_t* names[] = { L"rompath", L"nvram_directory", L"samplepath", L"cfg_directory", L"hiscore_directory" };
   std::array<std::filesystem::path, PINMAME_FILE_TYPE_HIGHSCORE + 1> folders;
   for (size_t i = 0; i < folders.size(); i++)
      folders[i] = ReadRegistryString(HKEY_CURRENT_USER, L"Software\\Freeware\\Visual PinMame\\globals", names[i], 0);
   return folders;
}
#endif


///////////////////////////////////////////////////////////////////////////////////////////////////
// Overall game messages

static bool libraryLoaded = false; // VPMU's library, from beside this plugin (LibraryBeside.h)
static string updateNotice; // the notice for the table being played, shown when its game starts (SystemScripts::Load)

static void OnControllerGameStart(Controller*)
{
   assert(controller->GetRunning());

   // Here VPX shows it on its playfield: Run comes from the table's script, once the table is loaded
   if (!updateNotice.empty())
   {
      VPXPluginAPI* vpxApi = nullptr;
      msgApi->BroadcastMsg(endpointId, getVpxApiMsgId, &vpxApi);
      if (vpxApi != nullptr)
         vpxApi->PushNotification(updateNotice.c_str(), 10000);
      updateNotice.clear();
   }
}

static void OnControllerGameEnd(Controller*)
{
}

// The table's script gets the system script its game needs (spike2.vbs, cgc.vbs) when it names the game, once per
// controller: VPX runs it in the table's script (RunScript) before the naming returns, so the script's next line has
// it. So a table needs no file in VPX's scripts folder: it makes VPMU's controller and names its game.
static Controller* systemScriptController = nullptr; // the controller whose table got its system script
static bool inRunCmd = false; // a run command names a game to the controller: not the table's script
static string tableLoadedScript; // the system script the table being played loaded itself (SystemScripts::Load), "" if none

// The table being played (UTF-8), "" outside of play
static string TablePath(VPXPluginAPI* vpxApi)
{
   VPXTableInfo info {};
   vpxApi->GetTableInfo(&info);
   return PluginStrings::PathToUTF8(PluginStrings::PathFromNative(info.path));
}

// VPX's settings folder's list of the tables to update (TablesToUpdateFile), empty if VPX does not tell its folder
static std::filesystem::path TablesToUpdateList(VPXPluginAPI* vpxApi)
{
   VPXInfo info {};
   vpxApi->GetVpxInfo(&info);
   const std::filesystem::path folder = PluginStrings::PathFromNative(info.prefPath);
   return folder.empty() ? std::filesystem::path() : folder / TablesToUpdateFile;
}

static void OnControllerGameNamed(Controller* named)
{
   if (inRunCmd || named == systemScriptController)
      return;
   systemScriptController = named;
   const char* const sourceFile = PinmameGetGameSourceFile(named->GetROMName().c_str());
   const string system = SystemScriptFor(sourceFile ? sourceFile : "");
   if (system.empty())
      return;
   // A table that loaded it through VPMU.SystemScripts has it already
   if (!tableLoadedScript.empty())
      return;
   const string script = SystemScriptContribution(system);
   if (script.empty())
   {
      LOGE(std::format("{} needs the {} system script, and this plugin was built without it", named->GetROMName(), system));
      return;
   }
   VPXPluginAPI* vpxApi = nullptr;
   msgApi->BroadcastMsg(endpointId, getVpxApiMsgId, &vpxApi);
   if (vpxApi == nullptr)
      return;
   // Updated, if it was on the list of the tables to update
   if (const std::filesystem::path list = TablesToUpdateList(vpxApi); !list.empty())
      NoteTableToUpdate(list, TablePath(vpxApi), "");
   LOGI(std::format("Offering the table's script the {} system script ({}, built in) for {}: a table that loaded a system script itself keeps its own",
      system, SystemScriptFile(system), named->GetROMName()));
   vpxApi->RunScript(script.c_str());
}

static void OnControllerDestroyed(Controller* destroyed)
{
   if (runCmdController == destroyed)
      runCmdController = nullptr;
   if (systemScriptController == destroyed)
      systemScriptController = nullptr;
   controller = nullptr;
}

// A table that loads spike2.vbs or cgc.vbs itself reads the small file VPMU's setup leaves in VPX's scripts folder: it
// makes this object and loads the system script it names. VPX runs the plugin's copy in the table's script (RunScript)
// before Load returns, turning the CreateObject("...") calls in it into its plugins' objects as it does for a script
// file it reads, so the table runs as with the whole file. The table goes on VPX's settings folder's list of the tables
// to update (TablesToUpdateFile), and VPX shows a notice when its game starts, each time (setting UpdateNotice). Before any controller: controller.vbs's LoadVPMALT loads the system script, then makes the controller
void SystemScripts::Load(const string& name)
{
   string system = name;
   std::transform(system.begin(), system.end(), system.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   const string file = SystemScriptFile(system);
   const string script = SystemScriptText(system);
   if (script.empty())
   {
      const string error = std::format("VPMU.SystemScripts: this VPMU plugin has no {}.vbs", name);
      LOGE(error);
      PSC_FAIL("%s", error.c_str());
      return;
   }
   if (!tableLoadedScript.empty())
   {
      // VBScript would stop on the second one ("Name redefined")
      LOGE(std::format("VPMU.SystemScripts: the table loads {} after {}: only the first is run", file, tableLoadedScript));
      return;
   }
   VPXPluginAPI* vpxApi = nullptr;
   msgApi->BroadcastMsg(endpointId, getVpxApiMsgId, &vpxApi);
   if (vpxApi == nullptr)
   {
      const string error = "VPMU.SystemScripts: VPX gives no plugin API (VPMU needs VPX 10.9 or newer)"s;
      LOGE(error);
      PSC_FAIL("%s", error.c_str());
      return;
   }
   tableLoadedScript = file;
   const string table = TablePath(vpxApi);
   LOGI(std::format("{} loads {} itself, the older start of a table's script: running the plugin's {} in its script. The table "
      "runs as before; its script should be updated: after loading controller.vbs, Set Controller = CreateObject(\"VPMU.Controller\") "
      ": Controller.GameName = cGameName", table.empty() ? "The table"s : table, file, file));
   if (const std::filesystem::path list = TablesToUpdateList(vpxApi); list.empty() || table.empty())
      LOGE("VPMU.SystemScripts: VPX does not tell its settings folder or the table's path: the table is not put on VPMU's list of the tables to update"s);
   else if (!NoteTableToUpdate(list, table, file))
      LOGE("VPMU.SystemScripts: could not write " + PluginStrings::PathToUTF8(list));
   if (updateNoticeProp_Val)
      updateNotice = "VPMU: This table's script is out of date for this version of VPMU. Game will continue to run, but support will "
         "eventually stop. Please have the table's author make necessary updates to the script."s;
   vpxApi->RunScript(script.c_str());
}

// The table's play ends: the next table (or this one, edited) starts over
static unsigned int onGameEndMsgId = 0;
static void MSGPIAPI OnVpxGameEnd(unsigned int, void*, void*)
{
   tableLoadedScript.clear();
   updateNotice.clear();
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// Controller run/stop commands (controller plugin API)

static unsigned int runCmdMsgId = 0;
static unsigned int runStopMsgId = 0;

static void ReleaseRunCmdController()
{
   // Destroying the controller stops it, and OnControllerDestroyed clears runCmdController and controller
   if (runCmdController != nullptr)
      runCmdController->Release();
}

static void MSGPIAPI OnControllerRunCmd(unsigned int msgId, void* context, void* msgData)
{
   RunCmdMsg* const msg = static_cast<RunCmdMsg*>(msgData);
   if (msg == nullptr)
      return;
   if (controller != nullptr && controller->GetRunning())
   {
      // Running controllers discard run commands until a stop command has been processed
      msg->status = CTLPI_RUN_STATUS_RUNNING;
   }
   else
   {
      if (controller == nullptr)
         runCmdController = static_cast<Controller*>(VPMU_Controller_SCD->CreateObject());
      inRunCmd = true;
      controller->SetGameName(msg->gameId);
      inRunCmd = false;
      if (controller->GetROMName().empty())
         msg->status = CTLPI_RUN_STATUS_UNKNOWN_GAME;
      else
      {
         controller->Run();
         msg->status = controller->GetRunning() ? CTLPI_RUN_STATUS_OK : CTLPI_RUN_STATUS_ERROR;
      }
      if (msg->status != CTLPI_RUN_STATUS_OK)
         ReleaseRunCmdController();
   }
}

static void MSGPIAPI OnControllerRunStop(unsigned int msgId, void* context, void* msgData)
{
   if (runCmdController != nullptr)
      ReleaseRunCmdController();
   else if (controller != nullptr)
      controller->Stop();
}
}


///////////////////////////////////////////////////////////////////////////////////////////////////
// Plugin lifecycle

using namespace PinMAME;

MSGPI_EXPORT void MSGPIAPI VPMUPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   controller = nullptr;
   runCmdController = nullptr;
   systemScriptController = nullptr;
   inRunCmd = false;
   tableLoadedScript.clear();
   updateNotice.clear();
   endpointId = sessionId;
   msgApi = api;

   // Optional VPX API
   getVpxApiMsgId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);

   // Request and setup shared login API
   LPISetup(endpointId, msgApi);

   string why;
   libraryLoaded = LoadLibraryBeside(why);
   if (!libraryLoaded)
   {
      LOGE(why);
      return;
   }

   msgApi->RegisterSetting(endpointId, &pinMAMEPathProp);
   msgApi->RegisterSetting(endpointId, &cheatProp);
   msgApi->RegisterSetting(endpointId, &microphoneProp);
   msgApi->RegisterSetting(endpointId, &updateNoticeProp);

   // Contribute our API to the script engine
   getScriptApiMsgId = msgApi->GetMsgID(SCRIPTPI_NAMESPACE, SCRIPTPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getScriptApiMsgId, &scriptApi);
   auto regLambda = [](ScriptClassDef* scd) { scriptApi->RegisterScriptClass(scd); };
   auto arrayLambda = [](ScriptArrayDef* sad) { scriptApi->RegisterScriptArrayType(sad); };
   RegisterVPMU_Rom(regLambda);
   RegisterVPMU_Roms(regLambda);
   RegisterVPMU_Game(regLambda);
   RegisterVPMU_Games(regLambda);
   RegisterVPMU_Settings(regLambda);
   RegisterVPMU_GameSettings(regLambda);
   RegisterVPMU_Controller(regLambda);
   RegisterVPMU_ControllerSettings(regLambda);
   RegisterVPMU_SystemScripts(regLambda);
   RegisterVPMU_ByteArray(arrayLambda);
   RegisterVPMU_IntArray(arrayLambda);
   RegisterVPMU_StructArray(arrayLambda);
   VPMU_Controller_SCD->CreateObject = []()
   {
      // A controller started by a run command (e.g. from the ResURI picker) gives way to the one requested by the script
      ReleaseRunCmdController();
      assert(controller == nullptr); // We do not support having multiple instance running concurrently

      PinmameConfig config = {
         PINMAME_AUDIO_FORMAT_FLOAT, // Unclipped and undithered
         GetSampleRate(),
         "",
         NULL, // State update => prefer update on request
         NULL, // Display available => prefer state block
         NULL, // Display updated => prefer update on request
         NULL, //
         NULL, //
         NULL, // Mech available
         NULL, // Mech updated
         NULL, // Solenoid updated => prefer update on request
         NULL, // Console updated => TODO implement (for Stern SAM)
         NULL, // Is key pressed => TODO implement ?
         &OnLogMessage,
         NULL, // Sound command callback - libpinmame broadcasts via message API directly
      };

      // Define pinmame directory (for ROM, NVRAM, ... eventually using VPX API if available)
      // and the folders holding optional machine data (memory maps, game definitions)
      std::filesystem::path pinmamePath;
      std::filesystem::path memmapPath;
      std::filesystem::path gamedefPath;
      VPXPluginAPI* vpxApi = nullptr;
      msgApi->BroadcastMsg(endpointId, getVpxApiMsgId, &vpxApi);

      // Prioritize a pinmame folder along the table
      if (vpxApi != nullptr)
      {
         VPXTableInfo tableInfo {};
         vpxApi->GetTableInfo(&tableInfo);
         const std::filesystem::path tablePath = PluginStrings::PathFromNative(tableInfo.path);
         if (!tablePath.empty())
         {
            pinmamePath = find_case_insensitive_directory_path(tablePath.parent_path() / "pinmame"sv / "roms"sv);
            if (!pinmamePath.empty())
               pinmamePath = pinmamePath.parent_path();
            memmapPath = find_case_insensitive_directory_path(tablePath.parent_path() / "pinmame"sv / "memmaps"sv);
            gamedefPath = find_case_insensitive_directory_path(tablePath.parent_path() / "pinmame"sv / "gamedefs"sv);
         }
      }

      // Defaults to the user defined folder from the plugin settings
      const std::filesystem::path settingsPath = PluginStrings::PathFromUTF8OrNative(pinMAMEPathProp_Get());
      if (pinmamePath.empty())
         pinmamePath = settingsPath;
      if (!settingsPath.empty())
      {
         if (memmapPath.empty())
            memmapPath = find_case_insensitive_directory_path(settingsPath / "memmaps"sv);
         if (gamedefPath.empty())
            gamedefPath = find_case_insensitive_directory_path(settingsPath / "gamedefs"sv);
      }

      // Defaults to the data shipped along the plugin
      if (const std::filesystem::path pluginPath = GetPluginPath(); !pluginPath.empty())
      {
         if (memmapPath.empty())
            memmapPath = find_case_insensitive_directory_path(pluginPath / "memmaps"sv);
         if (gamedefPath.empty())
            gamedefPath = find_case_insensitive_directory_path(pluginPath / "gamedefs"sv);
      }

      // Custom platforms defaults
      #if (defined(__APPLE__) && ((defined(TARGET_OS_IOS) && TARGET_OS_IOS) || (defined(TARGET_OS_TV) && TARGET_OS_TV))) || defined(__ANDROID__)
      if (pinmamePath.empty() && vpxApi != nullptr)
      {
         VPXInfo vpxInfo {};
         vpxApi->GetVpxInfo(&vpxInfo);
         if (const std::filesystem::path prefPath = PluginStrings::PathFromNative(vpxInfo.prefPath); !prefPath.empty())
            pinmamePath = find_case_insensitive_directory_path(prefPath / "pinmame"sv);
      }
      #elif defined(__APPLE__) || defined(__linux__)
      if (const std::filesystem::path homePath = PluginStrings::PathFromNative(getenv("HOME")); pinmamePath.empty() && !homePath.empty())
         pinmamePath = homePath / ".pinmame"sv;
      #elif defined(_WIN32)
      // Visual PinMAME's folders: its install folder (also holding VPMAlias.txt) and its own folder settings on top
      std::array<std::filesystem::path, PINMAME_FILE_TYPE_HIGHSCORE + 1> vpmFolders;
      if (pinmamePath.empty())
      {
         vpmFolders = GetVPinMAMEFolders();
         pinmamePath = GetVPinMAMEInstallPath();
         if (pinmamePath.empty() && !vpmFolders[PINMAME_FILE_TYPE_ROMS].empty())
         {
            // Not installed (anymore): use the folder holding the first ROM folder
            const std::wstring& romFolders = vpmFolders[PINMAME_FILE_TYPE_ROMS].native();
            const std::filesystem::path romPath = std::filesystem::path(romFolders.substr(0, romFolders.find(L';'))).lexically_normal();
            pinmamePath = (romPath.has_filename() ? romPath : romPath.parent_path()).parent_path();
         }
         if (!pinmamePath.empty())
            LOGI("Using Visual PinMAME folders from " + PluginStrings::PathToUTF8(pinmamePath));
      }
      #endif

      // FIXME implement a last resort or just ask the user to define its path setup in the settings ?
      if (pinmamePath.empty())
         LOGE("PinMAME path is not defined."s);
      else
         strncpy_s(const_cast<char*>(config.vpmPath), PINMAME_MAX_PATH, PluginStrings::PathToNative(pinmamePath / ""sv).c_str());

      Controller* pController = new Controller(msgApi, endpointId, config, memmapPath, gamedefPath);

      #ifdef _WIN32
      // Apply Visual PinMAME's folder settings over the subfolders of pinmamePath. libpinmame keeps them for later
      // controllers, so the ones applied for a previous controller are removed again if this one doesn't use them
      static std::array<bool, PINMAME_FILE_TYPE_HIGHSCORE + 1> vpmFolderApplied {};
      for (size_t i = 0; i < vpmFolders.size(); i++)
      {
         if (vpmFolders[i].empty() && !vpmFolderApplied[i])
            continue;
         PinmameSetPath(static_cast<PINMAME_FILE_TYPE>(i), PluginStrings::PathToNative(vpmFolders[i]).c_str());
         vpmFolderApplied[i] = !vpmFolders[i].empty();
      }
      #endif

      pController->SetOnDestroyHandler(OnControllerDestroyed);
      pController->SetOnGameStartHandler(OnControllerGameStart);
      pController->SetOnGameEndHandler(OnControllerGameEnd);
      pController->SetOnGameNamedHandler(OnControllerGameNamed);
      pController->SetCheat(cheatProp_Val);
      PinmameSetMicrophone(microphoneProp_Val);
      controller = pController;

      return static_cast<void*>(pController);
   };
   VPMU_SystemScripts_SCD->CreateObject = []() { return static_cast<void*>(new SystemScripts()); };
   scriptApi->SubmitTypeLibrary(endpointId);
   scriptApi->SetCOMObjectOverride("VPMU.Controller", VPMU_Controller_SCD);
   scriptApi->SetCOMObjectOverride("VPMU.SystemScripts", VPMU_SystemScripts_SCD);

   // A table's play ends (VPX)
   onGameEndMsgId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END);
   msgApi->SubscribeMsg(endpointId, onGameEndMsgId, OnVpxGameEnd, nullptr);

   // Support controller run/stop commands (e.g. ResURI builder UI starting a game to expose its states)
   runCmdMsgId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_RUN_CMD);
   runStopMsgId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_RUN_STOP);
   msgApi->SubscribeMsg(endpointId, runCmdMsgId, OnControllerRunCmd, nullptr);
   msgApi->SubscribeMsg(endpointId, runStopMsgId, OnControllerRunStop, nullptr);

   PinmameSetMsgAPI(const_cast<MsgPluginAPI*>(msgApi), endpointId);
}

MSGPI_EXPORT void MSGPIAPI VPMUPluginUnload()
{
   if (!libraryLoaded) // then VPMUPluginLoad went no further
   {
      msgApi->ReleaseMsgID(getVpxApiMsgId);
      msgApi = nullptr;
      return;
   }
   ReleaseRunCmdController();
   if (controller)
   {
      int nRemainingRef = 0;
      while (controller)
      {
         controller->Release();
         nRemainingRef++;
      }
      LOGE(std::format("PinMAME Controller was not destroyed before unloading the plugin ({} remaining references)", nRemainingRef));
   }

   scriptApi->SetCOMObjectOverride("VPMU.Controller", nullptr);
   scriptApi->SetCOMObjectOverride("VPMU.SystemScripts", nullptr);
   auto regLambda = [](ScriptClassDef* scd) { scriptApi->UnregisterScriptClass(scd); };
   auto arrayLambda = [](ScriptArrayDef* sad) { scriptApi->UnregisterScriptArrayType(sad); };
   UnregisterVPMU_Rom(regLambda);
   UnregisterVPMU_Roms(regLambda);
   UnregisterVPMU_Game(regLambda);
   UnregisterVPMU_Games(regLambda);
   UnregisterVPMU_Settings(regLambda);
   UnregisterVPMU_GameSettings(regLambda);
   UnregisterVPMU_Controller(regLambda);
   UnregisterVPMU_ControllerSettings(regLambda);
   UnregisterVPMU_SystemScripts(regLambda);
   UnregisterVPMU_ByteArray(arrayLambda);
   UnregisterVPMU_IntArray(arrayLambda);
   UnregisterVPMU_StructArray(arrayLambda);

   msgApi->UnsubscribeMsg(runCmdMsgId, OnControllerRunCmd, nullptr);
   msgApi->UnsubscribeMsg(runStopMsgId, OnControllerRunStop, nullptr);
   msgApi->UnsubscribeMsg(onGameEndMsgId, OnVpxGameEnd, nullptr);
   msgApi->ReleaseMsgID(onGameEndMsgId);
   msgApi->ReleaseMsgID(runCmdMsgId);
   msgApi->ReleaseMsgID(runStopMsgId);
   msgApi->ReleaseMsgID(getVpxApiMsgId);
   msgApi->ReleaseMsgID(getScriptApiMsgId);
   PinmameSetMsgAPI(nullptr, 0);
   msgApi = nullptr;
   UnloadLibraryBeside();
   libraryLoaded = false;
}
