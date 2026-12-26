#!/bin/bash
# install.sh - Install or uninstall xmxer Vulkan layer and DLLs for the current user.
# Uses the system ocloc (intel-compute-runtime / intel-graphics-compiler).
set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
DEST="$DATA_HOME/xess-xmx"
LAYER_DIR="$DATA_HOME/vulkan/implicit_layer.d"
MANIFEST="$LAYER_DIR/VkLayer_xess_xmx.json"

restore_stock_dir() {
   local dir="$1" name="$2"
   local stock="$dir/$name.stock"
   local dst="$dir/$name"
   if [ -f "$stock" ]; then
      mv -f "$stock" "$dst"
      echo "  restored $dst"
   fi
   if [ -f "$dir/.made-by-xess-xmx" ]; then
      rm -f "$dir/.made-by-xess-xmx"
      rmdir "$dir" 2>/dev/null || true
   fi
}

do_uninstall() {
   echo "Uninstalling xmxer..."
   for root in \
      "$HOME/.local/share/Steam/steamapps/compatdata" \
      "$HOME/.steam/steam/steamapps/compatdata" \
      "$HOME/.steam/root/steamapps/compatdata" \
      "$HOME/.steam/debian-installation/steamapps/compatdata"; do
      [ -d "$root" ] || continue
      for pfx in "$root"/*/pfx; do
         [ -d "$pfx" ] || continue
         local s32="$pfx/drive_c/windows/system32"
         restore_stock_dir "$s32/DriverStore/FileRepository/igd_faux.inf_1" "igdext64.dll"
         restore_stock_dir "$s32/driverstore/filerepository/igd_faux.inf_1" "igdext64.dll"
         restore_stock_dir "$s32" "igdext64.dll"
         restore_stock_dir "$s32" "ControlLib.dll"
      done
   done
   rm -f "$MANIFEST" "$HOME/.local/bin/xmxer"
   rm -rf "$DEST"
   echo "Done."
}

case "${1:-install}" in
   uninstall|--uninstall|-u)
      do_uninstall
      exit 0
      ;;
   install|--install|"")
      ;;
   -h|--help)
      echo "Usage: ./install.sh [install|uninstall]"
      exit 0
      ;;
   *)
      echo "Unknown option: $1 (use install or uninstall)" >&2
      exit 1
      ;;
esac

if [ -f /usr/lib/libVkLayer_xess_xmx.so ] && [ -f /usr/share/vulkan/implicit_layer.d/VkLayer_xess_xmx.json ]; then
   echo "xmxer is already installed system-wide by the package manager."
   echo "Nothing was copied or downloaded to your home directory."
   if [ -e "$MANIFEST" ] || [ -e "$DEST" ] || [ -e "$HOME/.local/bin/xmxer" ]; then
      echo "An older per-user copy overrides the package. Remove it with: $0 uninstall"
   fi
   exit 0
fi

echo "Installing xmxer into $DEST ..."
mkdir -p "$DEST" "$LAYER_DIR"

[ -f "$HERE/libVkLayer_xess_xmx.so" ] || { echo "ERROR: libVkLayer_xess_xmx.so not found in $HERE" >&2; exit 1; }
install -m755 "$HERE/libVkLayer_xess_xmx.so" "$DEST/libVkLayer_xess_xmx.so"
echo "  [ok] libVkLayer_xess_xmx.so"

if [ -f "$HERE/xmxer" ]; then
   mkdir -p "$HOME/.local/bin"
   install -m755 "$HERE/xmxer" "$HOME/.local/bin/xmxer"
   echo "  [ok] $HOME/.local/bin/xmxer"
fi

for dll in igdext64.dll ControlLib.dll; do
   if [ -f "$HERE/$dll" ]; then
      install -m644 "$HERE/$dll" "$DEST/$dll"
      echo "  [ok] $dll"
   else
      echo "  [!] $dll not present in $HERE (skipped)"
   fi
done


cat > "$MANIFEST" << JSON
{
  "file_format_version": "1.2.0",
  "layer": {
    "name": "VK_LAYER_XESS_xmx",
    "type": "GLOBAL",
    "library_path": "$DEST/libVkLayer_xess_xmx.so",
    "api_version": "1.4.0",
    "implementation_version": "1",
    "description": "XeSS XMX kernels on an unpatched ANV (set XMX=true to enable)",
    "functions": {
      "vkGetInstanceProcAddr": "xmx_GetInstanceProcAddr",
      "vkGetDeviceProcAddr": "xmx_GetDeviceProcAddr",
      "vkNegotiateLoaderLayerInterfaceVersion": "xmx_NegotiateLoaderLayerInterfaceVersion"
    },
    "disable_environment": { "XMX_DISABLE": "1" }
  }
}
JSON
echo "  [ok] $MANIFEST"


echo
if ! command -v ocloc >/dev/null 2>&1; then
   echo "[!] You need to install intel-compute-runtime (Debian/Ubuntu: intel-ocloc)."
   echo "    Without it XeSS stays on DP4a."
   echo
fi
echo "Done! Steam launch options:"
echo "  XMX=true %command%"
echo "  XMX=true XeFG=4x XeLL=true %command%"
echo "Remove XMX=true to automatically restore any backed-up .stock DLL."
