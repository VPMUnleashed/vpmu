#!/bin/sh
# macOS: double-click in Finder to install (or update) VPMU from this folder. Terminal opens, shows where each file
# goes and asks before it changes anything. The same as running "sh install.sh" in this folder.
cd "$(dirname "$0")" || exit 1
# Files unpacked from a download carry macOS's download mark; the plugin's libraries load only without it
xattr -dr com.apple.quarantine . 2>/dev/null
sh ./install.sh "$@"
status=$?
printf '\nPress Return to close this window. '
read -r _ || true
exit $status
