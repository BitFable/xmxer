/* xmxer.c - the xmxer command: "xmxer help" lists what it does.
 * No shell setup script required. Pure C11 / POSIX. */
#define _GNU_SOURCE

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <stdarg.h>
#include "embedded_scripts.h"

/* the layer's own list of Mesa versions, so that doctor cannot disagree with it */
#include "../layer/src/layouts.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#ifndef XMXER_VERSION
#define XMXER_VERSION "unknown"
#endif

/* where the pacman package puts its files (XMX_SYSROOT: a different root, for testing) */
#ifndef XMX_SYSROOT
#define XMX_SYSROOT ""
#endif
#define SYS_SO       XMX_SYSROOT "/usr/lib/libVkLayer_xess_xmx.so"
#define SYS_MANIFEST XMX_SYSROOT "/usr/share/vulkan/implicit_layer.d/VkLayer_xess_xmx.json"
#define SYS_SHARE    XMX_SYSROOT "/usr/share/xess-xmx"

/* ---- terminal output ---- */
static int g_color;

#define C(code) (g_color ? "\033[" code "m" : "")
#define RESET  C("0")
#define BOLD   C("1")
#define DIM    C("2")
#define RED    C("31")
#define GREEN  C("32")
#define YELLOW C("33")
#define BLUE   C("34")
#define CYAN   C("36")

enum mark { M_OK, M_WARN, M_BAD, M_INFO };

static void
put_mark(enum mark m)
{
   const char *c = m == M_OK ? GREEN : m == M_WARN ? YELLOW : m == M_BAD ? RED : BLUE;
   const char *g = m == M_OK ? "✓" : m == M_WARN ? "!" : m == M_BAD ? "✗" : "•";
   printf("  %s%s%s ", c, g, RESET);
}

__attribute__((format(printf, 2, 3))) static void
say(enum mark m, const char *fmt, ...)
{
   va_list ap;
   put_mark(m);
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   putchar('\n');
}

static void
row(enum mark m, const char *label, const char *value)
{
   put_mark(m);
   printf("%-10s %s%s%s\n", label, DIM, value, RESET);
}

static void
section(const char *title)
{
   printf("\n%s%s%s%s\n", BOLD, CYAN, title, RESET);
}

/* ---- which installation is in use ---- */
static int
system_layer_installed(void)
{
   return access(SYS_SO, R_OK) == 0 && access(SYS_MANIFEST, R_OK) == 0;
}

static int
system_compiler_installed(void)
{
   return access(SYS_SHARE "/igc/neo/bin", R_OK) == 0 && access(SYS_SHARE "/igc/igc", R_OK) == 0;
}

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

/* Files are written under a temporary name and renamed into place: a running game keeps the old library mapped (a
 * truncate would crash it), and a failed write leaves the installed file as it was. */
static int
write_bytes(const char *dst, const unsigned char *data, size_t len, mode_t mode)
{
   char tmp[PATH_MAX];
   int n = snprintf(tmp, sizeof(tmp), "%s.XXXXXX", dst);
   if (n < 0 || (size_t)n >= sizeof(tmp))
      return -1;
   int out = mkstemp(tmp);
   if (out < 0)
      return -1;
   size_t off = 0;
   while (off < len) {
      ssize_t w = write(out, data + off, len - off);
      if (w < 0) {
         if (errno == EINTR) continue;
         break;
      }
      off += (size_t)w;
   }
   int ok = off == len && fchmod(out, mode) == 0;
   if (close(out) != 0)
      ok = 0;
   if (ok && rename(tmp, dst) == 0)
      return 0;
   int saved = errno;
   unlink(tmp);
   errno = saved;
   return -1;
}

static int
copy_file(const char *src, const char *dst, mode_t mode)
{
   int in = open(src, O_RDONLY);
   if (in < 0)
      return -1;
   struct stat st;
   unsigned char *data = NULL;
   size_t got = 0;
   int rc = -1;
   if (fstat(in, &st) == 0 && (data = malloc((size_t)st.st_size + 1))) {
      while (got < (size_t)st.st_size) {
         ssize_t r = read(in, data + got, (size_t)st.st_size - got);
         if (r < 0 && errno == EINTR) continue;
         if (r <= 0) break;
         got += (size_t)r;
      }
      if (got == (size_t)st.st_size)
         rc = write_bytes(dst, data, got, mode);
   }
   free(data);
   close(in);
   return rc;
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

/* removes a DLL the layer added where there was none (<name>.xmx-added holds its size, see layer/src/shim.c) */
static int
remove_added(const char *dir, const char *name)
{
   char dst[1536], note[1600], marker[1536];
   snprintf(dst, sizeof(dst), "%s/%s", dir, name);
   snprintf(note, sizeof(note), "%s.xmx-added", dst);
   FILE *f = fopen(note, "r");
   if (!f)
      return 0;
   long long size = -1;
   struct stat st;
   int ours = fscanf(f, "%lld", &size) == 1 && stat(dst, &st) == 0 && (long long)st.st_size == size;
   fclose(f);
   if (!ours || unlink(dst) != 0)
      return 0;
   unlink(note);
   snprintf(marker, sizeof(marker), "%s/.made-by-xess-xmx", dir);
   if (unlink(marker) == 0)
      rmdir(dir);
   return 1;
}

static int
restore_stock_dir(const char *dir)
{
   char stock[1536], dst[1536], marker[1536];
   snprintf(stock, sizeof(stock), "%s/igdext64.dll.stock", dir);
   if (access(stock, F_OK) != 0)
      return remove_added(dir, "igdext64.dll");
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
   } else {
      r += remove_added(s32, "ControlLib.dll");
   }
   return r;
}

static void
for_each_steam_prefix(void (*fn)(const char *label, const char *pfx, void *ctx), void *ctx)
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
   char seen_real[16][PATH_MAX];
   int nseen = 0;
   for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
      char cd[1024], rp[PATH_MAX];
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
         char pfx[PATH_MAX + 300];
         snprintf(pfx, sizeof(pfx), "%s/%s/pfx", rp, e->d_name);
         struct stat st;
         if (stat(pfx, &st) == 0 && S_ISDIR(st.st_mode)) {
            char label[300];
            snprintf(label, sizeof(label), "Steam AppID %s", e->d_name);
            fn(label, pfx, ctx);
         }
      }
      closedir(d);
   }
}

static void
prefix_list_path(char *buf, size_t len)
{
   const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
   if (state && state[0] == '/')
      snprintf(buf, len, "%s/xmxer/prefixes", state);
   else
      snprintf(buf, len, "%s/.local/state/xmxer/prefixes", home ? home : "/tmp");
}

struct visit {
   void (*fn)(const char *label, const char *pfx, void *ctx);
   void *ctx;
   char **seen;
   size_t n;
};

/* calls v->fn once per prefix, however many names lead to it */
static void
visit_once(const char *label, const char *pfx, void *ctx)
{
   struct visit *v = ctx;
   char *real = realpath(pfx, NULL);
   if (!real)
      return;
   for (size_t i = 0; i < v->n; i++)
      if (!strcmp(v->seen[i], real)) {
         free(real);
         return;
      }
   char **grown = realloc(v->seen, (v->n + 1) * sizeof(*grown));
   if (grown) {
      v->seen = grown;
      v->seen[v->n++] = real;
   }
   v->fn(label, pfx, v->ctx);
   if (!grown)
      free(real);
}

/* Steam's prefixes, then the others the layer has noted (Faugus, Heroic, Lutris and so on) */
static void
for_each_prefix(void (*fn)(const char *label, const char *pfx, void *ctx), void *ctx)
{
   struct visit v = { fn, ctx, NULL, 0 };
   for_each_steam_prefix(visit_once, &v);
   char path[1024], line[PATH_MAX];
   prefix_list_path(path, sizeof(path));
   FILE *f = fopen(path, "r");
   if (f) {
      while (fgets(line, sizeof(line), f)) {
         line[strcspn(line, "\n")] = 0;
         if (line[0])
            visit_once(line, line, &v);
      }
      fclose(f);
   }
   for (size_t i = 0; i < v.n; i++)
      free(v.seen[i]);
   free(v.seen);
}

static void
cb_restore(const char *appid, const char *pfx, void *ctx)
{
   int *count = (int *)ctx;
   int r = restore_prefix(pfx);
   if (r > 0) {
      say(M_OK, "restored %d DLL(s) in %s", r, appid);
      *count += r;
   }
}

/* one line per XeSS part: did its kernels run on XMX since the last launch wrote status.txt? (note_ran) */
static void
show_ran(const char *pfx, const char *file, const char *what, time_t launched)
{
   char path[PATH_MAX + 64];
   struct stat st;
   snprintf(path, sizeof(path), "%s/drive_c/igdext_kernels/%s", pfx, file);
   if (stat(path, &st) != 0) {
      printf("    %-17s %snever seen on XMX%s\n", what, DIM, RESET);
   } else if (st.st_mtime >= launched) {
      printf("    %-17s %sran on XMX%s\n", what, GREEN, RESET);
   } else {
      char when[32];
      strftime(when, sizeof(when), "%Y-%m-%d %H:%M", localtime(&st.st_mtime));
      printf("    %-17s %snot in the last run (last on XMX %s)%s\n", what, YELLOW, when, RESET);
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
      say(strstr(line, "FALLBACK") ? M_WARN : M_OK, "%s\n    %s", appid, line);
      struct stat st;
      if (!strstr(line, "FALLBACK") && stat(status, &st) == 0) {
         show_ran(pfx, "ran_upscaling", "XeSS upscaling", st.st_mtime);
         show_ran(pfx, "ran_framegen", "Frame generation", st.st_mtime);
      }
      (*found)++;
   } else if (access(canary, F_OK) == 0) {
      say(M_OK, "%s\n    ACTIVE (anv_canary present)", appid);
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

/* files of an earlier per-user install: Vulkan and the layer prefer them over the package's */
static int
user_leftovers(void)
{
   char data[768], p[1280];
   xdg_data_home(data, sizeof(data));
   snprintf(p, sizeof(p), "%s/vulkan/implicit_layer.d/VkLayer_xess_xmx.json", data);
   if (access(p, F_OK) == 0)
      return 1;
   snprintf(p, sizeof(p), "%s/xess-xmx", data);
   if (access(p, F_OK) == 0)
      return 1;
   const char *h = getenv("HOME");
   snprintf(p, sizeof(p), "%s/.local/bin/xmxer", h ? h : "/tmp");
   return access(p, F_OK) == 0;
}

static void
warn_leftovers(void)
{
   say(M_WARN, "An older per-user copy exists and overrides the package.");
   printf("    Remove it with: %s/usr/bin/xmxer uninstall%s\n", BOLD, RESET);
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

   section("Install");
   if (system_layer_installed()) {
      say(M_OK, "Already installed system-wide by the package manager.");
      say(M_INFO, "Nothing was copied to your home directory.");
      if (!system_compiler_installed())
         say(M_WARN, "The package's compiler is missing; reinstall the package.");
      if (user_leftovers())
         warn_leftovers();
      printf("\n  Steam launch option:  %sXMX=true %%command%%%s\n", BOLD, RESET);
      return 0;
   }
   say(M_INFO, "Installing for this user into %s", dest);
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
         say(M_OK, "layer        %s", src);
         found_so = 1;
         break;
      }
   }
   if (!found_so) {
      say(M_BAD, "libVkLayer_xess_xmx.so not found next to xmxer.");
      printf("    Build it with 'make layer' or install the .pkg.tar.zst package.\n");
      return 1;
   }

   /* Install embedded tools/cm-compile.sh & tools/get-igc.sh (prefer disk copy if present) */
   {
      char dst_cm[1280], dst_igc[1280];
      snprintf(dst_cm, sizeof(dst_cm), "%s/tools/cm-compile.sh", dest);
      snprintf(dst_igc, sizeof(dst_igc), "%s/tools/get-igc.sh", dest);
      if (write_bytes(dst_cm, g_embed_cm_compile_sh, g_embed_cm_compile_sh_len, 0755) == 0)
         say(M_OK, "tools/cm-compile.sh");
      if (write_bytes(dst_igc, g_embed_get_igc_sh, g_embed_get_igc_sh_len, 0755) == 0)
         say(M_OK, "tools/get-igc.sh");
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
         if (strcmp(src, dst) != 0 && copy_file(src, dst, 0644) != 0) {
            say(M_BAD, "could not copy igdext64.dll: %s", strerror(errno));
            return 1;
         }
         say(M_OK, "igdext64.dll");
         found_dll = 1;
         break;
      }
   }
   if (!found_dll)
      say(M_WARN, "igdext64.dll not bundled; place it at %s/igdext64.dll", dest);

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
         if (strcmp(src, dst) != 0 && copy_file(src, dst, 0644) != 0) {
            say(M_BAD, "could not copy ControlLib.dll: %s", strerror(errno));
            return 1;
         }
         say(M_OK, "ControlLib.dll (multi-frame generation)");
         break;
      }
   }

   /* Copy igc/ if present */
   int found_igc = system_compiler_installed();
   if (found_igc)
      say(M_OK, "compiler     using %s/igc (not copied)", SYS_SHARE);
   const char *igc_cands[] = { "igc", "../igc" };
   for (size_t i = 0; !found_igc && i < sizeof(igc_cands) / sizeof(igc_cands[0]); i++) {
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
            if (copy_tree(src, dst) != 0) {
               remove_tree(dst);
               say(M_BAD, "could not copy the compiler (disk full?)");
               return 1;
            }
         }
         say(M_OK, "igc/");
         found_igc = 1;
         break;
      }
   }
   if (!found_igc)
      say(M_WARN, "compiler missing; run 'xmxer fetch' (~95 MB)");

   if (write_manifest(layer_dir, so_dst) != 0) {
      perror("write manifest");
      return 1;
   }
   say(M_OK, "manifest     %s/VkLayer_xess_xmx.json", layer_dir);
   printf("\n  Steam launch option:  %sXMX=true %%command%%%s\n", BOLD, RESET);
   printf("  %sRemove XMX=true to restore any backed-up .stock DLL.%s\n", DIM, RESET);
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

   section("Compiler");
   if (system_compiler_installed()) {
      say(M_OK, "Already provided by the package in %s/igc.", SYS_SHARE);
      say(M_INFO, "Nothing to download.");
      return 0;
   }

   if (mkdir_p(tools_dst) != 0) {
      perror("mkdir");
      return 1;
   }
   if (write_bytes(script, g_embed_get_igc_sh, g_embed_get_igc_sh_len, 0755) != 0) {
      perror("write get-igc.sh");
      return 1;
   }
   say(M_INFO, "Fetching IGC 2.10.10 + ocloc into %s/igc", dest);
   fflush(stdout);
   /* no shell in between: a path with a quote in it must not become a command */
   int status = -1;
   pid_t pid = fork();
   if (pid == 0) {
      execlp("bash", "bash", script, dest, (char *)NULL);
      _exit(127);
   }
   if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      fprintf(stderr, "xmxer fetch: get-igc.sh failed (check internet, curl, ar/binutils, and tar).\n");
      return 1;
   }
   snprintf(p, sizeof(p), "%s/igdext64.dll", dest);
   if (access(p, R_OK) != 0 && access(SYS_SHARE "/igdext64.dll", R_OK) != 0)
      say(M_WARN, "igdext64.dll missing; place it at %s", p);
   snprintf(p, sizeof(p), "%s/ControlLib.dll", dest);
   if (access(p, R_OK) != 0)
      say(M_INFO, "ControlLib.dll missing (optional, for XeFG=2x..8x); place it at %s", p);
   return 0;
}

static int
cmd_restore(void)
{
   section("Restore .stock DLLs");
   int count = 0;
   for_each_prefix(cb_restore, &count);
   if (count == 0)
      say(M_INFO, "Nothing to restore.");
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
   char list[1024];
   prefix_list_path(list, sizeof(list));
   unlink(list);
   if (unlink(manifest) == 0)
      say(M_OK, "removed %s", manifest);
   if (access(dest, F_OK) == 0) {
      remove_tree(dest);
      say(M_OK, "removed %s", dest);
   }
   if (system_layer_installed()) {
      const char *h = getenv("HOME");
      char bin[1280];
      snprintf(bin, sizeof(bin), "%s/.local/bin/xmxer", h ? h : "/tmp");
      if (unlink(bin) == 0)
         say(M_OK, "removed %s", bin);
      say(M_INFO, "The system package is still installed: sudo pacman -Rns xmxer");
   } else {
      say(M_OK, "Uninstall complete.");
   }
   return 0;
}

/* "xe2", "xe3" or NULL, from layer/gpu-ids.txt ("<generation> <PCI id>" lines) */
static const char *
gpu_generation(unsigned id)
{
   const char *p = (const char *)g_embed_gpu_ids, *end = p + g_embed_gpu_ids_len;
   while (p < end) {
      const char *nl = memchr(p, '\n', (size_t)(end - p));
      size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
      unsigned listed;
      char line[64];
      if (len < sizeof(line)) {
         memcpy(line, p, len);
         line[len] = 0;
         if (!strncmp(line, "xe", 2) && sscanf(line + 3, "%x", &listed) == 1 && listed == id)
            return line[2] == '2' ? "Xe2" : "Xe3";
      }
      p += len + 1;
   }
   return NULL;
}

/* prints a line per Intel GPU; returns how many of them the layer supports */
static int
check_gpu(void)
{
   DIR *d = opendir("/sys/class/drm");
   if (!d) {
      say(M_WARN, "GPU: /sys/class/drm unavailable");
      return 0;
   }
   struct dirent *e;
   int intel = 0, supported = 0;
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
      if (strcasecmp(ven, "0x8086"))
         continue;
      intel++;
      const char *gen = gpu_generation((unsigned)strtoul(dev, NULL, 16));
      if (gen) {
         say(M_OK, "GPU        Intel %s, %s", dev, gen);
         supported++;
      } else {
         say(M_WARN, "GPU        Intel %s is not Xe2 or Xe3, XeSS stays on DP4a on it", dev);
      }
   }
   closedir(d);
   if (!intel)
      say(M_BAD, "GPU        no Intel GPU found");
   return supported;
}

/* prints the Mesa version the Intel GPU runs on; returns 1 if the layer supports it */
static int
check_mesa(void)
{
   /* the layer is not wanted in this process */
   setenv("XMX_DISABLE", "1", 1);
   void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
   if (!lib) {
      say(M_BAD, "Mesa       libvulkan.so.1 not found; install the Vulkan loader");
      return 0;
   }
   PFN_vkGetInstanceProcAddr gipa;
   *(void **)&gipa = dlsym(lib, "vkGetInstanceProcAddr");
   PFN_vkCreateInstance create = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
   VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2 };
   VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
   VkInstance inst = VK_NULL_HANDLE;
   if (!create || create(&ci, NULL, &inst) != VK_SUCCESS) {
      say(M_BAD, "Mesa       Vulkan does not start; check with vulkaninfo");
      return 0;
   }
   PFN_vkEnumeratePhysicalDevices enumerate =
      (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
   PFN_vkGetPhysicalDeviceProperties2 props =
      (PFN_vkGetPhysicalDeviceProperties2)gipa(inst, "vkGetPhysicalDeviceProperties2");
   PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");
   VkPhysicalDevice phys[16];
   uint32_t n = 16;
   int found = 0, ok = 0;
   if (enumerate(inst, &n, phys) < 0)
      n = 0;
   for (uint32_t i = 0; i < n; i++) {
      VkPhysicalDeviceDriverProperties drv = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
      VkPhysicalDeviceProperties2 p = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &drv };
      props(phys[i], &p);
      if (p.properties.vendorID != 0x8086 || drv.driverID != VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA)
         continue;
      found = 1;
      if (anv_layout_for(drv.driverInfo)) {
         say(M_OK, "Mesa       %s", drv.driverInfo);
         ok = 1;
      } else {
         say(M_BAD, "Mesa       %s is not supported; use 26.1, 26.3 or 27.0", drv.driverInfo);
      }
   }
   destroy(inst, NULL);
   if (!found)
      say(M_BAD, "Mesa       no Intel GPU on Mesa's Vulkan driver; install vulkan-intel / mesa-vulkan-drivers");
   return ok;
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

   int sys = system_layer_installed();
   const char *base = sys ? SYS_SHARE : dest;

   section("Installation");
   if (sys)
      say(M_OK, "system package");
   else if (access(manifest, R_OK) == 0)
      say(M_OK, "this user only");
   else
      say(M_BAD, "not installed (run 'xmxer install')");
   if (sys && user_leftovers())
      warn_leftovers();

   section("Components");
   const char *m = sys ? SYS_MANIFEST : manifest;
   row(access(m, R_OK) == 0 ? M_OK : M_BAD, "Manifest", m);
   snprintf(p, sizeof(p), "%s/libVkLayer_xess_xmx.so", dest);
   const char *so = sys ? SYS_SO : p;
   row(access(so, R_OK) == 0 ? M_OK : M_BAD, "Layer", so);
   snprintf(p, sizeof(p), "%s/igdext64.dll", base);
   row(access(p, R_OK) == 0 ? M_OK : M_BAD, "Shim DLL", p);
   snprintf(p, sizeof(p), "%s/ControlLib.dll", base);
   row(access(p, R_OK) == 0 ? M_OK : M_INFO, "MFG DLL", p);
   snprintf(p, sizeof(p), "%s/tools/cm-compile.sh", base);
   row(access(p, X_OK) == 0 ? M_OK : M_BAD, "Script", p);
   snprintf(p, sizeof(p), "%s/igc", system_compiler_installed() ? SYS_SHARE : dest);
   row(access(p, R_OK) == 0 ? M_OK : M_BAD, "Compiler", p);

   section("Hardware");
   check_gpu();
   check_mesa();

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
   section("Cache");
   say(M_INFO, "%d compiled kernel(s) in %s", nkern, kdir);
   return 0;
}

static int
cmd_logs(void)
{
   char cache[768], logp[1024];
   xdg_cache_home(cache, sizeof(cache));
   snprintf(logp, sizeof(logp), "%s/xess-xmx/compile.log", cache);

   section("Games");
   int found = 0;
   for_each_prefix(cb_logs, &found);
   if (!found)
      say(M_INFO, "Nothing recorded yet. Run a game with XMX=true first.");

   section("Compile log");
   printf("  %s%s%s\n", DIM, logp, RESET);
   FILE *f = fopen(logp, "r");
   if (!f) {
      say(M_INFO, "No compile log yet.");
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

struct doctor {
   int games, problems;
};

static void
cb_doctor(const char *label, const char *pfx, void *ctx)
{
   struct doctor *doc = ctx;
   char path[PATH_MAX + 64], line[300] = "";
   snprintf(path, sizeof(path), "%s/drive_c/igdext_kernels/status.txt", pfx);
   FILE *f = fopen(path, "r");
   if (!f)
      return;
   if (!fgets(line, sizeof(line), f))
      line[0] = 0;
   fclose(f);
   line[strcspn(line, "\r\n")] = 0;
   doc->games++;
   if (strstr(line, "FALLBACK")) {
      say(M_BAD, "%s\n    %s", label, line);
      doc->problems++;
   }
}

/* one problem: what is wrong, then what to do about it */
static int
problem(const char *what, const char *fix)
{
   say(M_BAD, "%s", what);
   printf("    Fix: %s\n", fix);
   return 1;
}

static int
cmd_doctor(void)
{
   char data[768], dest[1024], manifest[1280], p[1300];
   xdg_data_home(data, sizeof(data));
   snprintf(dest, sizeof(dest), "%s/xess-xmx", data);
   snprintf(manifest, sizeof(manifest), "%s/vulkan/implicit_layer.d/VkLayer_xess_xmx.json", data);
   const int sys = system_layer_installed();
   const char *base = sys ? SYS_SHARE : dest;
   int bad = 0;

   section("Install");
   snprintf(p, sizeof(p), "%s/libVkLayer_xess_xmx.so", dest);
   if (sys)
      say(M_OK, "system package");
   else if (access(manifest, R_OK) == 0 && access(p, R_OK) == 0)
      say(M_OK, "installed for this user");
   else
      bad += problem("the layer is not installed", "run 'xmxer install' or install the package");
   if (sys && user_leftovers())
      bad += problem("an old per-user copy overrides the package", "run '/usr/bin/xmxer uninstall'");
   if (getenv("XMX_DISABLE"))
      bad += problem("XMX_DISABLE is set, so the layer never loads", "unset XMX_DISABLE");
   if (sys || access(manifest, R_OK) == 0) {
      snprintf(p, sizeof(p), "%s/igdext64.dll", base);
      if (access(p, R_OK))
         bad += problem("igdext64.dll is missing", "reinstall xmxer");
      snprintf(p, sizeof(p), "%s/tools/cm-compile.sh", base);
      if (access(p, X_OK))
         bad += problem("the compile script is missing", "reinstall xmxer");
      snprintf(p, sizeof(p), "%s/igc/neo/bin", dest);
      if (!system_compiler_installed() && access(p, R_OK))
         bad += problem("Intel's kernel compiler is missing", "run 'xmxer fetch'");
   }

   section("Hardware");
   if (!check_gpu())
      bad++;
   if (!check_mesa())
      bad++;

   section("Games");
   struct doctor doc = { 0, 0 };
   for_each_prefix(cb_doctor, &doc);
   bad += doc.problems;
   if (!doc.games)
      say(M_INFO, "No game has run with XMX=true yet.");
   else if (!doc.problems)
      say(M_OK, "No fallback in the last run of %d game(s). See 'xmxer logs'.", doc.games);

   putchar('\n');
   if (bad)
      say(M_WARN, "%d problem(s) found", bad);
   else
      say(M_OK, "Everything looks fine");
   return bad != 0;
}

static int
cmd_clear_cache(void)
{
   char cache[768], kdir[1024];
   xdg_cache_home(cache, sizeof(cache));
   snprintf(kdir, sizeof(kdir), "%s/xess-xmx/kernels", cache);
   if (remove_tree(kdir) == 0)
      say(M_OK, "Cleared kernel cache: %s", kdir);
   else
      say(M_INFO, "Kernel cache already empty: %s", kdir);
   return 0;
}

struct command {
   const char *name;
   int (*run)(void);
   const char *help;
};

static const struct command g_commands[] = {
   { "install",     cmd_install,     "install the layer for your user" },
   { "uninstall",   cmd_uninstall,   "remove it and put the original DLLs back" },
   { "status",      cmd_status,      "show what is installed" },
   { "doctor",      cmd_doctor,      "check your setup and say what's wrong" },
   { "logs",        cmd_logs,        "show each game's last run and the compile log" },
   { "restore",     cmd_restore,     "put the original DLLs back in every game" },
   { "clear-cache", cmd_clear_cache, "delete compiled kernels" },
   { "fetch",       cmd_fetch,       "download Intel's kernel compiler" },
};

#define N_COMMANDS (sizeof(g_commands) / sizeof(g_commands[0]))

static void
usage(FILE *f)
{
   fprintf(f, "xmxer %s - XeSS on Intel XMX cores under Proton\n\nUsage: xmxer <command>\n\nCommands:\n",
           XMXER_VERSION);
   for (size_t i = 0; i < N_COMMANDS; i++)
      fprintf(f, "  %-12s %s\n", g_commands[i].name, g_commands[i].help);
   fprintf(f, "  %-12s %s\n  %-12s %s\n", "version", "print the version", "help", "show this list");
   fprintf(f, "\nGame launch option: XMX=true %%command%%\n");
}

int
main(int argc, char **argv)
{
   const char *term = getenv("TERM"), *nc = getenv("NO_COLOR");
   g_color = isatty(STDOUT_FILENO) && !(nc && nc[0]) && !(term && !strcmp(term, "dumb"));
   const char *cmd = argc > 1 ? argv[1] : "help";
   if (!strcmp(cmd, "help") || !strcmp(cmd, "-h") || !strcmp(cmd, "--help")) {
      usage(stdout);
      return 0;
   }
   if (!strcmp(cmd, "version") || !strcmp(cmd, "-v") || !strcmp(cmd, "--version")) {
      printf("xmxer %s\n", XMXER_VERSION);
      return 0;
   }
   for (size_t i = 0; i < N_COMMANDS; i++)
      if (!strcmp(cmd, g_commands[i].name))
         return g_commands[i].run();
   fprintf(stderr, "xmxer: unknown command '%s'\n\n", cmd);
   usage(stderr);
   return 1;
}
