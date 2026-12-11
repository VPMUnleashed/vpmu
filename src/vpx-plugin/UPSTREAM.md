# Upstream of this folder

- `*.cpp`, `*.h`, `plugin.cfg`: Visual Pinball's PinMAME plugin, `plugins/pinmame` of
  https://github.com/vpinball/vpinball, GPLv3+. Fetched 2026-11-27 at 4de1c26b8a019d8c74e8a641ea7ae295315eb504
  (VPX 10.8.1 Rev 6810), unchanged in the commit that adds this file; brought up to
  6a54969e2caa7b9ed00dc98f13fbff16e02e8214 (VPX 10.9.0 Rev 7267) on 2026-12-10: the DIP switches the script did not
  set keep the machine's value, the cheat option is applied after the configuration, the library hands over float
  audio, the settings' descriptions. `plugin.cfg` keeps its own description and names no `windows.arm64` library
  (none is built).
- `third-party/plugins/*.h`: the plugin API headers, `plugins/plugins` of 6a54969e (VPX 10.9.0 Rev 7267).

Our changes are the commits after these. The plugin uses nothing VPX 10.9 added to the API (`MediaPlugin.h`,
`VPXPluginAPI::UpdateTextureFromFrame`), so it runs in VPX 10.8.1 Rev 6810 and later.
Rebuild against the headers of the VPX revision it runs in: the plugin API is a work in progress.
