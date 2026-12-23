#!/bin/sh
# Loads the built layer into vulkaninfo, with XMX off and on: neither may crash. Needs vulkaninfo and a Vulkan driver.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
so="$root/layer/out/libVkLayer_xess_xmx.so"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/vulkan/implicit_layer.d"
sed "s#\./libVkLayer_xess_xmx.so#$so#" "$root/layer/VkLayer_xess_xmx.json" > "$tmp/vulkan/implicit_layer.d/test.json"
for xmx in "" true; do
   XDG_DATA_HOME="$tmp" XMX="$xmx" vulkaninfo >/dev/null 2>&1 || { echo "test_layer: FAILED with XMX=$xmx" >&2; exit 1; }
done
echo "test_layer: passed"
