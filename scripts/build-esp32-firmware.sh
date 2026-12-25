#!/bin/bash
# Builds the example firmware of a chip, ready to flash without ESP-IDF, into
# dist/esp32/. Run it with ESP-IDF's export.sh sourced.
#   can-hub-agent-<target>.bin         everything, from 0x0; erases the settings
#   can-hub-agent-<target>-update.bin  the application alone, keeps the settings
set -euo pipefail

target=${1:?usage: build-esp32-firmware.sh <esp32s3|esp32c5>}
root=$(cd "$(dirname "$0")/.." && pwd)
build="$root/build/$target"
dist="$root/dist/esp32"
update_offset=0x20000

idf.py -C "$root/esp-idf/examples/agent" -B "$build" \
    -DIDF_TARGET="$target" -DSDKCONFIG="$build/sdkconfig" build

grep -qx "$update_offset can_hub_agent_example.bin" "$build/flash_args" || {
    echo "the application is no longer at $update_offset: the update instructions are wrong" >&2
    exit 1
}

mkdir -p "$dist"
(cd "$build" && python -m esptool --chip "$target" merge-bin -o "$dist/can-hub-agent-$target.bin" @flash_args)
cp "$build/can_hub_agent_example.bin" "$dist/can-hub-agent-$target-update.bin"
