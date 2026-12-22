/* xmxer.c - Single-binary interactive & CLI manager for xmxer.
 * Supports: install, uninstall, status, logs, restore, clear-cache.
 * No shell setup script required. Pure C11 / POSIX. */
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "embedded_scripts.h"

static const char *
xdg_data_home(char *buf, size_t len)
{
   const char *e = getenv("XDG_DATA_HOME");
   if (e && e[0] == '/') {
      snprintf(buf, len, "%s", e);
      return buf;
   }
   const char *h = getenv("HOME");
   snprintf(buf, len, "%s/.local/share", h && h[0] ? h : "/tmp");
   return buf;
}

static const char *
xdg_cache_home(char *buf, size_t len)
{
   const char *e = getenv("XDG_CACHE_HOME");
   if (e && e[0] == '/') {
      snprintf(buf, len, "%s", e);
      return buf;
   }
   const char *h = getenv("HOME");
   snprintf(buf, len, "%s/.cache", h && h[0] ? h : "/tmp");
   return buf;
}

static void
self_dir(char *buf, size_t len)
{
   ssize_t n = readlink("/proc/self/exe", buf, len - 1);
   if (n <= 0) {
      snprintf(buf, len, ".");
      return;
   }
   buf[n] = 0;
   char *s = strrchr(buf, '/');
   if (s)
      *s = 0;
   else
      snprintf(buf, len, ".");
}

static int
mkdir_p(const char *path)
{
   char tmp[1024];
   snprintf(tmp, sizeof(tmp), "%s", path);
   for (char *p = tmp + 1; *p; p++) {
      if (*p == '/') {
         *p = 0;
         if (mkdir(tmp, 0755) && errno != EEXIST)
            return -1;
         *p = '/';
      }
   }
   return (mkdir(tmp, 0755) == 0 || errno == EEXIST) ? 0 : -1;
}

static int
copy_file(const char *src, const char *dst, mode_t mode)
{
   int in = open(src, O_RDONLY);
   if (in < 0)
      return -1;
   int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode);
   if (out < 0) {
      close(in);
      return -1;
   }
   char buf[65536];
   int ok = 0;
   for (;;) {
      ssize_t r = read(in, buf, sizeof(buf));
      if (r < 0) {
         if (errno == EINTR) continue;
         ok = -1;
         break;
      }
      if (r == 0)
         break;
      ssize_t off = 0;
      while (off < r) {
         ssize_t w = write(out, buf + off, (size_t)(r - off));
         if (w < 0) {
            if (errno == EINTR) continue;
            ok = -1;
            break;
         }
         off += w;
      }
      if (ok < 0)
         break;
   }
   close(in);
   if (close(out) != 0)
      ok = -1;
   return ok;
}


static int
write_bytes(const char *dst, const unsigned char *data, size_t len, mode_t mode)
{
   int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode);
   if (out < 0)
      return -1;
   size_t off = 0;
   while (off < len) {
      ssize_t w = write(out, data + off, len - off);
      if (w < 0) {
         if (errno == EINTR) continue;
         close(out);
         return -1;
      }
      off += (size_t)w;
   }
   return close(out);
}

static int
remove_tree(const char *path)
{
   struct stat st;
   if (lstat(path, &st) != 0)
      return 0;
   if (S_ISDIR(st.st_mode)) {
      DIR *d = opendir(path);
      if (d) {
         struct dirent *e;
         while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
               continue;
            char sub[1536];
            snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
            remove_tree(sub);
         }
         closedir(d);
      }
      return rmdir(path);
   }
   return unlink(path);
}

static int
copy_tree(const char *src, const char *dst)
{
   struct stat st;
   if (stat(src, &st) != 0)
      return -1;
   if (S_ISDIR(st.st_mode)) {
      if (mkdir_p(dst) != 0)
         return -1;
      DIR *d = opendir(src);
      if (!d)
         return -1;
      struct dirent *e;
      int rc = 0;
      while ((e = readdir(d))) {
         if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
         char s[1536], t[1536];
         snprintf(s, sizeof(s), "%s/%s", src, e->d_name);
         snprintf(t, sizeof(t), "%s/%s", dst, e->d_name);
         if (copy_tree(s, t) != 0)
            rc = -1;
      }
      closedir(d);
      return rc;
   }
   return copy_file(src, dst, st.st_mode & 0777);
}

static int
restore_stock_dir(const char *dir)
{
   char stock[1536], dst[1536], marker[1536];
   snprintf(stock, sizeof(stock), "%s/igdext64.dll.stock", dir);
   if (access(stock, F_OK) != 0)
      return 0;
   snprintf(dst, sizeof(dst), "%s/igdext64.dll", dir);
   int restored = (rename(stock, dst) == 0) ? 1 : 0;
   snprintf(marker, sizeof(marker), "%s/.made-by-xess-xmx", dir);
   if (access(marker, F_OK) == 0) {
      unlink(marker);
      rmdir(dir);
   }
   return restored;
}

static int
restore_prefix(const char *pfx)
{
   char s32[1280], dl[1400], dc[1400];
   snprintf(s32, sizeof(s32), "%s/drive_c/windows/system32", pfx);
   snprintf(dl, sizeof(dl), "%s/driverstore/filerepository/igd_faux.inf_1", s32);
   snprintf(dc, sizeof(dc), "%s/DriverStore/FileRepository/igd_faux.inf_1", s32);
   int r = restore_stock_dir(dc) + restore_stock_dir(dl) + restore_stock_dir(s32);
   char cstock[1536], cdst[1536];
   snprintf(cstock, sizeof(cstock), "%s/ControlLib.dll.stock", s32);
   if (access(cstock, F_OK) == 0) {
      snprintf(cdst, sizeof(cdst), "%s/ControlLib.dll", s32);
      if (rename(cstock, cdst) == 0)
         r++;
   }
   return r;
}

static void
for_each_steam_prefix(void (*fn)(const char *appid, const char *pfx, void *ctx), void *ctx)
{
   const char *home = getenv("HOME");
   if (!home)
      return;
   const char *roots[] = {
      ".local/share/Steam/steamapps/compatdata",
      ".steam/steam/steamapps/compatdata",
      ".steam/root/steamapps/compatdata",
      ".steam/debian-installation/steamapps/compatdata",
   };
   char seen_real[16][512];
   int nseen = 0;
   for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
      char cd[1024], rp[512];
      snprintf(cd, sizeof(cd), "%s/%s", home, roots[i]);
      if (!realpath(cd, rp))
         continue;
      int dup = 0;
      for (int j = 0; j < nseen; j++)
         if (!strcmp(seen_real[j], rp))
            dup = 1;
      if (dup)
         continue;
      if (nseen < 16)
         snprintf(seen_real[nseen++], sizeof(seen_real[0]), "%s", rp);
      DIR *d = opendir(rp);
      if (!d)
         continue;
      struct dirent *e;
      while ((e = readdir(d))) {
         if (e->d_name[0] == '.')
            continue;
         char pfx[1280];
         snprintf(pfx, sizeof(pfx), "%s/%s/pfx", rp, e->d_name);
         struct stat st;
         if (stat(pfx, &st) == 0 && S_ISDIR(st.st_mode))
            fn(e->d_name, pfx, ctx);
      }
      closedir(d);
   }
}

static void
cb_restore(const char *appid, const char *pfx, void *ctx)
{
   int *count = (int *)ctx;
   int r = restore_prefix(pfx);
   if (r > 0) {
      printf("  restored %d stock DLL(s) in AppID %s\n", r, appid);
      *count += r;
   }
}

static void
cb_logs(const char *appid, const char *pfx, void *ctx)
{
   int *found = (int *)ctx;
   char status[1400], canary[1400];
   snprintf(status, sizeof(status), "%s/drive_c/igdext_kernels/status.txt", pfx);
   snprintf(canary, sizeof(canary), "%s/drive_c/igdext_kernels/anv_canary", pfx);
   if (access(status, R_OK) == 0) {
      char line[256] = "";
      FILE *f = fopen(status, "r");
      if (f) {
         if (!fgets(line, sizeof(line), f))
            line[0] = 0;
         fclose(f);
      }
      size_t l = strlen(line);
      while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
         line[--l] = 0;
      printf("  AppID %-10s : %s\n", appid, line);
      (*found)++;
   } else if (access(canary, F_OK) == 0) {
      printf("  AppID %-10s : ACTIVE (anv_canary present)\n", appid);
      (*found)++;
   }
}

static int
write_manifest(const char *layer_dir, const char *so_path)
{
   if (mkdir_p(layer_dir) != 0)
      return -1;
   char path[1280];
   snprintf(path, sizeof(path), "%s/VkLayer_xess_xmx.json", layer_dir);
   FILE *f = fopen(path, "w");
   if (!f)
      return -1;
   fprintf(f,
           "{\n"
           "  \"file_format_version\": \"1.2.0\",\n"
           "  \"layer\": {\n"
           "    \"name\": \"VK_LAYER_XESS_xmx\",\n"
           "    \"type\": \"GLOBAL\",\n"
           "    \"library_path\": \"%s\",\n"
           "    \"api_version\": \"1.4.0\",\n"
           "    \"implementation_version\": \"1\",\n"
           "    \"description\": \"XeSS XMX kernels on an unpatched ANV (set XMX=true to enable)\",\n"
           "    \"functions\": {\n"
           "      \"vkGetInstanceProcAddr\": \"xmx_GetInstanceProcAddr\",\n"
           "      \"vkGetDeviceProcAddr\": \"xmx_GetDeviceProcAddr\",\n"
           "      \"vkNegotiateLoaderLayerInterfaceVersion\": \"xmx_NegotiateLoaderLayerInterfaceVersion\"\n"
           "    },\n"
           "    \"disable_environment\": { \"XMX_DISABLE\": \"1\" }\n"
           "  }\n"
           "}\n",
           so_path);
   return fclose(f);
}

static int
cmd_install(void)
{
   char data[768], dest[1024], layer_dir[1024], sdir[768], so_dst[1280];
   xdg_data_home(data, sizeof(data));
   snprintf(dest, sizeof(dest), "%s/xess-xmx", data);
   snprintf(layer_dir, sizeof(layer_dir), "%s/vulkan/implicit_layer.d", data);
   snprintf(so_dst, sizeof(so_dst), "%s/libVkLayer_xess_xmx.so", dest);
   self_dir(sdir, sizeof(sdir));

   printf("Installing xmxer into %s ...\n", dest);
   if (mkdir_p(dest) != 0) {
      perror("mkdir");
      return 1;
   }
   char tools_dst[1100];
   snprintf(tools_dst, sizeof(tools_dst), "%s/tools", dest);
   mkdir_p(tools_dst);

   /* Locate libVkLayer_xess_xmx.so (next to binary, in ../layer/out, or /usr/lib) */
   const char *so_cands[] = {
      "libVkLayer_xess_xmx.so",
      "../layer/out/libVkLayer_xess_xmx.so",
      "layer/out/libVkLayer_xess_xmx.so",
      "/usr/lib/libVkLayer_xess_xmx.so",
   };
   char src[1280];
   int found_so = 0;
   for (size_t i = 0; i < sizeof(so_cands) / sizeof(so_cands[0]); i++) {
      if (so_cands[i][0] == '/')
         snprintf(src, sizeof(src), "%s", so_cands[i]);
      else
         snprintf(src, sizeof(src), "%s/%s", sdir, so_cands[i]);
      if (access(src, R_OK) == 0) {
         if (strcmp(src, so_dst) != 0 && copy_file(src, so_dst, 0755) != 0) {
            perror("copy libVkLayer_xess_xmx.so");
            return 1;
         }
         printf("  [ok] libVkLayer_xess_xmx.so <- %s\n", src);
         found_so = 1;
         break;
      }
   }
   if (!found_so) {
      fprintf(stderr, "  [!] libVkLayer_xess_xmx.so not found next to xmxer.\n"
                      "      Build it with 'make layer' or install the .pkg.tar.zst package first.\n");
      return 1;
   }

   /* Install embedded tools/cm-compile.sh & tools/get-igc.sh (prefer disk copy if present) */
   {
      char dst_cm[1280], dst_igc[1280];
      snprintf(dst_cm, sizeof(dst_cm), "%s/tools/cm-compile.sh", dest);
      snprintf(dst_igc, sizeof(dst_igc), "%s/tools/get-igc.sh", dest);
      if (write_bytes(dst_cm, g_embed_cm_compile_sh, g_embed_cm_compile_sh_len, 0755) == 0)
         printf("  [ok] tools/cm-compile.sh (embedded)\n");
      if (write_bytes(dst_igc, g_embed_get_igc_sh, g_embed_get_igc_sh_len, 0755) == 0)
         printf("  [ok] tools/get-igc.sh (embedded)\n");
   }

   /* Copy igdext64.dll if present */
   const char *dll_cands[] = { "igdext64.dll", "../igdext64.dll", "../shim/igdext64.dll",
                               "/usr/share/xess-xmx/igdext64.dll" };
   int found_dll = 0;
   for (size_t i = 0; i < sizeof(dll_cands) / sizeof(dll_cands[0]); i++) {
      if (dll_cands[i][0] == '/')
         snprintf(src, sizeof(src), "%s", dll_cands[i]);
      else
         snprintf(src, sizeof(src), "%s/%s", sdir, dll_cands[i]);
      if (access(src, R_OK) == 0) {
         char dst[1280];
         snprintf(dst, sizeof(dst), "%s/igdext64.dll", dest);
         if (strcmp(src, dst) != 0)
            copy_file(src, dst, 0644);
         printf("  [ok] igdext64.dll\n");
         found_dll = 1;
         break;
      }
   }
   if (!found_dll)
      printf("  [!] igdext64.dll not bundled yet — place it at %s/igdext64.dll\n", dest);

   /* Copy ControlLib.dll if present (optional: enables XeFG=2x..8x MFG override) */
   const char *ctl_cands[] = { "ControlLib.dll", "../ControlLib.dll", "../controllib/ControlLib.dll",
                               "/usr/share/xess-xmx/ControlLib.dll" };
   for (size_t i = 0; i < sizeof(ctl_cands) / sizeof(ctl_cands[0]); i++) {
      if (ctl_cands[i][0] == '/')
         snprintf(src, sizeof(src), "%s", ctl_cands[i]);
      else
         snprintf(src, sizeof(src), "%s/%s", sdir, ctl_cands[i]);
      if (access(src, R_OK) == 0) {
         char dst[1280];
         snprintf(dst, sizeof(dst), "%s/ControlLib.dll", dest);
         if (strcmp(src, dst) != 0)
            copy_file(src, dst, 0644);
         printf("  [ok] ControlLib.dll (XeFG MFG override)\n");
         break;
      }
   }

   /* Copy igc/ if present */
   int found_igc = 0;
   const char *igc_cands[] = { "igc", "../igc", "/usr/share/xess-xmx/igc" };
   for (size_t i = 0; i < sizeof(igc_cands) / sizeof(igc_cands[0]); i++) {
      if (igc_cands[i][0] == '/')
         snprintf(src, sizeof(src), "%s", igc_cands[i]);
      else
         snprintf(src, sizeof(src), "%s/%s", sdir, igc_cands[i]);
      struct stat st;
      if (stat(src, &st) == 0 && S_ISDIR(st.st_mode)) {
         char dst[1280];
         snprintf(dst, sizeof(dst), "%s/igc", dest);
         if (strcmp(src, dst) != 0) {
            remove_tree(dst);
            copy_tree(src, dst);
         }
         printf("  [ok] igc/\n");
         found_igc = 1;
         break;
      }
   }
   if (!found_igc)
      printf("  [!] igc/ not bundled yet — run 'xmxer fetch' to download IGC 2.10.10 + ocloc (~95 MB)\n");

   if (write_manifest(layer_dir, so_dst) != 0) {
      perror("write manifest");
      return 1;
   }
   printf("  [ok] %s/VkLayer_xess_xmx.json\n", layer_dir);
   printf("\nDone! Set Steam launch option:  XMX=true %%command%%\n");
   printf("Remove XMX=true to automatically restore any backed-up .stock DLL.\n");
   return 0;
}

static int
cmd_fetch(void)
{
   char data[768], dest[1024], tools_dst[1100], script[1280], p[1280];
   xdg_data_home(data, sizeof(data));
   snprintf(dest, sizeof(dest), "%s/xess-xmx", data);
   snprintf(tools_dst, sizeof(tools_dst), "%s/tools", dest);
   snprintf(script, sizeof(script), "%s/get-igc.sh", tools_dst);

   if (mkdir_p(tools_dst) != 0) {
      perror("mkdir");
      return 1;
   }
   if (write_bytes(script, g_embed_get_igc_sh, g_embed_get_igc_sh_len, 0755) != 0) {
      perror("write get-igc.sh");
      return 1;
   }
   printf("Fetching pinned IGC 2.10.10 + ocloc 25.18.33578.6 into %s/igc ...\n", dest);
   char cmd[2400];
   snprintf(cmd, sizeof(cmd), "bash '%s' '%s'", script, dest);
   int rc = system(cmd);
   if (rc != 0) {
      fprintf(stderr, "xmxer fetch: get-igc.sh failed (check internet, curl, ar/binutils, and tar).\n");
      return 1;
   }
   snprintf(p, sizeof(p), "%s/igdext64.dll", dest);
   if (access(p, R_OK) != 0)
      printf("  [!] igdext64.dll missing — place it at %s\n", p);
   snprintf(p, sizeof(p), "%s/ControlLib.dll", dest);
   if (access(p, R_OK) != 0)
      printf("  [i] ControlLib.dll missing (optional, needed for XeFG=2x..8x MFG) — place it at %s\n", p);
   return 0;
}

static int
cmd_restore(void)
{
   printf("Scanning Steam prefixes for backed-up igdext64.dll.stock ...\n");
   int count = 0;
   for_each_steam_prefix(cb_restore, &count);
   if (count == 0)
      printf("  No .stock backups found.\n");
   return 0;
}

static int
cmd_uninstall(void)
{
   char data[768], dest[1024], manifest[1280];
   xdg_data_home(data, sizeof(data));
   snprintf(dest, sizeof(dest), "%s/xess-xmx", data);
   snprintf(manifest, sizeof(manifest), "%s/vulkan/implicit_layer.d/VkLayer_xess_xmx.json", data);

   cmd_restore();
   if (unlink(manifest) == 0)
      printf("Removed %s\n", manifest);
   if (access(dest, F_OK) == 0) {
      remove_tree(dest);
      printf("Removed %s\n", dest);
   }
   printf("Uninstall complete.\n");
   return 0;
}

static void
detect_intel_gpus(void)
{
   DIR *d = opendir("/sys/class/drm");
   if (!d) {
      printf("  GPU detection: /sys/class/drm unavailable\n");
      return;
   }
   struct dirent *e;
   int found = 0;
   while ((e = readdir(d))) {
      if (strncmp(e->d_name, "renderD", 7) != 0)
         continue;
      char vp[512], dp[512], ven[32] = "", dev[32] = "";
      snprintf(vp, sizeof(vp), "/sys/class/drm/%s/device/vendor", e->d_name);
      snprintf(dp, sizeof(dp), "/sys/class/drm/%s/device/device", e->d_name);
      FILE *fv = fopen(vp, "r"), *fd = fopen(dp, "r");
      if (fv && fgets(ven, sizeof(ven), fv))
         ven[strcspn(ven, "\r\n")] = 0;
      if (fd && fgets(dev, sizeof(dev), fd))
         dev[strcspn(dev, "\r\n")] = 0;
      if (fv) fclose(fv);
      if (fd) fclose(fd);
      if (!strcasecmp(ven, "0x8086")) {
         printf("  Intel GPU (%s): PCI ID %s\n", e->d_name, dev);
         found = 1;
      }
   }
   closedir(d);
   if (!found)
      printf("  No Intel GPU detected under /sys/class/drm\n");
}

static int
cmd_status(void)
{
   char data[768], cache[768], dest[1024], manifest[1280], kdir[1024], p[1280];
   xdg_data_home(data, sizeof(data));
   xdg_cache_home(cache, sizeof(cache));
   snprintf(dest, sizeof(dest), "%s/xess-xmx", data);
   snprintf(manifest, sizeof(manifest), "%s/vulkan/implicit_layer.d/VkLayer_xess_xmx.json", data);
   snprintf(kdir, sizeof(kdir), "%s/xess-xmx/kernels", cache);

   printf("=== xmxer status ===\n");
   printf("  Manifest : %s (%s)\n", manifest, access(manifest, R_OK) == 0 ? "installed" : "missing");
   snprintf(p, sizeof(p), "%s/libVkLayer_xess_xmx.so", dest);
   printf("  Layer SO : %s (%s)\n", p, access(p, R_OK) == 0 ? "ok" : "missing");
   snprintf(p, sizeof(p), "%s/igdext64.dll", dest);
   printf("  Shim DLL : %s (%s)\n", p, access(p, R_OK) == 0 ? "ok" : "missing");
   snprintf(p, sizeof(p), "%s/ControlLib.dll", dest);
   printf("  MFG DLL  : %s (%s)\n", p, access(p, R_OK) == 0 ? "ok" : "optional - needed for XeFG=2x..8x");
   snprintf(p, sizeof(p), "%s/tools/cm-compile.sh", dest);
   printf("  Compiler : %s (%s)\n", p, access(p, X_OK) == 0 ? "ok" : "missing");
   snprintf(p, sizeof(p), "%s/igc", dest);
   printf("  IGC dir  : %s (%s)\n", p, access(p, R_OK) == 0 ? "ok" : "missing");
   detect_intel_gpus();

   int nkern = 0;
   DIR *d = opendir(kdir);
   if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
         const char *dot = strrchr(e->d_name, '.');
         if (dot && (!strcmp(dot, ".cml") || !strcmp(dot, ".cmk")))
            nkern++;
      }
      closedir(d);
   }
   printf("  Cached kernels: %d (%s)\n", nkern, kdir);
   return 0;
}

static int
cmd_logs(void)
{
   char cache[768], logp[1024];
   xdg_cache_home(cache, sizeof(cache));
   snprintf(logp, sizeof(logp), "%s/xess-xmx/compile.log", cache);

   printf("=== Prefix status ===\n");
   int found = 0;
   for_each_steam_prefix(cb_logs, &found);
   if (!found)
      printf("  No status.txt or anv_canary files found in Steam prefixes yet.\n");

   printf("\n=== compile.log (%s) ===\n", logp);
   FILE *f = fopen(logp, "r");
   if (!f) {
      printf("  (no compile.log yet)\n");
      return 0;
   }
   /* Print last ~4 KiB */
   fseek(f, 0, SEEK_END);
   long sz = ftell(f);
   long off = sz > 4096 ? sz - 4096 : 0;
   fseek(f, off, SEEK_SET);
   char buf[4097];
   size_t r = fread(buf, 1, 4096, f);
   buf[r] = 0;
   fclose(f);
   printf("%s\n", buf);
   return 0;
}

static int
cmd_clear_cache(void)
{
   char cache[768], kdir[1024];
   xdg_cache_home(cache, sizeof(cache));
   snprintf(kdir, sizeof(kdir), "%s/xess-xmx/kernels", cache);
   if (remove_tree(kdir) == 0)
      printf("Cleared kernel cache: %s\n", kdir);
   else
      printf("Kernel cache already empty or missing: %s\n", kdir);
   return 0;
}

static void
menu(void)
{
   char line[64];
   for (;;) {
      printf("\n=== xmxer manager (xmxer) ===\n"
             "  1) Install layer (lsfg-vk style, enable with XMX=true)\n"
             "  2) Uninstall layer & restore .stock DLLs\n"
             "  3) Status & GPU check\n"
             "  4) View logs & prefix status\n"
             "  5) Restore .stock DLLs in Steam prefixes\n"
             "  6) Clear compiled kernel cache\n"
             "  7) Fetch IGC compiler & check DLLs (~95 MB)\n"
             "  0) Quit\n"
             "Select [0-7]: ");
      fflush(stdout);
      if (!fgets(line, sizeof(line), stdin))
         break;
      switch (line[0]) {
      case '1': cmd_install(); break;
      case '2': cmd_uninstall(); break;
      case '3': cmd_status(); break;
      case '4': cmd_logs(); break;
      case '5': cmd_restore(); break;
      case '6': cmd_clear_cache(); break;
      case '7': cmd_fetch(); break;
      case '0': case 'q': case 'Q': return;
      default: printf("Invalid option.\n"); break;
      }
   }
}

int
main(int argc, char **argv)
{
   if (argc < 2) {
      menu();
      return 0;
   }
   const char *cmd = argv[1];
   if (!strcmp(cmd, "install"))     return cmd_install();
   if (!strcmp(cmd, "uninstall"))   return cmd_uninstall();
   if (!strcmp(cmd, "status"))      return cmd_status();
   if (!strcmp(cmd, "logs"))        return cmd_logs();
   if (!strcmp(cmd, "restore"))     return cmd_restore();
   if (!strcmp(cmd, "clear-cache")) return cmd_clear_cache();
   if (!strcmp(cmd, "fetch"))       return cmd_fetch();
   fprintf(stderr, "Usage: %s [install|uninstall|status|logs|restore|clear-cache|fetch]\n", argv[0]);
   return 1;
}
