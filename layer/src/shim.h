/* shim.h - XMX=true toggle, fast stock-only restore, automatic igdext64.dll management, and status output. */
#ifndef XMX_SHIM_H
#define XMX_SHIM_H

#include <stdbool.h>
#include <stddef.h>

/* Cached check: true when env var XMX is "true" (case-insensitive) or "1". */
bool xmx_env_enabled(void);

/* Cached directory containing libVkLayer_xess_xmx.so (or false if dladdr fails). */
bool xmx_self_dir(char *buf, size_t len);

/* The pacman package's share directory holding `file` (a path below it). Proton runs games in the Steam Runtime
 * container, where the host's /usr is /run/host/usr. own_only: only if this library is the package's. */
bool xmx_package_file(const char *file, bool own_only, char *buf, size_t len);

/* Install bundled igdext64.dll into WINEPREFIX (backing up existing as .stock) and register atexit restore.
 * Safe to call repeatedly; returns true if at least one destination was ensured. */
bool xmx_shim_apply(const char *wineprefix);

/* Fast path for when XMX is NOT set: ONLY checks for existing igdext64.dll.stock files and restores them.
 * Does zero allocations, zero dladdr(), zero file hashing, and zero logging if no .stock file exists. */
bool xmx_shim_restore_stock_only(const char *wineprefix);

/* Full restore (used on clean exit via atexit): restores .stock OR removes our copy where no stock existed. */
bool xmx_shim_restore(const char *wineprefix);

/* Emit one clear line to stderr and (if spv_dir is non-empty) write <spv_dir>/status.txt. */
void xmx_status_write(const char *spv_dir, bool ok, const char *reason);

#endif
