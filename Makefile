CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -Wno-format-truncation

.PHONY: all ctl layer shim controllib dist install uninstall pkgbuild test check-layer-deps test-layer clean

all: ctl layer

ctl: tools/cm-compile.sh tools/get-igc.sh tools/embed_scripts.py tools/xmxer.c layer/gpu-ids.txt layer/src/layouts.h
	python3 tools/embed_scripts.py
	mkdir -p out
	$(CC) $(CFLAGS) -DXMXER_VERSION="\"$$(sh tools/version.sh)\"" $(if $(VULKAN_HEADERS),-I$(VULKAN_HEADERS)/include) -o out/xmxer tools/xmxer.c -ldl

check-layer-deps:
	@command -v glslangValidator >/dev/null 2>&1 || { \
		echo "ERROR: glslangValidator not found (Arch/CachyOS: sudo pacman -S glslang)"; exit 1; }
	@if [ -n "$(VULKAN_HEADERS)" ]; then \
		test -f "$(VULKAN_HEADERS)/include/vulkan/vulkan.h" || { \
			echo "ERROR: $(VULKAN_HEADERS)/include/vulkan/vulkan.h not found"; exit 1; }; \
	else \
		test -f /usr/include/vulkan/vulkan.h || { \
			echo "ERROR: /usr/include/vulkan/vulkan.h not found (Arch/CachyOS: sudo pacman -S vulkan-headers, or set VULKAN_HEADERS=...)"; exit 1; }; \
	fi

layer: check-layer-deps
	bash layer/build.sh layer/out

shim:
	cmake -S shim -B shim/build-mingw -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(CURDIR)/shim/toolchain-mingw64.cmake" -DCMAKE_BUILD_TYPE=Release
	cmake --build shim/build-mingw

controllib:
	x86_64-w64-mingw32-gcc -O2 -shared -static -o controllib/ControlLib.dll controllib/ControlLib.c -ldxgi -ldxguid

# everything install.sh needs, in one folder
dist: all shim controllib
	mkdir -p out/dist/tools
	cp install.sh out/xmxer layer/out/libVkLayer_xess_xmx.so shim/build-mingw/igdext64.dll controllib/ControlLib.dll out/dist/
	cp tools/cm-compile.sh tools/get-igc.sh out/dist/tools/

# for the current user, no root needed
install: dist
	bash out/dist/install.sh

uninstall:
	bash install.sh uninstall

pkgbuild:
	cd packaging && XMX_SRC_DIR="$(CURDIR)" makepkg -fsi

test:
	mkdir -p out
	$(CC) $(CFLAGS) -fPIC -shared -o out/libshim_test.so layer/src/shim.c -lpthread -ldl
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Ilayer/src -o out/test_shim tools/test_shim.c -Lout -lshim_test -Wl,-rpath,'$$ORIGIN'
	./out/test_shim

test-layer: layer
	mkdir -p out
	$(CC) $(CFLAGS) -D_GNU_SOURCE $(if $(VULKAN_HEADERS),-I$(VULKAN_HEADERS)/include) -o out/test_layer tools/test_layer.c -lvulkan -ldl
	sh tools/test_layer.sh

clean:
	rm -rf out layer/out shim/build-mingw controllib/ControlLib.dll tools/embedded_scripts.h
