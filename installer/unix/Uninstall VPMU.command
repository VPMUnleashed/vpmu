#!/bin/sh
# macOS: double-click in Finder to remove VPMU, and put back the VPMU files that were there before its first
# install. The same as running "sh install.sh --uninstall" in this folder.
cd "$(dirname "$0")" || exit 1
sh ./install.sh --uninstall "$@"
status=$?
printf '\nPress Return to close this window. '
read -r _ || true
exit $status
