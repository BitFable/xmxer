CC ?= gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -Wno-format-truncation

.PHONY: all ctl layer pkgbuild test check-layer-deps test-layer clean

all: ctl layer

ctl: tools/cm-compile.sh tools/get-igc.sh tools/embed_scripts.py tools/xmxer.c
	python3 tools/embed_scripts.py
	mkdir -p out
	$(CC) $(CFLAGS) -o out/xmxer tools/xmxer.c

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

pkgbuild:
	cd packaging && XMX_SRC_DIR="$(CURDIR)" makepkg -fsi

test:
	mkdir -p out
	$(CC) $(CFLAGS) -fPIC -shared -o out/libshim_test.so layer/src/shim.c -lpthread -ldl
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Ilayer/src -o out/test_shim tools/test_shim.c -Lout -lshim_test -Wl,-rpath,'$$ORIGIN'
	./out/test_shim

test-layer: layer
	sh tools/test_layer.sh

clean:
	rm -rf out layer/out tools/embedded_scripts.h
