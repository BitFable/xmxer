#ifndef XMX_SPV_FIX_H
#define XMX_SPV_FIX_H

/* Rewrite OpConvertPtrToU on Intel Vector Compute surface handles so XeSS
 * kernels compile on unpinned, LLVM 16+ Intel Graphics Compiler (ocloc).
 *
 * Returns:
 *   > 0 : count of rewritten OpConvertPtrToU instructions; patched module
 *         written to out_path (or returned in *out_words).
 *     0 : no rewrite required (out_path untouched, *out_words untouched).
 *    <0 : I/O, format, or allocation error (caller should use original input).
 */

#include <stddef.h>
#include <stdint.h>

/* part of the kernel cache key: change it whenever the rewrite's output changes */
#define XMX_SPV_FIX_VERSION "ptr2u-2"

int xmx_spv_rewrite_file(const char *in_path, const char *out_path);

int xmx_spv_rewrite_buf(const uint32_t *words, size_t nwords,
                        uint32_t **out_words, size_t *out_nwords);

#endif /* XMX_SPV_FIX_H */
