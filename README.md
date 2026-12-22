**xmxer** is a lightweight Vulkan layer that hooks into games running under Proton enabling Intel's **XeSS** to work on **XMX cores** on Linux.

### What it does
- When **`XMX=true`** is set, the layer automatically backs up the game prefix's `igdext64.dll` as `igdext64.dll.stock`, copies the shim in, hides incompatible `vkd3d-proton` descriptor extensions, compiles XeSS CM kernels on first run, and writes a one-line `ACTIVE` / `FALLBACK` status to `drive_c/igdext_kernels/status.txt` and `stderr`.
- When **`XMX=true`** is missing, the layer **only** checks for a backed-up `igdext64.dll.stock` file and `ControlLib.dll.stock` and restores it. If none exists, it exits straight through without doing anything.
- **XeSS Frame Generation (2x)** works automatically with `XMX=true` in games that ship XeSS-FG.
- **Multi-Frame Generation (`XeFG=2x`..`5x` / `6x`, experimental `7x`/`8x`)** translates to `XESS_FG=<n>` and uses `ControlLib.dll`.
- **XeLL low-latency (`XeLL=true` / `XeLL=false` / `XESS_LL=...`)** translates to `IGDEXT_XELL_CAP=auto` / `off` and sets `IGDEXT_XELL_GPU=1` when enabled (default).

## Usage

### Option A: Release zip (`install.sh`)
1. Extract `xmxer-linux-x86_64.zip` and run:
   ```sh
   ./install.sh
   ```
   This installs `libVkLayer_xess_xmx.so`, `igdext64.dll`, `ControlLib.dll`, and helper scripts into `~/.local/share/xess-xmx/`, registers the Vulkan layer manifest, and fetches the SHA-256-pinned IGC `v2.10.10` + `ocloc` compiler (~95 MB) online into `~/.local/share/xess-xmx/igc/`.
   *(Pass `--no-fetch` to skip downloading IGC, or `uninstall` to remove everything and restore `.stock` DLLs.)*

### Option B: Arch / CachyOS package (`.pkg.tar.zst`)
1. Install with `pacman`:
   ```sh
   sudo pacman -U xmxer-0.1.0-1-x86_64.pkg.tar.zst
   ```
   This installs everything under `pacman` tracking — `/usr/lib/libVkLayer_xess_xmx.so`, `/usr/share/vulkan/implicit_layer.d/VkLayer_xess_xmx.json`, `/usr/share/xess-xmx/igdext64.dll`, `/usr/share/xess-xmx/ControlLib.dll`, `/usr/share/xess-xmx/tools/`, and `/usr/share/xess-xmx/igc/` (IGC `v2.10.10` + `ocloc`).
2. To uninstall:
   ```sh
   sudo pacman -Rns xmxer
   ```
   *(Optionally clear the compiled kernel cache with `rm -rf ~/.cache/xess-xmx`.)*

### Game Launch Options
- Enable XeSS XMX (and native 2x XeSS-FG + XeLL):
  ```sh
  XMX=true %command%
  ```
- With Multi-Frame Generation and explicit XeLL pacing:
  ```sh
  XMX=true XeFG=4x XeLL=true %command%
  ```
  *(Supported `XeFG` values: `2x`, `3x`, `4x`, `5x`, `6x`, and experimental `7x`/`8x`  you can also not use the `x` at the end but it looks nicer. Turn XeLL off with `XeLL=false`.)*
- To disable it, remove `XMX=true` from the launch options. Any backed-up `igdext64.dll.stock` (and `ControlLib.dll.stock`) is restored automatically upon next launch.
- For **OptiScaler**, set `Dxgi=false` under `[Spoofing]` in `OptiScaler.ini`.

## Releases

Prebuilt binaries and packages are available from the [GitHub Releases](https://github.com/BitFable/xmxer/releases) page.

Each release includes the following assets:

- `xmxer-linux-x86_64.zip` release archive containing:
  - `install.sh`
  - `libVkLayer_xess_xmx.so`
  - `VkLayer_xess_xmx.json`
  - `igdext64.dll`
  - `ControlLib.dll`
  - `tools/cm-compile.sh`
  - `tools/get-igc.sh`
- `xmxer-0.1.0-1-x86_64.pkg.tar.zst` Arch Linux package compatible with Arch-based distributions, including CachyOS.

## Build from Source

### Arch / CachyOS
```sh
sudo pacman -S cmake gcc glslang mingw-w64-gcc ninja python vulkan-headers make
bash layer/build.sh layer/out
cmake -S shim -B shim/build-mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/shim/toolchain-mingw64.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build shim/build-mingw
x86_64-w64-mingw32-gcc -O2 -shared -static -o controllib/ControlLib.dll controllib/ControlLib.c -ldxgi -ldxguid
make test
```

### Ubuntu / Debian
```sh
sudo apt update
sudo apt install -y cmake gcc glslang-tools mingw-w64 ninja-build python3 libvulkan-dev make
make test
```
*(If your distro's `vulkan-headers` is older than 1.4 / lacks `VK_KHR_pipeline_binary`, clone `KhronosGroup/Vulkan-Headers` at `vulkan-sdk-1.4.350.1` and pass `VULKAN_HEADERS=/path/to/Vulkan-Headers bash layer/build.sh layer/out`.)*

### Fedora
```sh
sudo dnf install cmake gcc glslang mingw64-gcc ninja-build python3 vulkan-headers make
make test
```

### openSUSE
```sh
sudo zypper install cmake gcc glslang mingw64-cross-gcc ninja python3 vulkan-headers make
make test
```

## License & Credits

This project is released under the **[`Unabandon Public License`](LICENSE.md)**.

Third-party components included in this repository keep their own licenses:

| Component | Path | License |
|---|---|---|
| **[xess-xmx-linux](https://github.com/HHHHanasak1/xess-xmx-linux)** core `VK_LAYER_XESS_xmx` Vulkan layer, `controllib/`, `tools/cm-compile.sh`, `tools/get-igc.sh`, and `igdext64.dll` shim additions | `common/`, `layer/`, `controllib/`, `tools/`, `shim/src/dll/` | [MIT License](https://github.com/HHHHanasak1/xess-xmx-linux/?tab=License-1-ov-file) |
| **[BLAKE3](https://github.com/BLAKE3-team/BLAKE3)** kernel binary hashing | `layer/third_party/blake3/` | [CC0-1.0](layer/third_party/blake3/LICENSE_CC0) / [Apache-2.0](layer/third_party/blake3/LICENSE_A2) |
| **[dxvk-igdext](https://github.com/GameTechDev/dxvk-igdext)** base of the `igdext64.dll` shim (includes `d3dext-sdk/` headers and `DxvkInterfaces.h` adapted from DXVK) | `shim/` | [MIT License](shim/LICENSE.md) ([DXVK / third-party notices](shim/dxvk-igdext_third-party-programs.md)) |
