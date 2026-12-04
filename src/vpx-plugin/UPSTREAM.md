# Upstream of this folder

- `*.cpp`, `*.h`, `plugin.cfg`: Visual Pinball's PinMAME plugin, `plugins/pinmame` of
  https://github.com/vpinball/vpinball at 4de1c26b8a019d8c74e8a641ea7ae295315eb504 (VPX 10.8.1 Rev 6810), GPLv3+.
- `third-party/plugins/*.h`: the plugin API headers, `plugins/plugins` of the same commit.

Fetched 2026-11-27 unchanged in the commit that adds this file; our changes are the commits after it.
Rebuild against the headers of the VPX revision it runs in: the plugin API is a work in progress.
