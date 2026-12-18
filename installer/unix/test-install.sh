#!/bin/sh
# Tests install.sh on Linux against scratch VPX folders (a scratch HOME each), and its macOS paths through
# VPMU_TEST_OS=macos: install, upgrade over a hand-installed and a setup-installed older VPMU, uninstall and the
# restore of what was there before, and the refusals; the app, its menu entry, the hash list and the kept package
# the app repairs from; the settings files VPX is started with (--vpx-ini). Nothing outside <work> is touched.
#
#   sh test-install.sh <new linux-x64 package> <old linux-x64 package> <new macos-arm64 package> <work folder> [<app>
#      [<test app>]]
#
# The packages are unpacked VPMU packages; install.sh is taken from beside this script, not from them. <app> is the
# Linux app as built (vpmu): it goes into the new package, and its checks, repair and ini fix are tested against
# the setup's; without it a stand-in script is installed and those checks are skipped. <test app> is the app built
# with -DVPMU_UPDATE_TEST=ON: its update is tested, from a release in a folder that holds the new package.
set -eu
[ $# -ge 4 ] && [ $# -le 6 ] || { sed -n '2,14p' "$0"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
NEW=$(cd "$1" && pwd)
OLD=$(cd "$2" && pwd)
MAC=$(cd "$3" && pwd)
W=$4
APP=''
if [ $# -ge 5 ]; then APP=$(cd "$(dirname "$5")" && pwd)/${5##*/}; fi
TESTAPP=''
if [ $# -eq 6 ]; then TESTAPP=$(cd "$(dirname "$6")" && pwd)/${6##*/}; fi
if [ -d "$W" ] && [ -n "$(ls -A "$W")" ] && [ ! -f "$W/.vpmu-setup-test" ]; then
	echo "$W is not empty and was not made by this script" >&2
	exit 2
fi
rm -rf "$W"
mkdir -p "$W"
W=$(cd "$W" && pwd)
echo 'Made by test-install.sh; emptied at its next run.' >"$W/.vpmu-setup-test"

PASS=0
FAIL=0
check() { # case, what, command...
	_c=$1 _w=$2
	shift 2
	if "$@" >/dev/null 2>&1; then PASS=$((PASS + 1)); echo "ok   [$_c] $_w"; else FAIL=$((FAIL + 1)); echo "FAIL [$_c] $_w"; fi
}
tree() { (cd "$1" 2>/dev/null && find . -type f -exec sha256sum {} + | sort) || true; }
same_tree() { [ "$(tree "$1")" = "$(tree "$2")" ]; }
has_files_of() { # every file of $1 is in $2, the same
	for _f in "$1"/*; do [ -f "$_f" ] && { cmp -s "$_f" "$2/${_f##*/}" || return 1; }; done
	return 0
}
same() { cmp -s "$1" "$2"; }
absent() { [ ! -e "$1" ]; }
fails() { ! "$@"; }
# the hash list lists a package's plugin files and scripts, each with its hash
sums_of() { (cd "$1" && sha256sum plugins/vpmu/* scripts/spike2.vbs scripts/cgc.vbs) | sort; }
same_sums() { [ "$(sums_of "$1")" = "$(sort "$2")" ]; }
has_line() { grep -qxF "$2" "$1"; } # file, the whole line
kept_is() { # the setup's kept package: the package's plugin folder and scripts, and this install.sh
	same_tree "$2/plugins/vpmu" "$1/plugins/vpmu" && same "$2/scripts/spike2.vbs" "$1/scripts/spike2.vbs" &&
		same "$2/scripts/cgc.vbs" "$1/scripts/cgc.vbs" && same "$HERE/install.sh" "$1/install.sh"
}

# A package with this install.sh in it (the release packages before the installer have none) and, in the new ones,
# the app (the Linux app given, else a stand-in; a stand-in VPMU.app for macOS)
with_installer() { # src dst
	cp -r "$1" "$2"
	cp "$HERE/install.sh" "$2/install.sh"
}
with_installer "$NEW" "$W/pkg-new"
if [ -n "$APP" ]; then cp "$APP" "$W/pkg-new/vpmu"; else printf '#!/bin/sh\necho "VPMU stand-in"\n' >"$W/pkg-new/vpmu"; fi
chmod 755 "$W/pkg-new/vpmu"
with_installer "$OLD" "$W/pkg-old"
with_installer "$MAC" "$W/pkg-mac"
mkdir -p "$W/pkg-mac/VPMU.app/Contents/MacOS"
printf '<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>io.github.vpmunleashed.vpmu</string></dict></plist>\n' \
	>"$W/pkg-mac/VPMU.app/Contents/Info.plist"
printf '#!/bin/sh\necho "VPMU stand-in"\n' >"$W/pkg-mac/VPMU.app/Contents/MacOS/VPMU"

# The app's "Turn VPMU on" on a copy of an ini: the same bytes as the setup made, and the same copy kept first
app_fix_same() { # ini before, ini the setup made
	_d=$W/$C/app-fix
	rm -rf "$_d"
	mkdir -p "$_d"
	cp "$1" "$_d/VPinballX.ini"
	HOME=$W/$C/home XDG_DATA_HOME= "$APP" --fix enable --vpx-user "$_d" || return 1
	cmp -s "$2" "$_d/VPinballX.ini" && cmp -s "$1" "$_d"/VPinballX.ini.before-vpmu-*
}
app_report_has() { # HOME, app, a line's start
	HOME=$1 XDG_DATA_HOME= "$2" --report | awk -v s="$3" 'index($0, s) == 1 { f = 1 } END { exit !f }'
}

# VPinballX.ini as VPX writes it (UTF-8), with non-ASCII text; $1: the [Plugin.VPMU] lines ('-' for none),
# $2: VPX's PinMAME folder, $3: line end (crlf or lf)
ini_text() {
	{
		printf '[Version]\nVPinball = 10.9.0.7267\n\n[Plugin.PinMAME]\n; Enable: Enable PinMAME plugin [Default: 1]\n'
		printf 'Enable = \nCheat = \nPinMAMEPath = %s\n\n[Plugin.B2S]\nEnable = 1\nScoreViewPath = /srv/tables/Café\n\n' "$2"
		if [ "$1" != - ]; then printf '[Plugin.VPMU]\n%s\n\n' "$1" | tr '|' '\n'; fi
		printf '[Standalone]\nName = テスト\n'
	} | if [ "${3:-crlf}" = lf ]; then cat; else sed 's/$/\r/'; fi
}

# A scratch HOME with VPX's user folder 10.9 (and an older 10.8, which must not be picked)
new_home() { # case name, ini text file
	_h=$W/$1/home
	_u=$_h/.local/share/VPinballX/10.9
	mkdir -p "$_u" "$_h/.local/share/VPinballX/10.8"
	cp "$2" "$_u/VPinballX.ini"
	cp "$2" "$_h/.local/share/VPinballX/10.8/VPinballX.ini"
	printf '%s\n' "$_h"
}
run() { # HOME, args... (as a user would: sh install.sh)
	_home=$1
	shift
	HOME=$_home XDG_DATA_HOME= sh "$@"
}

PM=/srv/pinmame-ü

# 1. Fresh install, then uninstall from the copy the setup keeps
C=fresh
ini_text - "$PM" >"$W/ini0"
H=$(new_home $C "$W/ini0")
U=$H/.local/share/VPinballX/10.9
check $C 'install exit 0' run "$H" "$W/pkg-new/install.sh" --yes
check $C 'plugin files in 10.9/plugins/vpmu (not 10.8)' has_files_of "$NEW/plugins/vpmu" "$U/plugins/vpmu"
check $C '10.8 untouched' absent "$H/.local/share/VPinballX/10.8/plugins"
check $C 'spike2.vbs' same "$NEW/scripts/spike2.vbs" "$U/scripts/spike2.vbs"
check $C 'cgc.vbs' same "$NEW/scripts/cgc.vbs" "$U/scripts/cgc.vbs"
{ cat "$W/ini0"; printf '\r\n[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = %s\r\n' "$PM"; } >"$W/ini1"
check $C 'VPinballX.ini: the two keys added, byte for byte' same "$W/ini1" "$U/VPinballX.ini"
check $C 'a copy of VPinballX.ini kept' sh -c "cmp -s '$W/ini0' $U/VPinballX.ini.before-vpmu-*"
S=$U/vpmu-setup
D=$H/.local/share/applications/vpmu.desktop
check $C 'the app in vpmu-setup, runnable' sh -c "cmp -s '$W/pkg-new/vpmu' '$S/vpmu' && [ -x '$S/vpmu' ]"
check $C 'its menu entry runs it' has_line "$D" "Exec=\"$S/vpmu\""
check $C 'installed.txt names the app and the entry' sh -c "grep -qxF 'app=$S/vpmu' '$S/installed.txt' && grep -qxF 'desktop=$D' '$S/installed.txt'"
check $C 'files.sha256: each plugin file and script with its hash' same_sums "$W/pkg-new" "$S/files.sha256"
check $C 'the kept package: plugin, scripts, install.sh' kept_is "$S/package" "$NEW"
check $C 'no app in the kept package' absent "$S/package/vpmu"
if [ -n "$APP" ]; then
	check $C 'app --report: the files as installed' app_report_has "$H" "$S/vpmu" '[ok] files:'
	check $C 'app --report: VPMU turned on' app_report_has "$H" "$S/vpmu" '[ok] enable:'
	check $C 'the app'\''s "Turn VPMU on": the same bytes as the setup' app_fix_same "$W/ini0" "$W/ini1"
fi
# a plugin file damaged: the app's check finds it, its repair (the kept install.sh) puts it back
printf 'x' >>"$U/plugins/vpmu/plugin-vpmu.so"
cp "$U/VPinballX.ini" "$W/ini2"
if [ -n "$APP" ]; then
	check $C 'app --report: a damaged file found, Repair offered' app_report_has "$H" "$S/vpmu" '[problem] files: VPMU'\''s files: plugins/vpmu/plugin-vpmu.so is not the one'
	check $C 'app --fix repair exit 0' sh -c "HOME='$H' XDG_DATA_HOME= '$S/vpmu' --fix repair"
	check $C 'app --report after the repair: files as installed' app_report_has "$H" "$S/vpmu" '[ok] files:'
else
	check $C 'repair from the kept package exit 0' run "$H" "$S/package/install.sh" --yes --vpx-user "$U"
fi
check $C 'repaired: the plugin file as the package has it' same "$NEW/plugins/vpmu/plugin-vpmu.so" "$U/plugins/vpmu/plugin-vpmu.so"
check $C 'repair: the kept package as it was' kept_is "$S/package" "$NEW"
check $C 'repair: the app and its entry kept' sh -c "cmp -s '$W/pkg-new/vpmu' '$S/vpmu' && grep -qxF 'app=$S/vpmu' '$S/installed.txt' && [ -f '$D' ]"
check $C 'repair: VPinballX.ini unchanged' same "$W/ini2" "$U/VPinballX.ini"
check $C 'uninstall exit 0' run "$H" "$U/vpmu-setup/install.sh" --uninstall
check $C 'plugin folder removed' absent "$U/plugins/vpmu"
check $C 'scripts removed' absent "$U/scripts/spike2.vbs"
check $C 'setup state removed (the app, the hash list, the kept package)' absent "$U/vpmu-setup"
check $C 'menu entry removed' absent "$D"
check $C 'VPinballX.ini left as it is' same "$W/ini1" "$U/VPinballX.ini"
check $C 'a second uninstall refused' sh -c "! HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --uninstall"
check $C '--help' run "$H" "$W/pkg-new/install.sh" --help

# 2. Over VPMU 1.2.1 installed by hand, with a memory map the user added; uninstall puts it back exactly
C=by-hand-user
ini_text 'Enable = 0|Cheat = 0|PinMAMEPath = /my/pinmame' "$PM" >"$W/ini0"
H=$(new_home $C "$W/ini0")
U=$H/.local/share/VPinballX/10.9
mkdir -p "$U/plugins" "$U/scripts"
cp -r "$OLD/plugins/vpmu" "$U/plugins/vpmu"
mkdir "$U/plugins/vpmu/memmaps"
echo '{"mine": true}' >"$U/plugins/vpmu/memmaps/index.json"
for s in spike2.vbs cgc.vbs; do { cat "$OLD/scripts/$s"; echo "' installed by hand"; } >"$U/scripts/$s"; done
cp -r "$U/plugins/vpmu" "$W/$C/before-plugin"
cp -r "$U/scripts" "$W/$C/before-scripts"
check $C 'install exit 0' run "$H" "$W/pkg-new/install.sh" --yes
check $C 'new plugin files' has_files_of "$NEW/plugins/vpmu" "$U/plugins/vpmu"
check $C 'the user''s memmaps kept' same "$W/$C/before-plugin/memmaps/index.json" "$U/plugins/vpmu/memmaps/index.json"
check $C 'new spike2.vbs' same "$NEW/scripts/spike2.vbs" "$U/scripts/spike2.vbs"
check $C 'old plugin kept' has_files_of "$OLD/plugins/vpmu" "$U/vpmu-setup/backup/before-setup/plugin"
sed 's/^Enable = 0\r$/Enable = 1\r/' "$W/ini0" >"$W/ini1"
check $C 'VPinballX.ini: Enable 0 -> 1 only, byte for byte' same "$W/ini1" "$U/VPinballX.ini"
if [ -n "$APP" ]; then check $C 'the app'\''s "Turn VPMU on": the same bytes as the setup' app_fix_same "$W/ini0" "$W/ini1"; fi
check $C 'uninstall exit 0' run "$H" "$W/pkg-new/install.sh" --uninstall
check $C 'plugin folder exactly as before' same_tree "$W/$C/before-plugin" "$U/plugins/vpmu"
check $C 'scripts exactly as before' same_tree "$W/$C/before-scripts" "$U/scripts"

# 3. VPMU 1.2.1 by hand in VPX's PROGRAM folder (VPX loads it first) and Spike2.vbs there (any case): updated where
#    they are, put back there. An LF-only ini, [Plugin.VPMU] without Enable
C=by-hand-program-folder
ini_text 'Cheat = 0' "$PM" lf >"$W/ini0"
H=$(new_home $C "$W/ini0")
U=$H/.local/share/VPinballX/10.9
A=$W/$C/VPinballX_BGFX-10.9.0-linux-x64
mkdir -p "$A/plugins" "$A/scripts"
: >"$A/VPinballX_BGFX"
cp -r "$OLD/plugins/vpmu" "$A/plugins/vpmu"
{ cat "$OLD/scripts/spike2.vbs"; echo "' installed by hand"; } >"$A/scripts/Spike2.vbs"
cp -r "$A" "$W/$C/before-app"
check $C 'install exit 0' run "$H" "$W/pkg-new/install.sh" --yes --vpx-app "$A"
check $C 'new plugin in the program folder' has_files_of "$NEW/plugins/vpmu" "$A/plugins/vpmu"
check $C 'no second copy in the user folder' absent "$U/plugins/vpmu"
check $C 'Spike2.vbs updated where it is' same "$NEW/scripts/spike2.vbs" "$A/scripts/Spike2.vbs"
check $C 'cgc.vbs in the user folder' same "$NEW/scripts/cgc.vbs" "$U/scripts/cgc.vbs"
sed 's/^Cheat = 0$/Cheat = 0\
Enable = 1\
PinMAMEPath = \/srv\/pinmame-ü/' "$W/ini0" >"$W/ini1"
check $C 'VPinballX.ini (LF): keys added after Cheat, byte for byte' same "$W/ini1" "$U/VPinballX.ini"
if [ -n "$APP" ]; then check $C 'the app'\''s "Turn VPMU on": the same bytes as the setup' app_fix_same "$W/ini0" "$W/ini1"; fi
check $C 'installed.txt names VPX'\''s folder' has_line "$U/vpmu-setup/installed.txt" "vpx=$A"
check $C 'uninstall exit 0' run "$H" "$W/pkg-new/install.sh" --uninstall
check $C 'program folder exactly as before' same_tree "$W/$C/before-app" "$A"
check $C 'user cgc.vbs removed' absent "$U/scripts/cgc.vbs"

# 4. Upgrade from an older setup-installed VPMU, then uninstall: nothing to put back
C=setup-upgrade
ini_text - '' >"$W/ini0"
H=$(new_home $C "$W/ini0")
U=$H/.local/share/VPinballX/10.9
check $C 'old install exit 0' run "$H" "$W/pkg-old/install.sh" --yes
check $C 'old plugin files' has_files_of "$OLD/plugins/vpmu" "$U/plugins/vpmu"
cp "$U/VPinballX.ini" "$W/ini1"
check $C 'new install exit 0' run "$H" "$W/pkg-new/install.sh" --yes
check $C 'new plugin files' has_files_of "$NEW/plugins/vpmu" "$U/plugins/vpmu"
check $C 'the app added by the upgrade' same "$W/pkg-new/vpmu" "$U/vpmu-setup/vpmu"
check $C 'no backup of the older setup''s files' absent "$U/vpmu-setup/backup/before-setup/plugin"
check $C 'VPinballX.ini unchanged by the upgrade' same "$W/ini1" "$U/VPinballX.ini"
check $C 'one copy of VPinballX.ini' sh -c "[ \$(ls $U/VPinballX.ini.before-vpmu-* | wc -l) -eq 1 ]"
check $C 'uninstall exit 0' run "$H" "$W/pkg-new/install.sh" --uninstall
check $C 'plugin folder removed' absent "$U/plugins/vpmu"
check $C 'scripts removed' absent "$U/scripts/spike2.vbs"

# 5. VPX never started: refused, nothing made (VPX makes its folder and brings over older settings itself)
C=vpx-never-started
H=$W/$C/home
mkdir -p "$H"
check $C 'install refused' sh -c "! HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --yes"
check $C 'no VPinballX folder made' absent "$H/.local/share/VPinballX"

# 6. VPX running: refused, nothing changed
C=vpx-running
ini_text - "$PM" >"$W/ini0"
H=$(new_home $C "$W/ini0")
cp "$(command -v sleep)" "$W/$C/VPinballX_BGFX"
"$W/$C/VPinballX_BGFX" 60 &
P=$!
check $C 'install refused' sh -c "! HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --yes"
kill "$P" 2>/dev/null || true
wait "$P" 2>/dev/null || true
check $C 'nothing installed, ini as it was' sh -c "[ ! -e '$H/.local/share/VPinballX/10.9/plugins' ] && cmp -s '$W/ini0' '$H/.local/share/VPinballX/10.9/VPinballX.ini'"

# 7. A package for another system: refused
C=wrong-arch
H=$(new_home $C "$W/ini0")
check $C 'x64 package on aarch64 refused' sh -c "! VPMU_TEST_ARCH=aarch64 HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --yes"
check $C 'nothing installed' absent "$H/.local/share/VPinballX/10.9/plugins"

# 8. macOS paths (~/Library/Application Support, a space in it): by hand, install, uninstall puts it back
C=macos
ini_text - "$PM" >"$W/ini0"
H=$W/$C/home
U="$H/Library/Application Support/VPinballX/10.9"
mkdir -p "$U/plugins"
cp "$W/ini0" "$U/VPinballX.ini"
cp -r "$MAC/plugins/vpmu" "$U/plugins/vpmu"
sed -i 's/^version = .*/version = "1.2.1"/' "$U/plugins/vpmu/plugin.cfg"
echo 'old' >>"$U/plugins/vpmu/libvpmu.dylib"
cp -r "$U/plugins/vpmu" "$W/$C/before-plugin"
check $C 'install exit 0' sh -c "VPMU_TEST_OS=macos VPMU_TEST_ARCH=arm64 HOME='$H' sh '$W/pkg-mac/install.sh' --yes"
check $C 'new plugin files' has_files_of "$MAC/plugins/vpmu" "$U/plugins/vpmu"
check $C 'scripts' same "$MAC/scripts/cgc.vbs" "$U/scripts/cgc.vbs"
{ cat "$W/ini0"; printf '\r\n[Plugin.VPMU]\r\nEnable = 1\r\nPinMAMEPath = %s\r\n' "$PM"; } >"$W/ini1"
check $C 'VPinballX.ini, byte for byte' same "$W/ini1" "$U/VPinballX.ini"
check $C 'VPMU.app in ~/Applications' same_tree "$W/pkg-mac/VPMU.app" "$H/Applications/VPMU.app"
check $C 'installed.txt names VPMU.app, no menu entry' sh -c "grep -qxF 'app=$H/Applications/VPMU.app' '$U/vpmu-setup/installed.txt' && grep -qx 'desktop=' '$U/vpmu-setup/installed.txt'"
check $C 'files.sha256 (shasum on a Mac, sha256sum here)' same_sums "$W/pkg-mac" "$U/vpmu-setup/files.sha256"
check $C 'the kept package' kept_is "$U/vpmu-setup/package" "$MAC"
check $C 'uninstall exit 0' sh -c "VPMU_TEST_OS=macos VPMU_TEST_ARCH=arm64 HOME='$H' sh '$U/vpmu-setup/install.sh' --uninstall"
check $C 'plugin folder exactly as before' same_tree "$W/$C/before-plugin" "$U/plugins/vpmu"
check $C 'scripts removed' absent "$U/scripts/cgc.vbs"
check $C 'VPMU.app removed' absent "$H/Applications/VPMU.app"
check $C 'arm64 package on an Intel Mac refused' sh -c "! VPMU_TEST_OS=macos VPMU_TEST_ARCH=x86_64 HOME='$H' sh '$W/pkg-mac/install.sh' --yes"
check $C 'nothing installed' same_tree "$W/$C/before-plugin" "$U/plugins/vpmu"

# 9. An update while the app runs (a program in use is replaced by renaming, never written over), and another
#    program's vpmu.desktop left as it is
C=app-running
ini_text - "$PM" >"$W/ini0"
H=$(new_home $C "$W/ini0")
U=$H/.local/share/VPinballX/10.9
D=$H/.local/share/applications/vpmu.desktop
mkdir -p "${D%/*}"
printf '[Desktop Entry]\nType=Application\nName=Another vpmu\nExec=/opt/another/vpmu\n' >"$D"
cp "$D" "$W/$C/desktop0"
for v in 1 2; do
	cp -r "$W/pkg-new" "$W/$C/pkg-$v"
	{ cat "$(command -v sleep)"; echo "v$v"; } >"$W/$C/pkg-$v/vpmu" # a program that runs: sleep, told apart by its end
	chmod 755 "$W/$C/pkg-$v/vpmu"
done
check $C 'install exit 0' run "$H" "$W/$C/pkg-1/install.sh" --yes
check $C 'another program'\''s vpmu.desktop left as it is' same "$W/$C/desktop0" "$D"
check $C 'installed.txt names no menu entry' has_line "$U/vpmu-setup/installed.txt" 'desktop='
"$U/vpmu-setup/vpmu" 60 &
P=$!
sleep 1
check $C 'update while the app runs exit 0' run "$H" "$W/$C/pkg-2/install.sh" --yes
check $C 'the app updated' same "$W/$C/pkg-2/vpmu" "$U/vpmu-setup/vpmu"
check $C 'the running app untouched' kill -0 "$P"
kill "$P" 2>/dev/null || true
wait "$P" 2>/dev/null || true
check $C 'no leftover copies' sh -c "! ls -a '$U/vpmu-setup' '$U/plugins/vpmu' | grep -q vpmu-new"
check $C 'uninstall exit 0' run "$H" "$U/vpmu-setup/install.sh" --uninstall
check $C 'another program'\''s vpmu.desktop still there' same "$W/$C/desktop0" "$D"

# 10. The app's update, by a test build of the app: a release in a folder stands in for GitHub's, with the new
#     package as its file for Linux. A file whose SHA-256 is not the one SHA256SUMS.txt lists is refused and nothing
#     runs; the listed one is unpacked and its install.sh updates the older install, for the same VPX
if [ -n "$TESTAPP" ]; then
	C=app-update
	ini_text - '' >"$W/ini0"
	H=$(new_home $C "$W/ini0")
	U=$H/.local/share/VPinballX/10.9
	check $C 'old install exit 0' run "$H" "$W/pkg-old/install.sh" --yes
	TAG=v9.9.9
	case $(uname -m) in aarch64 | arm64) SYS=linux-aarch64 ;; *) SYS=linux-x64 ;; esac
	NAME=VPMU-$TAG-$SYS.tar.gz
	R=$W/$C/release
	T=$W/$C/tmp
	mkdir -p "$R" "$T" "$W/$C/unpacked"
	cp -r "$W/pkg-new" "$W/$C/unpacked/VPMU-$TAG-$SYS"
	tar -czf "$R/$NAME" -C "$W/$C/unpacked" "VPMU-$TAG-$SYS"
	B=https://github.com/VPMUnleashed/vpmu/releases/download/$TAG
	printf '{"tag_name":"%s","assets":[{"name":"%s","size":%s,"browser_download_url":"%s/%s"},{"name":"SHA256SUMS.txt","size":200,"browser_download_url":"%s/SHA256SUMS.txt"}]}' \
		"$TAG" "$NAME" "$(wc -c <"$R/$NAME" | tr -d ' ')" "$B" "$NAME" "$B" >"$R/release.json"
	update() { # the scratch VPX named: never this computer's own
		HOME=$H XDG_DATA_HOME= XDG_CONFIG_HOME= TMPDIR=$T VPMU_UPDATE_FROM=$R VPMU_SETTINGS=$W/$C/settings.ini \
			"$TESTAPP" --update --vpx-user "$U"
	}
	printf '%064d  %s\n' 0 "$NAME" >"$R/SHA256SUMS.txt"
	check $C 'a file whose SHA-256 is not the listed one is refused' fails update
	check $C 'and removed' absent "$T/VPMU-update/$NAME"
	check $C 'still the old plugin' has_files_of "$OLD/plugins/vpmu" "$U/plugins/vpmu"
	(cd "$R" && sha256sum "$NAME") >"$R/SHA256SUMS.txt"
	check $C 'the listed file: unpacked, its install.sh run, exit 0' update
	check $C 'the updated plugin files' has_files_of "$NEW/plugins/vpmu" "$U/plugins/vpmu"
	check $C 'the app installed' same "$W/pkg-new/vpmu" "$U/vpmu-setup/vpmu"
	check $C 'for the same VPX: its user folder' kept_is "$U/vpmu-setup/package" "$NEW"
	check $C 'uninstall exit 0' run "$H" "$U/vpmu-setup/install.sh" --uninstall
	check $C 'plugin folder removed' absent "$U/plugins/vpmu"
fi

# 11. The settings files VPX is started with (--vpx-ini: a front-end's or a launcher's -ini <file>): VPMU is turned on
#     in the ones there, VPX's own is left as it is, and they become the app's choice (its other settings kept)
C=ini-named
ini_text - "$PM" >"$W/ini-own"
ini_text 'Enable = 0' '' >"$W/ini-cab"
ini_text 'Enable = 1' '' >"$W/ini-cab-on"
H=$(new_home $C "$W/ini-own")
U=$H/.local/share/VPinballX/10.9
CAB="$W/$C/cab files/cabinet é.ini"
mkdir -p "$W/$C/cab files"
cp "$W/ini-cab" "$CAB"
K=$W/$C/settings.ini
printf 'vpx-app=/x\nvpx-ini-1=/old.ini\n' >"$K"
export VPMU_SETTINGS="$K"
check $C 'install exit 0' sh -c "HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --yes --vpx-ini '$CAB' --vpx-ini '$W/$C/not there.ini' >'$W/$C/out.txt'"
check $C 'VPMU turned on in the file named' same "$W/ini-cab-on" "$CAB"
check $C "VPX's own left as it is" same "$W/ini-own" "$U/VPinballX.ini"
check $C 'a copy of the file kept, as it was' sh -c "cmp -s '$W/ini-cab' '$CAB'.before-vpmu-*"
check $C 'the plan names it, and the file not there' sh -c "grep -qF 'Settings:  $CAB' '$W/$C/out.txt' && grep -qF 'not there, so left out' '$W/$C/out.txt'"
check $C 'the state lists it' has_line "$U/vpmu-setup/installed.txt" "ini-1=$CAB"
check $C "the app's choice: it, its other settings kept" sh -c "grep -qxF 'vpx-ini-1=$CAB' '$K' && grep -qxF 'vpx-app=/x' '$K' && ! grep -q 'old.ini' '$K'"
rm -f "$K"
check $C '--ini-from-app (the app repairs): exit 0' run "$H" "$W/pkg-new/install.sh" --yes --vpx-ini "$CAB" --ini-from-app
check $C "and the app's settings are not written" absent "$K"
check $C 'uninstall exit 0' run "$H" "$U/vpmu-setup/install.sh" --uninstall
check $C 'plugin folder removed' absent "$U/plugins/vpmu"
unset VPMU_SETTINGS

# 12. None of the files named is there: refused, nothing changed
C=ini-none
H=$(new_home $C "$W/ini-own")
U=$H/.local/share/VPinballX/10.9
check $C 'install refused, saying so' sh -c "! HOME='$H' XDG_DATA_HOME= sh '$W/pkg-new/install.sh' --yes --vpx-ini '$W/$C/not there.ini' 2>'$W/$C/err.txt' && grep -q 'is started with is not there' '$W/$C/err.txt'"
check $C "nothing installed, VPX's own as it was" sh -c "[ ! -e '$U/plugins' ] && cmp -s '$W/ini-own' '$U/VPinballX.ini'"

echo
echo "$((PASS + FAIL)) checks, $FAIL failed"
[ "$FAIL" -eq 0 ]
