#!/usr/bin/env bash
# Runs lucid_runtime with RADV's built-in Radeon GPU Profiler tracing. Press Enter in the terminal to capture a frame.
#
# Usage: scripts/capture_rgp.sh [mesh.meshbin ...]
#   LUCID_RUNTIME  runtime binary (default: build/runtime-release/bin/lucid_runtime)
#   RDTS_DIR       Radeon Developer Tool Suite (default: /opt/rdts)
set -euo pipefail

repoDir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
runtime="$(realpath -m "${LUCID_RUNTIME:-$repoDir/build/runtime-release/bin/lucid_runtime}")"
profiler="${RDTS_DIR:-/opt/rdts}/RadeonGPUProfiler"

if [[ ! -x "$runtime" ]]; then
    echo "Missing $runtime; run: cmake --preset runtime-release && cmake --build --preset runtime-release" >&2
    exit 1
fi

meshes=()
for mesh in "$@"; do
    meshes+=("$(realpath "$mesh")")
done
cd "$repoDir"

workDir="$(mktemp -d)"
runtimePid=""
cleanup()
{
    if [[ -n "$runtimePid" ]]; then
        kill "$runtimePid" 2>/dev/null || true
    fi
    rm -rf "$workDir"
}
trap cleanup EXIT

trigger="$workDir/trigger"
log="$workDir/log"
MESA_VK_TRACE=rgp MESA_VK_TRACE_TRIGGER="$trigger" "$runtime" "${meshes[@]}" > >(tee "$log") 2>&1 &
runtimePid=$!

echo "Press Enter to capture a frame. Close the window to finish."
while kill -0 "$runtimePid" 2>/dev/null; do
    if read -r -t 0.5; then
        touch "$trigger"
    elif (( $? <= 128 )); then
        break # Stdin is closed, so nothing can trigger a capture anymore.
    fi
done
wait "$runtimePid" || true
runtimePid=""

# RADV always writes captures to /tmp and prints their path.
capture="$(sed -n "s/^RGP capture saved to '\(.*\)'$/\1/p" "$log" | tail -n 1)"
if [[ -z "$capture" ]]; then
    echo "No frame was captured."
elif [[ -x "$profiler" ]]; then
    echo "Opening $capture"
    setsid "$profiler" "$capture" >/dev/null 2>&1 < /dev/null &
else
    echo "RadeonGPUProfiler not found; set RDTS_DIR to open $capture."
fi
