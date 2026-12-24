#!/bin/sh
# Loads the built layer through the real Vulkan loader. Needs a Vulkan driver (mesa-vulkan-drivers is enough).
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
so="$root/layer/out/libVkLayer_xess_xmx.so"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/vulkan/implicit_layer.d"
sed "s#\./libVkLayer_xess_xmx.so#$so#" "$root/layer/VkLayer_xess_xmx.json" > "$tmp/vulkan/implicit_layer.d/test.json"
run() { # XMX, engine, expected pass-through
   XDG_DATA_HOME="$tmp" XDG_CACHE_HOME="$tmp" WINEPREFIX="$tmp/pfx" XMX="$1" "$root/out/test_layer" "$2" "$3" 2>"$tmp/log" ||
      { cat "$tmp/log" >&2; echo "test_layer: FAILED (XMX=$1, engine $2)" >&2; exit 1; }
}
run ""   vkd3d 1
run ""   DXVK  1
run true DXVK  1
run true vkd3d 0
echo "test_layer: passed"
