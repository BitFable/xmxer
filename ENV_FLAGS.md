# Environment Flags (`xmxer`)

Flags read or set by `VK_LAYER_XESS_xmx` (`layer/src/shim.c` and `layer/src/layer.c`).

## User launch flags

| Variable | Values | Default | Effect |
|---|---|---|---|
| `XMX` | `true`, `1` | off | Enables the layer for Proton/Wine processes. When missing/off, the layer only checks for and restores backed-up `.stock` DLLs and passes everything else straight through. |
| `XMX_DISABLE` | `1` | unset | Completely disables the Vulkan implicit layer loader entry (`disable_environment`). |
| `XeFG` | `2x`–`6x`, experimental `7x`/`8x` (or `2`–`8`) | unset | Sets `XESS_FG=<n>` for Multi-Frame Generation via `ControlLib.dll` and `XefgHook.cpp`. |
| `XeLL` | `true`/`1`/`on`, `false`/`0`/`off` | `auto` (in shim) | Sets `IGDEXT_XELL_CAP=auto` or `off`, and skips `IGDEXT_XELL_GPU=1` when turned off. |
| `XESS_LL` | `on`, `off`, `auto:<ms>` | unset | Alias for `XeLL` passed directly to `IGDEXT_XELL_CAP`. |
| `XESS_LATENCY_FRAMES` | integer (e.g. `5`, `6`) | unset | Forwarded to `IGDEXT_XEFG_LATENCY_FRAMES` for vkd3d-proton swap chain frame latency under XeSS-FG. |
| `XESS_HEAP` | `1` | off | Keeps `VK_EXT_descriptor_buffer` / `VK_EXT_descriptor_heap` exposed instead of hiding them for XeSS compatibility. |

## Defaults applied automatically when `XMX=true`

Never overwrite values you set yourself (`setenv(..., 0)`):

| Variable | Default set | Effect |
|---|---|---|
| `ANV_QUEUE_OVERRIDE` | `gc=4` | Asks Mesa ANV for 4 graphics queues so XeSS-FG gets its own queue and avoids ~1 ms/Present stalls. |
| `IGDEXT_XELL_GPU` | `1` | Enables GPU-side XeLL pacing unless `XeLL=false` / `XESS_LL=off`. |

## Overrides & debug / test flags

| Variable | Values | Effect |
|---|---|---|
| `XMX_SHIM_DLL` | file path | Explicit path to `igdext64.dll` (overrides auto-discovery in `$XDG_DATA_HOME/xess-xmx/`, `/usr/share/xess-xmx/`, and next to the `.so`). |
| `XMX_CONTROLLIB_DLL` | file path | Explicit path to `ControlLib.dll` (overrides auto-discovery). |
| `XMX_FORCE_NON_PROTON` | `1` | Bypasses the Proton/Wine process safeguard (`is_proton_process()`) so non-Proton Vulkan apps load the layer when `XMX=true`. |

## Optional manual flag (not set by default)

| Variable | Example | Note |
|---|---|---|
| `DXVK_CONFIG` | `DXVK_CONFIG="dxgi.customVendorId = 8086"` | Forces DXVK to report Intel vendor ID (`0x8086`). Left unset by default because older bundled `libxess_fg.dll` versions (< `2.0.2.68`, e.g. Cyberpunk 2077's `1.1.0.19`) can crash at startup when DXVK exposes `0x8086`. |
