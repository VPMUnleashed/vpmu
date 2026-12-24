#!/bin/sh
# VPMU's installer for Linux and macOS. It puts the VPX plugin and the system scripts where Visual Pinball X loads
# them, turns the plugin on in VPinballX.ini (or in each settings file VPX is started with, --vpx-ini), and keeps
# whatever VPMU was there before, so that --uninstall puts it
# back. It also installs the VPMU app (Linux: vpmu and an entry in your applications menu; macOS: VPMU.app in
# ~/Applications) and keeps the plugin and scripts, with a list of their hashes, for the app's checks and repairs.
# No administrator rights. installer/README.md has the rules it follows.
#
#   ./install.sh               install (or update) VPMU from this package
#   ./install.sh --uninstall   remove it, and put back what was there before the first install
#
# Options: --vpx-user <folder>  VPX's user folder (default: the newest 10.x in ~/.local/share/VPinballX on Linux,
#                               ~/Library/Application Support/VPinballX on macOS, that has a VPinballX.ini)
#          --vpx-app <folder>   VPX's program folder (Linux: the one holding VPinballX_BGFX; macOS: VPinballX_BGFX.app);
#                               looked for when not given, only to find an older VPMU copy that VPX would load first
#          --vpx-ini <file>     a settings file VPX is started with (its -ini option's file, as a front-end or a
#                               launcher gives it), in place of VPinballX.ini; one --vpx-ini each. Files that are
#                               not there are left out. They become the VPMU app's choice too (unless --ini-from-app)
#          --yes                do not ask before installing
set -eu

say() { printf '%s\n' "$*"; }
die() { printf 'VPMU setup: %s\n' "$*" >&2; exit 1; }

usage() { # the comment at the top of this script
	awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
}

PKG=$(cd "$(dirname "$0")" && pwd)
ACTION=install
VPX_USER=''
VPX_APP=''
GIVEN_INIS='' # --vpx-ini's, a line each
FROM_APP=0
YES=0
NL='
'
while [ $# -gt 0 ]; do
	case "$1" in
	--uninstall) ACTION=uninstall ;;
	--vpx-user) [ $# -ge 2 ] || die "--vpx-user needs a folder"; VPX_USER=$2; shift ;;
	--vpx-user=*) VPX_USER=${1#*=} ;;
	--vpx-app) [ $# -ge 2 ] || die "--vpx-app needs a folder"; VPX_APP=$2; shift ;;
	--vpx-app=*) VPX_APP=${1#*=} ;;
	--vpx-ini) [ $# -ge 2 ] || die "--vpx-ini needs a file"; GIVEN_INIS=$GIVEN_INIS$2$NL; shift ;;
	--vpx-ini=*) GIVEN_INIS=$GIVEN_INIS${1#*=}$NL ;;
	--ini-from-app) FROM_APP=1 ;; # the app's repair or update: its settings files are not made its choice again
	-y | --yes) YES=1 ;;
	-h | --help) usage; exit 0 ;;
	*) die "unknown option: $1 (see --help)" ;;
	esac
	shift
done

# VPMU_TEST_OS / VPMU_TEST_ARCH: the test script runs the macOS paths on Linux
OS=${VPMU_TEST_OS:-$(uname -s)}
ARCH=${VPMU_TEST_ARCH:-$(uname -m)}
case "$OS" in
Linux | linux) OS=linux; BASE=${XDG_DATA_HOME:-$HOME/.local/share}/VPinballX ;;
Darwin | macos) OS=macos; BASE=$HOME/Library/Application\ Support/VPinballX ;;
*) die "this installer is for Linux and macOS (on Windows, run the VPMU setup .exe)" ;;
esac
case "$OS.$ARCH" in
linux.x86_64 | linux.amd64) LIBKEY=linux.x64 ;;
linux.aarch64 | linux.arm64) LIBKEY=linux.aarch64 ;;
macos.arm64 | macos.aarch64) LIBKEY=macos.arm64 ;;
macos.x86_64) LIBKEY=macos.x64 ;;
*) die "VPMU has no build for $OS on $ARCH" ;;
esac

# ---------- small helpers ----------

lower() { printf '%s' "$1" | tr 'ABCDEFGHIJKLMNOPQRSTUVWXYZ' 'abcdefghijklmnopqrstuvwxyz'; }

# A value from an INI-style file (VPX's ini, plugin.cfg): section and key case-insensitive, quotes and spaces trimmed
ini_get() {
	[ -f "$1" ] || return 0
	LC_ALL=C awk -v sect="$2" -v key="$3" '
		function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t\r]+$/, "", s); return s }
		{ line = trim($0) }
		line ~ /^\[/ { cur = tolower(trim(substr(line, 2, index(line, "]") - 2))); next }
		cur == tolower(sect) && line !~ /^[;#]/ && index(line, "=") > 1 {
			k = trim(substr(line, 1, index(line, "=") - 1))
			if (tolower(k) == tolower(key)) {
				v = trim(substr(line, index(line, "=") + 1))
				if (v ~ /^".*"$/) v = substr(v, 2, length(v) - 2)
				print v; exit
			}
		}' "$1"
}

# Sets key = value in a section of VPX's ini (added at the end if missing); the rest of the file as it was, line
# endings kept. $5 = 1: leave a value already set. Exit status 0 if it changed the file, 3 if there was nothing to do
ini_set() {
	_tmp="$1.vpmu-setup.tmp"
	_rc=0
	# the value goes through the environment: awk -v would take its backslashes as escapes
	VPMU_INI_VAL=$4 LC_ALL=C awk -v sect="$2" -v key="$3" -v onlyempty="$5" '
		function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t\r]+$/, "", s); return s }
		BEGIN { val = ENVIRON["VPMU_INI_VAL"] }
		{ n++; L[n] = $0; if (n == 1) cr = ($0 ~ /\r$/) ? "\r" : "" }
		END {
			s = 0; e = n + 1
			for (i = 1; i <= n; i++) {
				t = trim(L[i])
				if (t ~ /^\[/) {
					if (s) { e = i; break }
					if (tolower(trim(substr(t, 2, index(t, "]") - 2))) == tolower(sect)) s = i
				}
			}
			changed = 1
			if (!s) {
				if (n && trim(L[n]) != "") L[++n] = cr
				L[++n] = "[" sect "]" cr
				L[++n] = key " = " val cr
			} else {
				k = 0; last = s
				for (i = s + 1; i < e; i++) {
					t = trim(L[i])
					if (t != "") last = i
					if (!k && t !~ /^[;#]/ && index(t, "=") > 1 && tolower(trim(substr(t, 1, index(t, "=") - 1))) == tolower(key)) k = i
				}
				if (k) {
					v = trim(substr(trim(L[k]), index(trim(L[k]), "=") + 1))
					if ((onlyempty == 1 && v != "") || v == val) changed = 0
					else L[k] = key " = " val cr
				} else {
					for (i = n; i > last; i--) L[i + 1] = L[i]
					L[last + 1] = key " = " val cr
					n++
				}
			}
			for (i = 1; i <= n; i++) print L[i]
			exit changed ? 0 : 3
		}' "$1" >"$_tmp" || _rc=$?
	if [ "$_rc" -eq 0 ]; then
		cat "$_tmp" >"$1" # in place: the file keeps its owner and permissions
	fi
	rm -f "$_tmp"
	return "$_rc"
}

# A file in a folder by name, case-insensitive as VPX looks; prints its path
find_ci() {
	[ -d "$1" ] || return 1
	_want=$(lower "$2")
	for _f in "$1"/* "$1"/.[!.]*; do
		[ -f "$_f" ] || continue
		if [ "$(lower "${_f##*/}")" = "$_want" ]; then
			printf '%s\n' "$_f"
			return 0
		fi
	done
	return 1
}

# A folder VPX takes for VPMU: plugin.cfg's id is VPMU and the library it names for this system is there
is_vpmu() {
	[ "$(lower "$(ini_get "$1/plugin.cfg" configuration id)")" = vpmu ] || return 1
	_lib=$(ini_get "$1/plugin.cfg" libraries "$LIBKEY")
	[ -n "$_lib" ] && [ -f "$1/$_lib" ]
}

# The first VPMU plugin folder in a plugins folder
find_vpmu() {
	[ -d "$1" ] || return 1
	for _d in "$1"/*/; do
		_d=${_d%/}
		[ -d "$_d" ] && is_vpmu "$_d" && { printf '%s\n' "$_d"; return 0; }
	done
	return 1
}

# The library is built for this machine: plugin.cfg names one file for both Linux machines, and one for both Macs,
# so its header tells (ELF machine at byte 18; Mach-O cpu type, or a universal file's list of them)
lib_fits() {
	command -v od >/dev/null 2>&1 || return 0
	set -- $(od -An -tu1 -N48 "$1")
	[ $# -ge 20 ] || return 1
	case "$LIBKEY" in
	linux.x64) [ "$1.$2.$3.$4.${19}" = 127.69.76.70.62 ] ;;
	linux.aarch64) [ "$1.$2.$3.$4.${19}" = 127.69.76.70.183 ] ;;
	macos.*)
		_cpu=12
		[ "$LIBKEY" = macos.x64 ] && _cpu=7
		case "$1.$2.$3.$4" in
		207.250.237.254) [ "$5.$8" = "$_cpu.1" ] ;;
		202.254.186.190) [ "$9.${12}" = "1.$_cpu" ] || [ "${29:-}.${32:-}" = "1.$_cpu" ] ;;
		*) return 1 ;;
		esac
		;;
	*) return 1 ;;
	esac
}

# key=value state files
state_get() { [ -f "$1" ] && sed -n "s/^$2=//p" "$1" | head -n 1 || true; }

stamp() { date +%Y%m%d-%H%M%S; }

# A file's SHA-256 (sha256sum on Linux, shasum on macOS); nothing printed if neither is there
sha256_of() {
	if command -v sha256sum >/dev/null 2>&1; then sha256sum <"$1" | cut -d' ' -f1
	elif command -v shasum >/dev/null 2>&1; then shasum -a 256 <"$1" | cut -d' ' -f1
	fi
}

# Copies a file over another by renaming a new copy onto it: a program or library in use keeps its old copy
put() {
	cp "$1" "$2.vpmu-new"
	mv -f "$2.vpmu-new" "$2"
}

# The same folder (the package run from the copy this setup keeps of it)
same_dir() {
	[ -d "$1" ] && [ -d "$2" ] && [ "$(cd "$1" && pwd -P)" = "$(cd "$2" && pwd -P)" ]
}

# A path as one argument of a .desktop entry's Exec line: in double quotes, with \ " ` $ escaped as the
# specification has them (a backslash twice, as string values take it first) and % doubled
desktop_arg() {
	printf '"%s"' "$(printf '%s' "$1" | sed -e 's/\\/\\\\\\\\/g' -e 's/["`$]/\\\\&/g' -e 's/%/%%/g')"
}

# ---------- where Visual Pinball X is ----------

# VPX's program folder: the root it reads files from, and its plugins folder (APP_DIR: as given or found)
APP_DIR=''
APP_ROOT=''
APP_PLUGINS=''
set_app() {
	APP_DIR=${1%/}
	case "$1" in
	*.app | *.app/) APP_ROOT=${1%/}/Contents/Resources; APP_PLUGINS=${1%/}/Contents/PlugIns ;;
	*) APP_ROOT=${1%/}; APP_PLUGINS=${1%/}/plugins ;;
	esac
}
if [ -n "$VPX_APP" ]; then
	[ -d "$VPX_APP" ] || die "no such folder: $VPX_APP"
	set_app "$VPX_APP"
elif [ -z "$VPX_USER" ]; then
	if [ "$OS" = macos ]; then
		for _a in /Applications/VPinballX*.app "$HOME"/Applications/VPinballX*.app; do
			[ -d "$_a" ] && { set_app "$_a"; break; }
		done
	else
		for _e in VPinballX_BGFX VPinballX_GL VPinballX; do
			_p=$(command -v "$_e" 2>/dev/null || true)
			[ -n "$_p" ] && { set_app "$(dirname "$_p")"; break; }
		done
		if [ -z "$APP_ROOT" ]; then
			for _d in "$HOME"/VPinballX* "$HOME"/vpinball* /opt/VPinballX* /opt/vpinball*; do
				if [ -f "$_d/VPinballX_BGFX" ] || [ -f "$_d/VPinballX_GL" ]; then set_app "$_d"; break; fi
			done
		fi
	fi
fi

# VPX's user folder: the newest 10.x (VPMU needs 10.9 or newer), preferring one that has a VPinballX.ini
newest_user_dir() {
	[ -d "$BASE" ] || return 0
	for _d in "$BASE"/*/; do
		_d=${_d%/}
		_n=${_d##*/}
		case "$_n" in [0-9]*.[0-9]*) ;; *) continue ;; esac
		_ma=${_n%%.*}
		_mi=${_n#*.}
		case "$_ma$_mi" in *[!0-9]*) continue ;; esac
		[ "$_ma" -gt 10 ] || { [ "$_ma" -eq 10 ] && [ "$_mi" -ge 9 ]; } || continue
		_has=0
		[ -f "$_d/VPinballX.ini" ] && _has=1
		printf '%s %05d %05d %s\n' "$_has" "$_ma" "$_mi" "$_d"
	done | sort | tail -n 1 | cut -d' ' -f4-
}

running_vpx() {
	command -v pgrep >/dev/null 2>&1 || return 1
	pgrep '^VPinballX' >/dev/null 2>&1
}

# ---------- uninstall ----------

if [ "$ACTION" = uninstall ]; then
	if [ -n "$VPX_USER" ]; then
		STATE_DIR=${VPX_USER%/}/vpmu-setup
	else
		STATE_DIR=''
		for _s in "$BASE"/*/vpmu-setup/installed.txt; do [ -f "$_s" ] && STATE_DIR=$(dirname "$_s"); done
	fi
	[ -n "$STATE_DIR" ] && [ -f "$STATE_DIR/installed.txt" ] || die "no VPMU installed by this setup was found (looked in $BASE)"
	! running_vpx || die "Visual Pinball X is running: quit it, then run this again"
	STATE=$STATE_DIR/installed.txt
	PLUGIN_TARGET=$(state_get "$STATE" plugin)
	VERSION=$(state_get "$STATE" version)
	[ -n "$PLUGIN_TARGET" ] || die "$STATE names no plugin folder"
	for _f in $(state_get "$STATE" files); do rm -f "$PLUGIN_TARGET/$_f"; done
	for _s in spike2.vbs cgc.vbs; do
		_p=$(state_get "$STATE" "$_s")
		if [ -n "$_p" ]; then rm -f "$_p"; fi
	done
	# the app: Linux's is in vpmu-setup (removed below) with its menu entry; the Mac's VPMU.app
	_p=$(state_get "$STATE" desktop)
	case "$_p" in */vpmu.desktop) rm -f "$_p" ;; esac
	_p=$(state_get "$STATE" app)
	case "$_p" in */VPMU.app) rm -rf "$_p" ;; esac
	rmdir "$PLUGIN_TARGET" 2>/dev/null || true
	BACKUP=$STATE_DIR/backup/before-setup
	RESTORED=''
	OK=1
	if [ -d "$BACKUP/plugin" ]; then
		_d=$(state_get "$BACKUP/backup.txt" plugin)
		mkdir -p "$_d"
		for _f in "$BACKUP/plugin"/*; do
			[ -f "$_f" ] || continue
			if cp -p "$_f" "$_d/"; then RESTORED=1; else OK=0; fi
		done
	fi
	for _s in spike2.vbs cgc.vbs; do
		if [ -f "$BACKUP/scripts/$_s" ]; then
			_p=$(state_get "$BACKUP/backup.txt" "$_s") # the file's own path, its name as it was
			mkdir -p "$(dirname "$_p")"
			if cp -p "$BACKUP/scripts/$_s" "$_p"; then RESTORED=1; else OK=0; fi
		fi
	done
	[ "$OK" = 1 ] || die "VPMU $VERSION is removed, but some of the files that were there before it could not be put back: they are still in $BACKUP"
	_old=$(state_get "$BACKUP/backup.txt" version)
	rm -rf "$STATE_DIR"
	if [ -n "$RESTORED" ]; then
		say "VPMU $VERSION is removed, and ${_old:+VPMU }${_old:-the VPMU files}, which was there before it, is back."
	else
		say "VPMU $VERSION is removed."
	fi
	exit 0
fi

# ---------- install ----------

SRC=$PKG/plugins/vpmu
[ -f "$SRC/plugin.cfg" ] || die "run this from the unpacked VPMU package (no plugins/vpmu/plugin.cfg beside it)"
VERSION=$(ini_get "$SRC/plugin.cfg" configuration version)
_lib=$(ini_get "$SRC/plugin.cfg" libraries "$LIBKEY")
[ -n "$_lib" ] && [ -f "$SRC/$_lib" ] || die "this package is not for this system: it has no $LIBKEY library. Download VPMU's package for $OS $ARCH."
lib_fits "$SRC/$_lib" || die "this package is not for this machine: its library is not built for $ARCH. Download VPMU's package for $OS $ARCH."

USER_DIR=${VPX_USER:-$(newest_user_dir)}
USER_DIR=${USER_DIR%/}
# The settings files VPMU is turned on in (a line each; INI: the first): the ones --vpx-ini names that are there,
# else VPX's own VPinballX.ini
INIS=''
MISSING=''
add_ini() {
	case "$1" in /*) _f=$1 ;; *) _f=$(pwd)/$1 ;; esac
	if [ ! -f "$_f" ]; then
		MISSING=$MISSING$_f$NL
		return 0
	fi
	case "$NL$INIS" in *"$NL$_f$NL"*) return 0 ;; esac
	INIS=$INIS$_f$NL
}
_ifs=$IFS
IFS=$NL
set -f
for _i in $GIVEN_INIS; do
	IFS=$_ifs
	set +f
	add_ini "$_i"
done
IFS=$_ifs
set +f
if [ -z "$GIVEN_INIS" ]; then
	if [ -n "$USER_DIR" ] && [ -f "$USER_DIR/VPinballX.ini" ]; then
		INIS=$USER_DIR/VPinballX.ini$NL
	elif [ -n "$APP_ROOT" ] && [ -f "$APP_ROOT/VPinballX.ini" ]; then
		INIS=$APP_ROOT/VPinballX.ini$NL # VPX's older layout: its ini beside it
	fi
fi
INI=${INIS%%"$NL"*}
if [ -n "$MISSING" ] && [ -z "$INI" ]; then
	die "the settings file Visual Pinball X is started with is not there: ${MISSING%"$NL"}. VPX makes it when it quits: start it with that file once and quit it, then run this again."
fi
if [ -z "$USER_DIR" ] || [ -z "$INI" ]; then
	die "start Visual Pinball X once and quit it, then run this again. VPX makes its settings folder ($BASE/<version>) on its first start, and brings over an older version's settings into it: this setup leaves that to VPX. If a front-end or a launcher starts VPX with -ini <file>, run this with --vpx-ini <file>."
fi
! running_vpx || die "Visual Pinball X is running: quit it, then run this again"

PLUGIN_TARGET=''
[ -n "$APP_PLUGINS" ] && PLUGIN_TARGET=$(find_vpmu "$APP_PLUGINS" || true)
[ -n "$PLUGIN_TARGET" ] || PLUGIN_TARGET=$(find_vpmu "$USER_DIR/plugins" || true)
[ -n "$PLUGIN_TARGET" ] || PLUGIN_TARGET=$USER_DIR/plugins/vpmu
OLD_VERSION=''
is_vpmu "$PLUGIN_TARGET" 2>/dev/null && OLD_VERSION=$(ini_get "$PLUGIN_TARGET/plugin.cfg" configuration version)

# Where VPX finds a system script (no table): its program folder (root, user, scripts, tables), then the user
# folder (root, user, scripts). A copy found there is updated where it is
script_home() {
	for _p in ${APP_ROOT:+"$APP_ROOT" "$APP_ROOT/user" "$APP_ROOT/scripts" "$APP_ROOT/tables"} "$USER_DIR" "$USER_DIR/user" "$USER_DIR/scripts"; do
		_hit=$(find_ci "$_p" "$1" || true)
		[ -n "$_hit" ] && { printf '%s\n' "$_hit"; return 0; }
	done
	printf '%s\n' "$USER_DIR/scripts/$1"
}
SPIKE2_PATH=$(script_home spike2.vbs)
CGC_PATH=$(script_home cgc.vbs)

STATE_DIR=$USER_DIR/vpmu-setup
STATE=$STATE_DIR/installed.txt
BACKUP=$STATE_DIR/backup/before-setup

# The VPMU app, when this package has it (the copy of the package this setup keeps has none): Linux: vpmu beside
# this setup's state, with an entry in the applications menu; macOS: VPMU.app in ~/Applications. Another program's
# VPMU.app or vpmu.desktop is left as it is
APP_SRC=''
DESKTOP=''
if [ "$OS" = macos ]; then
	[ -d "$PKG/VPMU.app" ] && APP_SRC=$PKG/VPMU.app
	APP_TARGET=$HOME/Applications/VPMU.app
	if [ -n "$APP_SRC" ] && [ -e "$APP_TARGET" ] && ! grep -q 'io\.github\.vpmunleashed\.vpmu' "$APP_TARGET/Contents/Info.plist" 2>/dev/null; then
		APP_SRC=''
	fi
else
	[ -f "$PKG/vpmu" ] && APP_SRC=$PKG/vpmu
	APP_TARGET=$STATE_DIR/vpmu
	DESKTOP=${XDG_DATA_HOME:-$HOME/.local/share}/applications/vpmu.desktop
	if [ -e "$DESKTOP" ] && ! grep -q '^X-VPMU-Setup=' "$DESKTOP" 2>/dev/null; then DESKTOP=''; fi
fi
KEPT=$STATE_DIR/package
FROM_KEPT=0
if same_dir "$PKG" "$KEPT"; then FROM_KEPT=1; fi

say "VPMU $VERSION for Visual Pinball X ($OS, $LIBKEY)"
_first=1
_ifs=$IFS
IFS=$NL
set -f
for _i in $INIS; do
	if [ "$_first" = 1 ]; then say "  Settings:  $_i"; else say "             $_i"; fi
	_first=0
done
for _i in $MISSING; do say "             (not there, so left out: $_i)"; done
IFS=$_ifs
set +f
say "  Plugin:    $PLUGIN_TARGET"
if [ -n "$OLD_VERSION" ]; then
	if [ -f "$STATE" ]; then say "             (VPMU $OLD_VERSION is there now: it is updated)"
	else say "             (VPMU $OLD_VERSION is there now: it is updated, and kept so that --uninstall puts it back)"; fi
fi
say "  Scripts:   $SPIKE2_PATH"
say "             $CGC_PATH"
if [ -n "$APP_SRC" ]; then say "  App:       $APP_TARGET${DESKTOP:+ (and $DESKTOP)}"; fi
if [ "$INI$NL" = "$INIS" ]; then say "  VPMU is turned on in ${INI##*/} (a copy of it is kept first)."
else say "  VPMU is turned on in each settings file (a copy of each is kept first)."; fi
if [ "$YES" != 1 ] && [ -t 0 ]; then
	printf 'Install? [Y/n] '
	read -r _answer || _answer=n
	case "$_answer" in '' | [Yy]*) ;; *) say "Nothing changed."; exit 1 ;; esac
fi

# The first install keeps what was there (a VPMU installed by hand); later ones were the setup's own
if [ ! -f "$STATE" ] && [ ! -d "$BACKUP" ]; then
	mkdir -p "$BACKUP"
	{
		printf 'plugin=%s\nversion=%s\n' "$PLUGIN_TARGET" "$OLD_VERSION"
		printf 'spike2.vbs=%s\ncgc.vbs=%s\n' "$SPIKE2_PATH" "$CGC_PATH"
	} >"$BACKUP/backup.txt"
	for _f in "$SRC"/*; do
		_n=${_f##*/}
		if [ -f "$PLUGIN_TARGET/$_n" ]; then
			mkdir -p "$BACKUP/plugin"
			cp -p "$PLUGIN_TARGET/$_n" "$BACKUP/plugin/" || die "could not keep a copy of $PLUGIN_TARGET/$_n, so nothing changed"
		fi
	done
	for _p in "$SPIKE2_PATH" "$CGC_PATH"; do
		if [ -f "$_p" ]; then
			mkdir -p "$BACKUP/scripts"
			cp -p "$_p" "$BACKUP/scripts/$(lower "${_p##*/}")" || die "could not keep a copy of $_p, so nothing changed"
		fi
	done
fi

# Files an older setup installed that this version no longer has
if [ -f "$STATE" ]; then
	for _f in $(state_get "$STATE" files); do
		[ -f "$SRC/$_f" ] || rm -f "$PLUGIN_TARGET/$_f"
	done
fi

mkdir -p "$PLUGIN_TARGET" "$(dirname "$SPIKE2_PATH")" "$(dirname "$CGC_PATH")" "$STATE_DIR"
FILES=''
for _f in "$SRC"/*; do
	[ -f "$_f" ] || continue
	put "$_f" "$PLUGIN_TARGET/${_f##*/}" # a new copy renamed onto the old one: the app may have the library open
	FILES="$FILES ${_f##*/}"
done
cp "$PKG/scripts/spike2.vbs" "$SPIKE2_PATH"
cp "$PKG/scripts/cgc.vbs" "$CGC_PATH"
if [ "$OS" = macos ] && command -v xattr >/dev/null 2>&1; then
	# the libraries are signed ad hoc: macOS loads them only without the download mark
	xattr -dr com.apple.quarantine "$PLUGIN_TARGET" 2>/dev/null || true
fi

# The files installed with their hashes, as sha256sum lists them: the app checks VPMU's files by it
{
	for _f in "$SRC"/*; do
		if [ -f "$_f" ]; then printf '%s  plugins/vpmu/%s\n' "$(sha256_of "$_f")" "${_f##*/}"; fi
	done
	for _s in spike2.vbs cgc.vbs; do printf '%s  scripts/%s\n' "$(sha256_of "$PKG/scripts/$_s")" "$_s"; done
} >"$STATE_DIR/files.sha256.vpmu-new"
if grep -q '^  ' "$STATE_DIR/files.sha256.vpmu-new"; then
	rm -f "$STATE_DIR/files.sha256.vpmu-new" "$STATE_DIR/files.sha256" # no sha256sum or shasum here
else
	mv -f "$STATE_DIR/files.sha256.vpmu-new" "$STATE_DIR/files.sha256"
fi

# A copy of the package's plugin and scripts with this script, for the app's repairs (not when this runs from it)
if [ "$FROM_KEPT" = 0 ]; then
	rm -rf "$KEPT.vpmu-new"
	mkdir -p "$KEPT.vpmu-new/plugins/vpmu" "$KEPT.vpmu-new/scripts"
	for _f in "$SRC"/*; do
		if [ -f "$_f" ]; then cp "$_f" "$KEPT.vpmu-new/plugins/vpmu/"; fi
	done
	cp "$PKG/scripts/spike2.vbs" "$PKG/scripts/cgc.vbs" "$KEPT.vpmu-new/scripts/"
	cp "$0" "$KEPT.vpmu-new/install.sh"
	rm -rf "$KEPT"
	mv "$KEPT.vpmu-new" "$KEPT"
fi

# The app (a package without it leaves the one installed before)
APP_DONE=$(state_get "$STATE" app)
DESKTOP_DONE=$(state_get "$STATE" desktop)
if [ -n "$APP_SRC" ]; then
	if [ "$OS" = macos ]; then
		mkdir -p "${APP_TARGET%/*}"
		rm -rf "$APP_TARGET.vpmu-new"
		cp -R "$APP_SRC" "$APP_TARGET.vpmu-new"
		rm -rf "$APP_TARGET"
		mv "$APP_TARGET.vpmu-new" "$APP_TARGET"
		if command -v xattr >/dev/null 2>&1; then xattr -dr com.apple.quarantine "$APP_TARGET" 2>/dev/null || true; fi
	else
		put "$APP_SRC" "$APP_TARGET" # renamed onto the old one: it may be running (it runs this for its repairs)
		chmod 755 "$APP_TARGET"
		if [ -n "$DESKTOP" ]; then
			mkdir -p "${DESKTOP%/*}"
			{
				printf '[Desktop Entry]\nType=Application\nName=VPMU\n'
				printf 'Comment=The games of VPMU, the PinMAME plugin for Visual Pinball X, and its checks\n'
				printf 'Exec=%s\n' "$(desktop_arg "$APP_TARGET")"
				printf 'Icon=applications-games\nTerminal=false\nCategories=Game;Utility;\nX-VPMU-Setup=1\n'
			} >"$DESKTOP.vpmu-new"
			mv -f "$DESKTOP.vpmu-new" "$DESKTOP"
			DESKTOP_DONE=$DESKTOP
		fi
	fi
	APP_DONE=$APP_TARGET
fi

# A copy of this script, for --uninstall without the package
cp "$0" "$STATE_DIR/install.sh" 2>/dev/null || true
{
	printf 'version=%s\nplugin=%s\nfiles=%s\n' "$VERSION" "$PLUGIN_TARGET" "${FILES# }"
	printf 'spike2.vbs=%s\ncgc.vbs=%s\nini=%s\n' "$SPIKE2_PATH" "$CGC_PATH" "$INI"
	_n=0
	_ifs=$IFS
	IFS=$NL
	set -f
	for _i in $INIS; do
		_n=$((_n + 1))
		printf 'ini-%s=%s\n' "$_n" "$_i"
	done
	IFS=$_ifs
	set +f
	printf 'vpx=%s\napp=%s\ndesktop=%s\n' "${APP_DIR:-$(state_get "$STATE" vpx)}" "$APP_DONE" "$DESKTOP_DONE"
} >"$STATE.vpmu-new"
mv -f "$STATE.vpmu-new" "$STATE"

# Each settings file: [Plugin.VPMU] Enable = 1, and PinMAMEPath as VPX's PinMAME has it; a copy first
turn_on() {
	cp -p "$1" "$1.vpmu-setup.orig"
	CHANGED=0
	_rc=0
	ini_set "$1" Plugin.VPMU Enable 1 0 || _rc=$?
	[ "$_rc" -eq 0 ] && CHANGED=1
	[ "$_rc" -eq 0 ] || [ "$_rc" -eq 3 ] || die "VPMU is installed, but $1 could not be changed: set [Plugin.VPMU] Enable = 1 in it"
	PM=$(ini_get "$1" Plugin.PinMAME PinMAMEPath)
	if [ -n "$PM" ]; then
		_rc=0
		ini_set "$1" Plugin.VPMU PinMAMEPath "$PM" 1 || _rc=$?
		[ "$_rc" -eq 0 ] && CHANGED=1
	fi
	if [ "$CHANGED" = 1 ]; then
		mv "$1.vpmu-setup.orig" "$1.before-vpmu-$(stamp)"
	else
		rm -f "$1.vpmu-setup.orig"
	fi
}
_ifs=$IFS
IFS=$NL
set -f
for _i in $INIS; do
	IFS=$_ifs
	set +f
	turn_on "$_i"
done
IFS=$_ifs
set +f

# Files named with --vpx-ini become the app's choice (vpx-ini-1, ...; its other settings kept), so that its checks
# and fixes go to them: src/vpmu-app/vpx.cpp settings_file
if [ -n "$GIVEN_INIS" ] && [ "$FROM_APP" = 0 ]; then
	if [ -n "${VPMU_SETTINGS:-}" ]; then _kf=$VPMU_SETTINGS
	elif [ "$OS" = macos ]; then _kf=$HOME/Library/Application\ Support/VPMU/settings.ini
	else _kf=${XDG_CONFIG_HOME:-$HOME/.config}/VPMU/settings.ini; fi
	mkdir -p "$(dirname "$_kf")"
	{
		[ -f "$_kf" ] && grep -iv '^vpx-ini-' "$_kf" | grep -v '^[[:space:]]*$' || true
		_n=0
		_ifs=$IFS
		IFS=$NL
		set -f
		for _i in $INIS; do
			_n=$((_n + 1))
			printf 'vpx-ini-%s=%s\n' "$_n" "$_i"
		done
		IFS=$_ifs
		set +f
	} >"$_kf.vpmu-new" && mv -f "$_kf.vpmu-new" "$_kf"
fi

say ""
say "VPMU $VERSION is installed and turned on in Visual Pinball X."
if [ -n "$APP_SRC" ]; then
	if [ "$OS" = macos ]; then say "The VPMU app (VPMU in ~/Applications) shows your games' sets and checks VPMU."
	elif [ -n "$DESKTOP" ]; then say "The VPMU app (VPMU in your applications menu, or $APP_TARGET) shows your games' sets and checks VPMU."
	else say "The VPMU app ($APP_TARGET) shows your games' sets and checks VPMU."; fi
fi
# Spooky Pinball's games (in a package that has them: its libspooky_host.so) start only inside bubblewrap
if [ "$OS" = linux ] && [ -f "$SRC/libspooky_host.so" ] && ! command -v bwrap >/dev/null 2>&1; then
	say "Spooky Pinball's games run only inside bubblewrap, which is not installed here: install the bubblewrap"
	say "package (for example: sudo apt install bubblewrap) before you play them."
fi
say "To remove it later: sh \"$STATE_DIR/install.sh\" --uninstall"
