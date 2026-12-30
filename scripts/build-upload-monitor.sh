#!/bin/bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR/.."

ENV_NAME="tdisplay-p4"
# The pioarduino platform lives in a separate core so another project's
# espressif32 resolution cannot replace it.
DEFAULT_PIO_CORE_DIR="${PLATFORMIO_CORE_DIR:-$HOME/.platformio}"
PIO_CORE_DIR="${ECHOLINK_PIO_CORE_DIR:-${ECHOLINK_P4_PIO_CORE_DIR:-${DEFAULT_PIO_CORE_DIR}-p4}}"
# ESP-IDF refuses a build directory whose path contains a space, and this
# project sits under "/Volumes/T7 Shield/...", so build outside it.
BUILD_DIR="${ECHOLINK_BUILD_DIR:-$PIO_CORE_DIR/build/scheff-echolink}"
PORT=""
ERASE_FIRST=false
FULLCLEAN=false
JUST_BUILD=false
# The CardputerZero is a Linux app, not a PlatformIO env: built in Docker by
# scripts/build-cardputer-zero.sh and installed over ssh as a .deb.
CARDPUTER_ZERO=false
CZ_HOST="${ECHOLINK_CZ_HOST:-mike@basil}"

show_usage() {
	echo "Usage: $0 [--tdisplay-p4|--tab5|--tdeck-plus|--wio-tracker-l2|--cardputer-adv|--waveshare-lr1121|--cardputer-zero|-Z [--cz-host=USER@HOST]] [--port PORT] [--erase|-E] [--fullclean|-F] [--just-build|-B]"
	echo "  --tdisplay-p4  Build the LilyGO T-Display-P4 target (default)."
	echo "  --tab5         Build the M5Stack Tab5 target."
	echo "  --tdeck-plus   Build the LilyGO T-Deck Plus target."
	echo "  --wio-tracker-l2  Build the Seeed Wio Tracker L2 target."
	echo "  --cardputer-adv   Build the M5Stack Cardputer-Adv target."
	echo "  --waveshare-lr1121  Build the Waveshare ESP32-S3-LR1121-OLED-1.54 target."
	echo "  --port PORT   Serial port of the selected device (e.g. /dev/cu.usbmodem1101)."
	echo "                If omitted, PlatformIO auto-detects the port."
	echo "  --erase, -E   Erase flash before build/upload. This wipes NVS, so the"
	echo "                Wi-Fi and EchoLink settings have to be entered again."
	echo "  --fullclean, -F  Run PlatformIO fullclean before upload"
	echo "  --just-build, -B  Compile only - no upload, no monitor, no device needed."
	echo "  --cardputer-zero, -Z  Build the CardputerZero app .deb"
	echo "                (scripts/build-cardputer-zero.sh, Docker) and install it over"
	echo "                ssh with apt. No monitor. --fullclean starts from an empty"
	echo "                build directory; --just-build builds without packaging."
	echo "  --cz-host=USER@HOST  CardputerZero to install on (default \$ECHOLINK_CZ_HOST,"
	echo "                else mike@basil). Needs key auth and passwordless sudo."
}

run_pio() {
	PLATFORMIO_CORE_DIR="$PIO_CORE_DIR" PLATFORMIO_BUILD_DIR="$BUILD_DIR" pio "$@"
}

run_pio_target() {
	local target="$1"
	local label="$2"
	local port_args=()
	if [ -n "$PORT" ]; then
		case "$target" in
			monitor) port_args=(--monitor-port "$PORT") ;;
			*)       port_args=(--upload-port "$PORT") ;;
		esac
	fi
	echo "[PIO] $label ($ENV_NAME)..."
	run_pio run -e "$ENV_NAME" -t "$target" ${port_args[@]+"${port_args[@]}"}
}

format_duration() {
	local total_seconds="$1"
	local hours=$((total_seconds / 3600))
	local minutes=$(((total_seconds % 3600) / 60))
	local seconds=$((total_seconds % 60))

	if [ "$hours" -gt 0 ]; then
		printf "%dh %02dm %02ds" "$hours" "$minutes" "$seconds"
	else
		printf "%dm %02ds" "$minutes" "$seconds"
	fi
}

# CardputerZero: build the .deb in Docker, then install it on the device.
# With --just-build, build only. The subshell keeps cleanup traps local.
run_cardputer_zero() (
	local started_docker=false
	stop_cz_docker() {
		[ "$started_docker" = true ] || return 0
		started_docker=false
		local containers
		if ! containers="$(docker ps -q)"; then
			echo "[CZ] Could not check running containers; leaving Docker open." >&2
			return 1
		fi
		if [ -n "$containers" ]; then
			echo "[CZ] Other containers are running; leaving Docker open."
			return 0
		fi
		echo "[CZ] Closing Docker..."
		if ! osascript -e 'tell application "Docker" to quit'; then
			echo "[CZ] Could not close Docker." >&2
			return 1
		fi
	}
	trap 'status=$?; trap - EXIT; stop_cz_docker || status=1; exit "$status"' EXIT
	trap 'exit 130' INT
	trap 'exit 143' TERM
	if ! docker info >/dev/null 2>&1; then
		if [ "$(uname)" = "Darwin" ]; then
			local docker_running
			if ! docker_running="$(osascript -e 'application "Docker" is running')"; then
				echo "[CZ] Could not determine whether Docker is already open." >&2
				exit 1
			fi
			if [ "$docker_running" = "false" ]; then
				echo "[CZ] Starting Docker..."
				open -a Docker
				started_docker=true
			else
				echo "[CZ] Waiting for Docker..."
			fi
			local i
			for i in $(seq 1 60); do
				docker info >/dev/null 2>&1 && break
				sleep 2
			done
		fi
		if ! docker info >/dev/null 2>&1; then
			echo "[CZ] Docker is not running; scripts/build-cardputer-zero.sh needs it."
			exit 1
		fi
	fi

	local build_args=()
	[ "$FULLCLEAN" = true ] && build_args+=(--clean)
	local start_ts end_ts
	start_ts="$(date +%s)"
	if [ "$JUST_BUILD" = true ]; then
		echo "[CZ] Build (CardputerZero app)..."
		scripts/build-cardputer-zero.sh ${build_args[@]+"${build_args[@]}"}
		stop_cz_docker
		end_ts="$(date +%s)"
		echo "[CZ] Build completed in $(format_duration $((end_ts - start_ts)))."
		return
	fi

	echo "[CZ] Build and package (CardputerZero .deb)..."
	local before
	before="$(date +%s)"
	scripts/build-cardputer-zero.sh --deb ${build_args[@]+"${build_args[@]}"}
	stop_cz_docker
	local deb
	deb="$(ls -t dist/scheff-echolink-cardputer-zero-*_arm64.deb 2>/dev/null | head -1)"
	if [ -z "$deb" ] || [ "$(stat -f %m "$deb" 2>/dev/null || stat -c %Y "$deb")" -lt "$before" ]; then
		echo "[CZ] No new .deb produced in dist/."
		exit 1
	fi
	local remote="/tmp/$(basename "$deb")"
	echo "[CZ] Installing $(basename "$deb") on $CZ_HOST..."
	# On a terminal, show scp's transfer bar and apt's install bar (which needs
	# a tty on the far end, hence ssh -t). Piped or in CI, stay quiet.
	if [ -t 1 ]; then
		scp "$deb" "$CZ_HOST:$remote"
		ssh -t "$CZ_HOST" "sudo apt-get install -y --reinstall -o Dpkg::Progress-Fancy=1 '$remote' && rm -f '$remote'"
	else
		scp -q "$deb" "$CZ_HOST:$remote"
		ssh "$CZ_HOST" "sudo apt-get install -y --reinstall '$remote' >/dev/null && rm -f '$remote'"
	fi
	end_ts="$(date +%s)"
	echo "[CZ] Installed on $CZ_HOST in $(format_duration $((end_ts - start_ts)))."
)

while [ $# -gt 0 ]; do
	case "$1" in
		--tdisplay-p4)
			ENV_NAME="tdisplay-p4"
			;;
		--tab5)
			ENV_NAME="tab5"
			;;
		--tdeck-plus)
			ENV_NAME="tdeck-plus"
			;;
		--wio-tracker-l2)
			ENV_NAME="wio-tracker-l2"
			;;
		--cardputer-adv)
			ENV_NAME="cardputer-adv"
			;;
		--waveshare-lr1121)
			ENV_NAME="waveshare-lr1121"
			;;
		--port)
			if [ $# -lt 2 ]; then
				echo "$1 needs a port argument"
				exit 1
			fi
			PORT="$2"
			shift
			;;
		--erase|-E)
			ERASE_FIRST=true
			;;
		--fullclean|-F)
			FULLCLEAN=true
			;;
		--just-build|-B)
			JUST_BUILD=true
			;;
		--cardputer-zero|-Z)
			CARDPUTER_ZERO=true
			;;
		--cz-host=*)
			CZ_HOST="${1#--cz-host=}"
			;;
		--help|-h)
			show_usage
			exit 0
			;;
		*)
			echo "Unknown argument: $1"
			show_usage
			exit 1
			;;
	esac
	shift
done

if [ "$CARDPUTER_ZERO" = true ]; then
	if [ "$ERASE_FIRST" = true ] || [ -n "$PORT" ]; then
		echo "--erase and --port are for ESP32 boards; they do not apply to --cardputer-zero."
		exit 1
	fi
	run_cardputer_zero
	exit 0
fi

if ! command -v pio >/dev/null 2>&1; then
	echo "PlatformIO CLI not found: install it or run from an environment that provides 'pio'."
	exit 1
fi

if [ "$JUST_BUILD" = true ] && [ "$ERASE_FIRST" = true ]; then
	echo "--erase needs a connected device; it cannot be combined with --just-build."
	exit 1
fi

# The ESP-Hosted fork is a submodule; a non-recursive clone leaves it empty and
# the build then fails with a confusing missing-component error.
if { [ "$ENV_NAME" = "tdisplay-p4" ] || [ "$ENV_NAME" = "tab5" ]; } && [ -z "$(ls -A third_party/esp_hosted 2>/dev/null)" ]; then
	echo "[GIT] Initialising submodules..."
	git submodule update --init --recursive
fi

if [ "$ERASE_FIRST" = true ]; then
	run_pio_target "erase" "Erasing device flash"
fi

BUILD_START_TS="$(date +%s)"
if [ "$FULLCLEAN" = true ]; then
	run_pio_target "fullclean" "Full clean"
fi
if [ "$JUST_BUILD" = true ]; then
	echo "[PIO] Build ($ENV_NAME)..."
	run_pio run -e "$ENV_NAME"
else
	run_pio_target "upload" "Upload"
fi
BUILD_END_TS="$(date +%s)"
BUILD_ELAPSED_SECS=$((BUILD_END_TS - BUILD_START_TS))
echo "[PIO] Build completed in $(format_duration "$BUILD_ELAPSED_SECS")."

ELF_PATH="$BUILD_DIR/${ENV_NAME}/firmware.elf"
BIN_PATH="$BUILD_DIR/${ENV_NAME}/firmware.bin"
if [ -f "$ELF_PATH" ]; then
	ELF_SHA="$(shasum -a 256 "$ELF_PATH" | awk '{print $1}')"
	echo "[PIO] ELF SHA256: $ELF_SHA"
	echo "[PIO] Boot log 'ELF file SHA256' line should start with: ${ELF_SHA:0:8}"
fi
if [ -f "$BIN_PATH" ]; then
	BIN_SHA="$(shasum -a 256 "$BIN_PATH" | awk '{print $1}')"
	echo "[PIO] BIN SHA256: $BIN_SHA  ($(( $(wc -c <"$BIN_PATH") / 1024 )) KB)"
fi

if [ "$JUST_BUILD" = true ]; then
	exit 0
fi

run_pio_target "monitor" "Monitor"
