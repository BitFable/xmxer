#ifndef XMX_PATHS_H
#define XMX_PATHS_H

/* Single point of path discovery shared by layer/src/compile.c and tools/xmxer.c.
 *
 * Centralizes cache/data directory resolution, optional helper-script overrides,
 * and system ocloc lookup so candidate order cannot drift across components.
 *
 * Inside Steam's Pressure Vessel container, the host /usr tree is commonly
 * absent from PATH and mounted at /run/host/usr instead. Checking explicit
 * absolute paths after PATH keeps both native and containerized runs working.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* <XDG_CACHE_HOME or ~/.cache>/xess-xmx; relative paths are treated as unset
 * so callers never write caches or logs into shared directories like /tmp. */
static inline bool
xmx_cache_base(char *buf, size_t len)
{
   const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
   if (xdg && xdg[0] == '/')
      snprintf(buf, len, "%s/xess-xmx", xdg);
   else if (home && home[0] == '/')
      snprintf(buf, len, "%s/.cache/xess-xmx", home);
   else
      return false;
   return true;
}

/* <XDG_DATA_HOME or ~/.local/share>/xess-xmx; relative paths treated as unset. */
static inline bool
xmx_data_base(char *buf, size_t len)
{
   const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
   if (xdg && xdg[0] == '/')
      snprintf(buf, len, "%s/xess-xmx", xdg);
   else if (home && home[0] == '/')
      snprintf(buf, len, "%s/.local/share/xess-xmx", home);
   else
      return false;
   return true;
}

/* Optional explicit helper override (XMX_LAYER_HELPER, else ANV_CM_HELPER).
 * Returns false when neither variable is set so compile.c spawns ocloc directly. */
static inline bool
xmx_find_helper(char *buf, size_t len)
{
   const char *h = getenv("XMX_LAYER_HELPER");
   if (!h || !h[0])
      h = getenv("ANV_CM_HELPER");
   if (!h || !h[0])
      return false;
   snprintf(buf, len, "%s", h);
   return true;
}

/* Locate the system Intel offline compiler (ocloc).
 * Search order: CM_OCLOC, PATH, /usr/bin/ocloc, /usr/local/bin/ocloc,
 * /run/host/usr/bin/ocloc. On failure, buf receives a human-readable reason. */
static inline const char *
xmx_find_ocloc(char *buf, size_t len)
{
   static const char *const fixed_cands[] = {
      "/usr/bin/ocloc",
      "/usr/local/bin/ocloc",
      "/run/host/usr/bin/ocloc",
   };

   if (!buf || len == 0)
      return NULL;

   const char *override = getenv("CM_OCLOC");
   if (override && override[0]) {
      if (access(override, X_OK) == 0) {
         snprintf(buf, len, "%s", override);
         return buf;
      }
      snprintf(buf, len, "%s (CM_OCLOC not executable)", override);
      return NULL;
   }

   const char *path = getenv("PATH");
   if (path && path[0]) {
      const char *p = path;
      while (*p) {
         const char *colon = strchr(p, ':');
         size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
         if (dlen > 0 && dlen + 7 < len) {
            memcpy(buf, p, dlen);
            memcpy(buf + dlen, "/ocloc", 7);
            if (access(buf, X_OK) == 0)
               return buf;
         }
         if (!colon)
            break;
         p = colon + 1;
      }
   }

   for (size_t i = 0; i < sizeof(fixed_cands) / sizeof(fixed_cands[0]); i++) {
      if (access(fixed_cands[i], X_OK) == 0) {
         snprintf(buf, len, "%s", fixed_cands[i]);
         return buf;
      }
   }

   snprintf(buf, len, "ocloc (not found; install intel-compute-runtime)");
   return NULL;
}

#endif /* XMX_PATHS_H */
