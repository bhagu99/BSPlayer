#!/bin/sh
# Stands in for Flycast in the host tests: prints how it was called (the
# player logs it), records it, waits a moment and ends like a game that was
# quit. FAKE_FLYCAST_LOG: where to record the arguments and environment.
echo "fake flycast: $*"
if [ -n "${FAKE_FLYCAST_LOG:-}" ]; then
	{
		printf '%s\n' "$@"
		echo "HOME=$HOME"
		echo "XDG_CONFIG_HOME=${XDG_CONFIG_HOME:-}"
		echo "XDG_DATA_HOME=${XDG_DATA_HOME:-}"
		echo "FLYCAST_BIOS_PATH=${FLYCAST_BIOS_PATH:-}"
		echo "SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-}"
		echo "SDL_KMSDRM_DEVICE_INDEX=${SDL_KMSDRM_DEVICE_INDEX:-}"
		echo "cwd=$(pwd)"
	} >> "$FAKE_FLYCAST_LOG"
fi
sleep 0.5
exit 0
