/* test_shim.c - Unit tests for XMX=true caching, XeFG/XeLL translation,
 * igdext64.dll + ControlLib.dll backup/restore, and stock-only fast path. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "shim.h"

static void
write_str(const char *path, const char *s)
{
   FILE *f = fopen(path, "w");
   assert(f != NULL);
   fputs(s, f);
   fclose(f);
}

static void
read_str(const char *path, char *buf, size_t n)
{
   FILE *f = fopen(path, "r");
   assert(f != NULL);
   size_t r = fread(buf, 1, n - 1, f);
   buf[r] = 0;
   fclose(f);
}

int
main(void)
{
   const char *pfx = "/tmp/xmx_unit_pfx";
   char self[512], dll[600], ctl[600], buf[128];

   assert(xmx_self_dir(self, sizeof(self)));
   snprintf(dll, sizeof(dll), "%s/igdext64.dll", self);
   snprintf(ctl, sizeof(ctl), "%s/ControlLib.dll", self);
   write_str(dll, "BUNDLED_XMX_SHIM_V2");
   write_str(ctl, "BUNDLED_CONTROLLIB_V1");

   int rc = system("rm -rf /tmp/xmx_unit_pfx && mkdir -p /tmp/xmx_unit_pfx/drive_c/windows/system32 /tmp/xmx_unit_pfx/drive_c/igdext_kernels");
   assert(rc == 0);
   write_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll", "ORIGINAL_STOCK_DLL");
   write_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/ControlLib.dll", "ORIGINAL_CONTROLLIB");

   /* Stock-only restore with NO .stock must return false and leave files untouched */
   assert(!xmx_shim_restore_stock_only(pfx));
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_STOCK_DLL") == 0);
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/ControlLib.dll", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_CONTROLLIB") == 0);

   /* Non-Proton safeguard: XMX=true without WINEPREFIX/STEAM_COMPAT_DATA_PATH stays off */
   unsetenv("WINEPREFIX");
   unsetenv("STEAM_COMPAT_DATA_PATH");
   unsetenv("XMX_FORCE_NON_PROTON");
   setenv("XMX", "true", 1);
   assert(!xmx_env_enabled());

   /* Test XeFG, XeLL, and queue override env var translation */
   unsetenv("XESS_FG");
   unsetenv("IGDEXT_XELL_CAP");
   unsetenv("IGDEXT_XELL_GPU");
   unsetenv("ANV_QUEUE_OVERRIDE");
   unsetenv("IGDEXT_XEFG_LATENCY_FRAMES");
   setenv("XeFG", "4x", 1);
   setenv("XeLL", "true", 1);
   setenv("XESS_LATENCY_FRAMES", "5", 1);

   /* Apply installs both igdext64.dll and ControlLib.dll + translates env vars */
   assert(xmx_shim_apply(pfx));
   assert(getenv("XESS_FG") && strcmp(getenv("XESS_FG"), "4") == 0);
   assert(getenv("IGDEXT_XELL_CAP") && strcmp(getenv("IGDEXT_XELL_CAP"), "auto") == 0);
   assert(getenv("IGDEXT_XELL_GPU") && strcmp(getenv("IGDEXT_XELL_GPU"), "1") == 0);
   assert(getenv("ANV_QUEUE_OVERRIDE") && strcmp(getenv("ANV_QUEUE_OVERRIDE"), "gc=4") == 0);
   assert(getenv("IGDEXT_XEFG_LATENCY_FRAMES") && strcmp(getenv("IGDEXT_XEFG_LATENCY_FRAMES"), "5") == 0);

   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll", buf, sizeof(buf));
   assert(strcmp(buf, "BUNDLED_XMX_SHIM_V2") == 0);
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll.stock", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_STOCK_DLL") == 0);
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/ControlLib.dll", buf, sizeof(buf));
   assert(strcmp(buf, "BUNDLED_CONTROLLIB_V1") == 0);
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/ControlLib.dll.stock", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_CONTROLLIB") == 0);

   /* Status output */
   xmx_status_write("/tmp/xmx_unit_pfx/drive_c/igdext_kernels", true, "XMX enabled (self-test passed)");
   read_str("/tmp/xmx_unit_pfx/drive_c/igdext_kernels/status.txt", buf, sizeof(buf));
   assert(strstr(buf, "ACTIVE: XMX enabled") != NULL);

   /* Stock-only restore brings back BOTH stock DLLs */
   assert(xmx_shim_restore_stock_only(pfx));
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_STOCK_DLL") == 0);
   read_str("/tmp/xmx_unit_pfx/drive_c/windows/system32/ControlLib.dll", buf, sizeof(buf));
   assert(strcmp(buf, "ORIGINAL_CONTROLLIB") == 0);

   /* No stock DLL, game killed: our copy must not be backed up as stock by the next version, and must go */
   const char *sys_dll = "/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll";
   const char *sys_stock = "/tmp/xmx_unit_pfx/drive_c/windows/system32/igdext64.dll.stock";
   unlink(sys_dll);
   assert(xmx_shim_apply(pfx));
   write_str(dll, "BUNDLED_XMX_SHIM_V3_NEWER");
   assert(xmx_shim_apply(pfx));
   assert(access(sys_stock, F_OK) != 0);
   assert(xmx_shim_restore_stock_only(pfx));
   assert(access(sys_dll, F_OK) != 0);

   /* Re-apply and let atexit() clean up */
   assert(xmx_shim_apply(pfx));
   unlink(dll);
   unlink(ctl);
   printf("test_shim: all assertions passed!\n");
   return 0;
}
