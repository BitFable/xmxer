# xmxer

A Vulkan layer that lets XeSS use the XMX units on Intel GPUs in Proton games. It also unlocks XeMFG and XeLL.

Tested working on the B580 on Cachyos

https://github.com/user-attachments/assets/72bbe27b-a597-43af-a28e-4ce57dc82858

## What you need

- An Xe2 or Xe3 GPU.
- Mesa's Intel Vulkan driver, version 26.1, 26.3 or 27.0.
- `intel-compute-runtime` (Debian and Ubuntu: `intel-ocloc`).

## Releases

Prebuilt binaries and packages are available from the [GitHub Releases](https://github.com/BitFable/xmxer/releases) page.

Each release includes the following assets:

- `xmxer-linux-x86_64.zip` release archive containing:
  - `install.sh`
  - `xmxer`
  - `libVkLayer_xess_xmx.so`
  - `VkLayer_xess_xmx.json`
  - `igdext64.dll`
  - `ControlLib.dll`
  - `License.md`
- `xmxer-<version>-1-x86_64.pkg.tar.zst` Arch Linux package compatible with Arch-based distributions, including CachyOS.

## Building from Source


### Arch and CachyOS

```sh
sudo pacman -S --needed base-devel git cmake ninja glslang mingw-w64-gcc python vulkan-headers vulkan-icd-loader curl
git clone https://github.com/BitFable/xmxer.git
cd xmxer
make install
```

If you'd rather have pacman keep track of it, run `make pkgbuild` instead of `make install`.

### Ubuntu 26.04+ and Debian 13+

Older releases have a MinGW that is too old to build the DLL.

```sh
sudo apt install build-essential git cmake ninja-build glslang-tools mingw-w64 python3 libvulkan-dev curl zstd
git clone --depth 1 -b vulkan-sdk-1.4.350.1 https://github.com/KhronosGroup/Vulkan-Headers.git ~/Vulkan-Headers
git clone https://github.com/BitFable/xmxer.git
cd xmxer
VULKAN_HEADERS=~/Vulkan-Headers make install
```

NOTE: Mesa 26.1 or newer is needed on Ubuntu and Debian.

Kernels are compiled with your system's `ocloc`, so install `intel-compute-runtime` (Debian and Ubuntu: `intel-ocloc`).
The `xmxer` command goes in `~/.local/bin`, so make sure that's in your `PATH`.

## Commands

```sh
xmxer              # list the commands
xmxer doctor       # check your setup and say what's wrong
xmxer status       # what is installed
xmxer logs         # did XeSS run on XMX in each game
```

The others are `install`, `uninstall`, `restore`, `clear-cache` and `version`.

## Use

Add this to the game's launch options:

```sh
XMX=true %command%
```

Frame generation override for games with only XeSS 2:

```sh
XMX=true XeFG=4x %command%
```

`XeFG` takes 2x to 6x. 7x and 8x are experimental.

The first launch or the second launch will be slow due to kernel compilation.

To see if it worked, launch with `PROTON_LOG=1` and search the log for `xess-xmx`. You want `ACTIVE`.
`FALLBACK` comes with a reason.

### OptiScaler

The neural based upscaler, Multi-frame generation and XeLL works through Optiscaler. To make the game itself expose XeSS in their settings for Optiscaler inputs for whatever reason you want to do that set `Dxgi=false` under `[Spoofing]` in `OptiScaler.ini`.

### Other games

The layer only does anything for D3D12 games under proton with `XMX=true`. DXVK games, native Vulkan games and
anything launched without `XMX=true` call the driver directly.

To stop the layer from loading at all, set `XMX_DISABLE=1`.

### Descriptor heaps

Some game may have issues with `VK_EXT_descriptor_heap` being left on but falling back to it's push variant performs worse in mesa anv. If a game has a black screen, broken image or XeSS falls back to DP4a, try
`XESS_HEAP=0`.

`VK_EXT_descriptor_buffer` is hidden from D3D12 games with `XMX=true`, because the XeSS kernels can't use it.

## Staying current

[docs/SYNCING.md](docs/SYNCING.md) explains how to pull in changes from xess-xmx-linux.

## Uninstall

```sh
make uninstall              # if you used make install
sudo pacman -Rns xmxer      # if you used make pkgbuild
rm -rf ~/.cache/xess-xmx    # compiled kernels
```

## Credits and license

Based on [xess-xmx-linux](https://github.com/HHHHanasak1/xess-xmx-linux) by HHHHanasak1.

xmxer is under the [Unabandon Public License](LICENSE.md).

The third party licenses:

- xess-xmx-linux (`common/`, `layer/`, `controllib/`, `tools/`, `shim/src/dll/`):
  [MIT](https://github.com/HHHHanasak1/xess-xmx-linux/?tab=License-1-ov-file)
- [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) (`layer/third_party/blake3/`):
  [CC0](layer/third_party/blake3/LICENSE_CC0) or [Apache 2.0](layer/third_party/blake3/LICENSE_A2)
- [dxvk-igdext](https://github.com/GameTechDev/dxvk-igdext) (`shim/`): [MIT](shim/LICENSE.md),
  [third party notices](shim/dxvk-igdext_third-party-programs.md)
