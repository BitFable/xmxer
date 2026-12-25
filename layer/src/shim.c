/* shim.c - XMX=true toggle, fast stock-only restore, automatic igdext64.dll management, and status output. */
#define _GNU_SOURCE
#include "shim.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static pthread_mutex_t g_shim_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_atexit_registered;
static char g_registered_prefix[1024];

/* Cached XMX env check: -1 uninitialized, 0 off, 1 on. */
static atomic_int g_xmx_enabled = -1;

/* Cached dladdr() directory lookup. */
static pthread_once_t g_self_once = PTHREAD_ONCE_INIT;
static char g_self_dir[768];
static bool g_self_ok;

static void
self_dir_init(void)
{
   Dl_info info;
   if (!dladdr((void *)(uintptr_t)xmx_self_dir, &info) || !info.dli_fname || !info.dli_fname[0])
      return;
   snprintf(g_self_dir, sizeof(g_self_dir), "%s", info.dli_fname);
   char *slash = strrchr(g_self_dir, '/');
   if (!slash)
      return;
   if (slash == g_self_dir)
      slash[1] = 0;
   else
      *slash = 0;
   g_self_ok = true;
}

static bool
is_proton_process(void)
{
   const char *force = getenv("XMX_FORCE_NON_PROTON");
   if (force && !strcmp(force, "1"))
      return true;
   const char *wp = getenv("WINEPREFIX");
   if (wp && wp[0])
      return true;
   const char *sc = getenv("STEAM_COMPAT_DATA_PATH");
   if (sc && sc[0])
      return true;
   char exe[512];
   ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
   if (n > 0) {
      exe[n] = 0;
      if (strcasestr(exe, "wine") || strcasestr(exe, "proton"))
         return true;
   }
   return false;
}

bool
xmx_env_enabled(void)
{
   int s = atomic_load_explicit(&g_xmx_enabled, memory_order_relaxed);
   if (s >= 0)
      return s == 1;
   const char *v = getenv("XMX");
   int on = (v && v[0] && (!strcasecmp(v, "true") || !strcmp(v, "1")) && is_proton_process()) ? 1 : 0;
   atomic_store_explicit(&g_xmx_enabled, on, memory_order_relaxed);
   return on == 1;
}

bool
xmx_self_dir(char *buf, size_t len)
{
   pthread_once(&g_self_once, self_dir_init);
   if (!g_self_ok)
      return false;
   snprintf(buf, len, "%s", g_self_dir);
   return true;
}

bool
xmx_package_file(const char *file, bool own_only, char *buf, size_t len)
{
   static const char *const roots[] = { "", "/run/host" };
   char so[1024], lib[64];
   Dl_info info;
   char *real = NULL;
   /* the container loads the library through a symlink to the host's file */
   if (dladdr((void *)(uintptr_t)xmx_package_file, &info) && info.dli_fname)
      real = realpath(info.dli_fname, NULL);
   snprintf(so, sizeof(so), "%s", real ? real : "");
   free(real);
   for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
      snprintf(lib, sizeof(lib), "%s/usr/lib/", roots[i]);
      if (own_only && strncmp(so, lib, strlen(lib)) != 0)
         continue;
      snprintf(buf, len, "%s/usr/share/xess-xmx/%s", roots[i], file);
      if (access(buf, R_OK) == 0)
         return true;
   }
   return false;
}

static bool
mkdir_p(const char *path)
{
   char tmp[1024];
   int n = snprintf(tmp, sizeof(tmp), "%s", path);
   if (n < 0 || (size_t)n >= sizeof(tmp))
      return false;
   for (char *p = tmp + 1; *p; p++) {
      if (*p == '/') {
         *p = 0;
         if (mkdir(tmp, 0755) && errno != EEXIST)
            return false;
         *p = '/';
      }
   }
   return mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

static bool
files_equal(const char *a, const char *b)
{
   struct stat sa, sb;
   if (stat(a, &sa) || stat(b, &sb) || !S_ISREG(sa.st_mode) || !S_ISREG(sb.st_mode))
      return false;
   if (sa.st_size != sb.st_size)
      return false;
   FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
   if (!fa || !fb) {
      if (fa) fclose(fa);
      if (fb) fclose(fb);
      return false;
   }
   unsigned char ba[65536], bb[65536];
   bool same = true;
   for (;;) {
      size_t ra = fread(ba, 1, sizeof(ba), fa);
      size_t rb = fread(bb, 1, sizeof(bb), fb);
      if (ra != rb || memcmp(ba, bb, ra) != 0) {
         same = false;
         break;
      }
      if (ra == 0)
         break;
   }
   fclose(fa);
   fclose(fb);
   return same;
}

static bool
copy_atomic(const char *src, const char *dst)
{
   char tmp[1200];
   int tn = snprintf(tmp, sizeof(tmp), "%s.xmx.%ld.tmp", dst, (long)getpid());
   if (tn < 0 || (size_t)tn >= sizeof(tmp))
      return false;
   int in = open(src, O_RDONLY);
   if (in < 0)
      return false;
   int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
   if (out < 0) {
      close(in);
      return false;
   }
   unsigned char buf[65536];
   bool ok = true;
   for (;;) {
      ssize_t r = read(in, buf, sizeof(buf));
      if (r < 0) {
         if (errno == EINTR) continue;
         ok = false;
         break;
      }
      if (r == 0)
         break;
      ssize_t off = 0;
      while (off < r) {
         ssize_t w = write(out, buf + off, (size_t)(r - off));
         if (w < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
         }
         off += w;
      }
      if (!ok)
         break;
   }
   close(in);
   if (close(out) != 0)
      ok = false;
   if (!ok || rename(tmp, dst) != 0) {
      unlink(tmp);
      return false;
   }
   return true;
}

static bool
find_bundled_named(const char *env_var, const char *filename, char *buf, size_t len)
{
   const char *env = env_var ? getenv(env_var) : NULL;
   if (env && env[0] && access(env, R_OK) == 0) {
      snprintf(buf, len, "%s", env);
      return true;
   }
   char self[768];
   if (!xmx_self_dir(self, sizeof(self)))
      return false;
   static const char *const prefixes[] = { "", "../", "../shim/", "../controllib/", "../lib/" };
   for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
      snprintf(buf, len, "%s/%s%s", self, prefixes[i], filename);
      if (access(buf, R_OK) == 0)
         return true;
   }
   /* the package's layer uses the package's files, not those left by an older per-user install */
   if (xmx_package_file(filename, true, buf, len))
      return true;
   const char *xdg = getenv("XDG_DATA_HOME");
   const char *home = getenv("HOME");
   if (xdg && xdg[0] == '/') {
      snprintf(buf, len, "%s/xess-xmx/%s", xdg, filename);
      if (access(buf, R_OK) == 0)
         return true;
   } else if (home && home[0]) {
      snprintf(buf, len, "%s/.local/share/xess-xmx/%s", home, filename);
      if (access(buf, R_OK) == 0)
         return true;
   }
   return xmx_package_file(filename, false, buf, len);
}

static void
apply_fg_and_ll_env(void)
{
   /* Translate user-friendly XeFG=2x..8x (or 2..8) -> XESS_FG=<n> for ControlLib.dll & XefgHook.cpp */
   const char *xefg = getenv("XeFG");
   if (xefg && xefg[0]) {
      char num[4] = { 0 };
      if (xefg[0] >= '2' && xefg[0] <= '8' &&
          (xefg[1] == 0 || ((xefg[1] == 'x' || xefg[1] == 'X') && xefg[2] == 0))) {
         num[0] = xefg[0];
         setenv("XESS_FG", num, 0);
      }
   }
   /* Translate user-friendly XeLL=true|false (or XESS_LL=on|off|auto:<ms>) -> IGDEXT_XELL_CAP */
   const char *xell = getenv("XeLL");
   if (!xell || !xell[0])
      xell = getenv("XESS_LL");
   bool ll_off = false;
   if (xell && xell[0]) {
      if (!strcasecmp(xell, "true") || !strcmp(xell, "1") || !strcasecmp(xell, "on")) {
         setenv("IGDEXT_XELL_CAP", "auto", 0);
      } else if (!strcasecmp(xell, "false") || !strcmp(xell, "0") || !strcasecmp(xell, "off")) {
         setenv("IGDEXT_XELL_CAP", "off", 0);
         ll_off = true;
      } else {
         setenv("IGDEXT_XELL_CAP", xell, 0);
      }
   }
   /* Forward XESS_LATENCY_FRAMES=<n> -> IGDEXT_XEFG_LATENCY_FRAMES */
   const char *lat = getenv("XESS_LATENCY_FRAMES");
   if (lat && lat[0])
      setenv("IGDEXT_XEFG_LATENCY_FRAMES", lat, 0);
   /* Upstream ANV optimizations (never override explicit user choices):
    * - ANV_QUEUE_OVERRIDE=gc=4 gives XeSS-FG its own Vulkan graphics queue (~1 ms saved per Present).
    * - IGDEXT_XELL_GPU=1 enables GPU-side XeLL pacing alongside native XeSS-FG. */
   setenv("ANV_QUEUE_OVERRIDE", "gc=4", 0);
   if (!ll_off)
      setenv("IGDEXT_XELL_GPU", "1", 0);
}

__attribute__((constructor))
static void
xmx_shim_early_env(void)
{
   if (xmx_env_enabled())
      apply_fg_and_ll_env();
}

static bool
find_bundled_shim(char *buf, size_t len)
{
   return find_bundled_named("XMX_SHIM_DLL", "igdext64.dll", buf, len);
}

/* "<name>.xmx-added" records that there was no file of that name before ours, and our file's size. Without it a
 * game that was killed leaves our DLL behind for good, and the next version of ours would back it up as the stock one.
 * The size guards against removing a file that something else has put there since. */
static bool
is_our_added(const char *dst)
{
   char note[1300];
   snprintf(note, sizeof(note), "%s.xmx-added", dst);
   FILE *f = fopen(note, "r");
   if (!f)
      return false;
   long long size = -1;
   struct stat st;
   bool ours = fscanf(f, "%lld", &size) == 1 && stat(dst, &st) == 0 && (long long)st.st_size == size;
   fclose(f);
   return ours;
}

static void
forget_added(const char *dst)
{
   char note[1300];
   snprintf(note, sizeof(note), "%s.xmx-added", dst);
   unlink(note);
}

static void
note_added(const char *dst)
{
   char note[1300];
   struct stat st;
   snprintf(note, sizeof(note), "%s.xmx-added", dst);
   if (stat(dst, &st) != 0)
      return;
   FILE *f = fopen(note, "w");
   if (f) {
      fprintf(f, "%lld\n", (long long)st.st_size);
      fclose(f);
   }
}

static bool
install_named_one(const char *name, const char *src, const char *dir, bool may_create_dir)
{
   struct stat st;
   if (stat(dir, &st) != 0) {
      if (!may_create_dir)
         return false;
      if (!mkdir_p(dir))
         return false;
      char marker[1200];
      snprintf(marker, sizeof(marker), "%s/.made-by-xess-xmx", dir);
      FILE *mf = fopen(marker, "w");
      if (mf) {
         fputs("xess-xmx\n", mf);
         fclose(mf);
      }
   } else if (!S_ISDIR(st.st_mode)) {
      return false;
   }
   char dst[1200], stock[1200];
   snprintf(dst, sizeof(dst), "%s/%s", dir, name);
   snprintf(stock, sizeof(stock), "%s/%s.stock", dir, name);
   bool added = access(stock, F_OK) != 0 && (access(dst, F_OK) != 0 || is_our_added(dst));
   if (access(dst, F_OK) == 0) {
      if (files_equal(src, dst))
         return true;
      if (!added && access(stock, F_OK) != 0) {
         if (rename(dst, stock) != 0)
            return false;
      }
   }
   if (!copy_atomic(src, dst))
      return false;
   if (added)
      note_added(dst);
   else
      forget_added(dst);
   return true;
}

static bool
restore_stock_named(const char *name, const char *dir)
{
   char dst[1200], stock[1200], marker[1200];
   snprintf(stock, sizeof(stock), "%s/%s.stock", dir, name);
   snprintf(dst, sizeof(dst), "%s/%s", dir, name);
   bool changed;
   if (access(stock, F_OK) == 0)
      changed = (rename(stock, dst) == 0);
   else if (is_our_added(dst))
      changed = (unlink(dst) == 0);
   else
      return false;
   if (changed)
      forget_added(dst);
   snprintf(marker, sizeof(marker), "%s/.made-by-xess-xmx", dir);
   if (access(marker, F_OK) == 0) {
      unlink(marker);
      rmdir(dir);
   }
   return changed;
}

static bool
restore_named_one(const char *name, const char *src_or_null, const char *dir)
{
   struct stat st;
   if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
      return false;
   char dst[1200], stock[1200], marker[1200];
   snprintf(dst, sizeof(dst), "%s/%s", dir, name);
   snprintf(stock, sizeof(stock), "%s/%s.stock", dir, name);
   snprintf(marker, sizeof(marker), "%s/.made-by-xess-xmx", dir);
   bool changed = false;
   if (access(stock, F_OK) == 0) {
      if (rename(stock, dst) == 0)
         changed = true;
   } else if (is_our_added(dst) || (src_or_null && access(dst, F_OK) == 0 && files_equal(src_or_null, dst))) {
      if (unlink(dst) == 0)
         changed = true;
   }
   if (changed)
      forget_added(dst);
   if (access(marker, F_OK) == 0) {
      unlink(marker);
      rmdir(dir);
      changed = true;
   }
   return changed;
}

static void
xmx_shim_atexit(void)
{
   char pfx[1024];
   pthread_mutex_lock(&g_shim_mu);
   snprintf(pfx, sizeof(pfx), "%s", g_registered_prefix);
   pthread_mutex_unlock(&g_shim_mu);
   if (pfx[0])
      xmx_shim_restore(pfx);
}

/* The xmxer command only knows where Steam keeps its prefixes. Every prefix we touch is noted in
 * $XDG_STATE_HOME/xmxer/prefixes, so "logs" and "restore" also reach games from other launchers. */
static void
remember_prefix(const char *pfx)
{
   char dir[900], path[1000], line[4096];
   const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
   if (state && state[0] == '/')
      snprintf(dir, sizeof(dir), "%s/xmxer", state);
   else if (home && home[0] == '/')
      snprintf(dir, sizeof(dir), "%s/.local/state/xmxer", home);
   else
      return;
   if (!mkdir_p(dir))
      return;
   snprintf(path, sizeof(path), "%s/prefixes", dir);
   FILE *f = fopen(path, "a+");
   if (!f)
      return;
   rewind(f);
   bool known = false;
   while (!known && fgets(line, sizeof(line), f)) {
      line[strcspn(line, "\n")] = 0;
      known = !strcmp(line, pfx);
   }
   if (!known)
      fprintf(f, "%s\n", pfx);
   fclose(f);
}

bool
xmx_shim_apply(const char *wineprefix)
{
   apply_fg_and_ll_env();
   if (!wineprefix || !wineprefix[0])
      return false;
   char src[1024];
   if (!find_bundled_shim(src, sizeof(src))) {
      xmx_status_write(NULL, false, "bundled igdext64.dll not found next to libVkLayer_xess_xmx.so");
      return false;
   }
   char sys32[1100], ds_lower[1200], ds_camel[1200];
   snprintf(sys32, sizeof(sys32), "%s/drive_c/windows/system32", wineprefix);
   snprintf(ds_lower, sizeof(ds_lower), "%s/driverstore/filerepository/igd_faux.inf_1", sys32);
   snprintf(ds_camel, sizeof(ds_camel), "%s/DriverStore/FileRepository/igd_faux.inf_1", sys32);

   pthread_mutex_lock(&g_shim_mu);
   bool ok_any = false;
   if (install_named_one("igdext64.dll", src, sys32, false))
      ok_any = true;
   struct stat st_l, st_c;
   bool has_l = stat(ds_lower, &st_l) == 0 && S_ISDIR(st_l.st_mode);
   bool has_c = stat(ds_camel, &st_c) == 0 && S_ISDIR(st_c.st_mode);
   if (has_c && install_named_one("igdext64.dll", src, ds_camel, false))
      ok_any = true;
   if (has_l && install_named_one("igdext64.dll", src, ds_lower, false))
      ok_any = true;
   if (!has_l && !has_c && install_named_one("igdext64.dll", src, ds_lower, true))
      ok_any = true;
   char ctl_src[1024];
   if (find_bundled_named("XMX_CONTROLLIB_DLL", "ControlLib.dll", ctl_src, sizeof(ctl_src))) {
      if (install_named_one("ControlLib.dll", ctl_src, sys32, false))
         ok_any = true;
   }
   if (ok_any) {
      remember_prefix(wineprefix);
      snprintf(g_registered_prefix, sizeof(g_registered_prefix), "%s", wineprefix);
      if (!g_atexit_registered) {
         atexit(xmx_shim_atexit);
         g_atexit_registered = true;
      }
   }
   pthread_mutex_unlock(&g_shim_mu);
   return ok_any;
}

bool
xmx_shim_restore_stock_only(const char *wineprefix)
{
   if (!wineprefix || !wineprefix[0])
      return false;
   char sys32[1100], ds_lower[1200], ds_camel[1200];
   snprintf(sys32, sizeof(sys32), "%s/drive_c/windows/system32", wineprefix);
   snprintf(ds_lower, sizeof(ds_lower), "%s/driverstore/filerepository/igd_faux.inf_1", sys32);
   snprintf(ds_camel, sizeof(ds_camel), "%s/DriverStore/FileRepository/igd_faux.inf_1", sys32);

   bool changed = false;
   changed |= restore_stock_named("igdext64.dll", ds_camel);
   changed |= restore_stock_named("igdext64.dll", ds_lower);
   changed |= restore_stock_named("igdext64.dll", sys32);
   changed |= restore_stock_named("ControlLib.dll", sys32);
   return changed;
}

bool
xmx_shim_restore(const char *wineprefix)
{
   if (!wineprefix || !wineprefix[0])
      return false;
   char src[1024];
   const char *src_p = find_bundled_shim(src, sizeof(src)) ? src : NULL;

   char sys32[1100], ds_lower[1200], ds_camel[1200];
   snprintf(sys32, sizeof(sys32), "%s/drive_c/windows/system32", wineprefix);
   snprintf(ds_lower, sizeof(ds_lower), "%s/driverstore/filerepository/igd_faux.inf_1", sys32);
   snprintf(ds_camel, sizeof(ds_camel), "%s/DriverStore/FileRepository/igd_faux.inf_1", sys32);

   pthread_mutex_lock(&g_shim_mu);
   bool changed = false;
   changed |= restore_named_one("igdext64.dll", src_p, ds_camel);
   changed |= restore_named_one("igdext64.dll", src_p, ds_lower);
   changed |= restore_named_one("igdext64.dll", src_p, sys32);
   char ctl_src[1024];
   const char *ctl_p = find_bundled_named("XMX_CONTROLLIB_DLL", "ControlLib.dll", ctl_src, sizeof(ctl_src)) ? ctl_src : NULL;
   changed |= restore_named_one("ControlLib.dll", ctl_p, sys32);
   pthread_mutex_unlock(&g_shim_mu);
   return changed;
}

void
xmx_status_write(const char *spv_dir, bool ok, const char *reason)
{
   const char *tag = ok ? "ACTIVE" : "FALLBACK";
   const char *msg = reason && reason[0] ? reason : (ok ? "XMX enabled" : "unknown reason");
   fprintf(stderr, "[xess-xmx] %s: %s\n", tag, msg);
   fflush(stderr);
   if (spv_dir && spv_dir[0]) {
      char path[1200];
      snprintf(path, sizeof(path), "%s/status.txt", spv_dir);
      FILE *f = fopen(path, "w");
      if (f) {
         fprintf(f, "%s: %s\n", tag, msg);
         fclose(f);
      }
   }
}
