# Upstream of this folder

- `*.cpp`, `*.h`, `plugin.cfg`: Visual Pinball's PinMAME plugin, `plugins/pinmame` of
  https://github.com/vpinball/vpinball, GPLv3+. Fetched 2026-11-27 at 4de1c26b8a019d8c74e8a641ea7ae295315eb504
  (VPX 10.8.1 Rev 6810), unchanged in the commit that adds this file; brought up to
  6a54969e2caa7b9ed00dc98f13fbff16e02e8214 (VPX 10.9.0 Rev 7267) on 2026-12-10: the DIP switches the script did not
  set keep the machine's value, the cheat option is applied after the configuration, the library hands over float
  audio, the settings' descriptions. `plugin.cfg` keeps its own description and names no `windows.arm64` library
  (none is built).
- `third-party/plugins/*.h`: the plugin API headers, `plugins/plugins` of 6a54969e (VPX 10.9.0 Rev 7267).
- Ours, not in upstream: `SystemScript.cpp`, `SystemScript.h`, `EmbedScripts.cmake`, `stubs/`. The plugin holds the
  tree's system scripts (`scripts/spike2/spike2.vbs`, `scripts/cgc/cgc.vbs`) and has VPX run the one a game needs in
  the table's script (`VPXPluginAPI::RunScript`, in the API since Rev 5516) when the table names its game, so a table
  made for VPMU needs no file in VPX's scripts folder. The game's system comes from the file that defines its driver
  (`spike2.c`, `cgcpf.c`), which our libpinmame call `PinmameGetGameSourceFile` gives: a library with all of PinMAME's
  games gets no script. For a table that loads the system script itself (the older start of a table's script), VPMU's
  setups put `stubs/`'s small spike2.vbs and cgc.vbs in VPX's scripts folder; they make `VPMU.SystemScripts` and call
  its `Load`, which runs the plugin's copy by RunScript, lists the table in VPX's settings folder
  (`vpmu-tables-to-update.txt`) and has VPX show a notice each time (`PushNotification`, setting
  `UpdateNotice`).
- Ours, not in upstream: the Controller's `ReadMemory32`, `ReadMemory8` and `ReadMemory` (`Controller.cpp`,
  `PinMAMEPlugin.cpp`), with which a table's script reads the running game's memory. They only read.
- Ours, not in upstream: `LibraryBeside.cpp`, `LibraryBeside.h`. The library is loaded from the folder the plugin is in
  (Windows: linked delayed), so that VPMU can be in a folder outside VPX's plugins: the `plugin.cfg` there then names
  the plugin with its full path, which VPX takes (`MsgPluginManager::ScanPluginFolder`). For the same, `GetPluginPath`
  (`common.cpp`) reads the plugin's path as Unicode.

Our changes are the commits after these. VPMU is for VPX 10.9 (10.9.0 Rev 7267) and later.
Rebuild against the headers of the VPX revision it runs in: the plugin API is a work in progress.
