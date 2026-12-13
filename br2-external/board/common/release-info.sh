#!/usr/bin/env bash
# Prints the BSPlayer lines of /etc/os-release that the player's About page
# (Settings -> About BSPlayer) shows: the release date and headline of this
# version from CHANGELOG.md, the board, and the build date.
# $1 = version, $2 = board name, $3 = CHANGELOG.md
set -euo pipefail
VERSION="$1"
BOARD_NAME="$2"
CHANGELOG="$3"
DATE=""
SUMMARY=""
if [ -f "$CHANGELOG" ]; then
	DATE="$(tr -d '\r' < "$CHANGELOG" | sed -n "s/^## $VERSION - //p" | head -n 1)"
	# the section's headline: its first paragraph in **bold**
	SUMMARY="$(tr -d '\r' < "$CHANGELOG" | awk -v v="## $VERSION " '
		index($0, v) == 1 { f = 1; next }
		f && /^## / { exit }
		f && /^\*\*/ { p = 1 }
		p { print }
		p && /\*\*$/ { exit }' | tr '\n' ' ' | sed 's/\*\*//g; s/  */ /g; s/^ //; s/ $//' | tr -d '"`$\\' | cut -c 1-600)"
fi
echo "BUILD_ID=\"$(date -u +%Y-%m-%d)\""
echo "BSPLAYER_BOARD_NAME=\"$BOARD_NAME\""
echo "BSPLAYER_RELEASE_DATE=\"$DATE\""
echo "BSPLAYER_SUMMARY=\"$SUMMARY\""
