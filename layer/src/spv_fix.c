/* spv_fix.c: rewrite OpConvertPtrToU on TargetExtTy surface handles.
 *
 * Why this workaround exists
 * --------------------------
 * XeSS ships Intel Vector Compute (SPV_INTEL_vector_compute) SPIR-V kernels
 * that pass OpTypeBufferSurfaceINTEL / OpTypeImage / OpTypeSampler handles as
 * kernel parameters and immediately convert them to uint32 via OpConvertPtrToU.
 *
 * On older IGC with typed pointers, LLVMSPIRVLib lowered those surface types
 * to pointers to opaque structs, so LLVM's ptrtoint was valid.
 *
 * On newer system IGC (LLVM 16+ opaque pointers, where
 * IGC_OPTION__API_ENABLE_OPAQUE_POINTERS_COMPUTE defaults ON), those types
 * lower to TargetExtTy (e.g. target("spirv.BufferSurfaceINTEL", 2)). It was
 * found via ablation of 116 captured XeSS kernels that raw OpConvertPtrToU on
 * a TargetExtTy fails IGC's SPIRVWrapper.cpp:144 llvm::verifyModule check
 * with the opaque error "spirv_read_verify: verify Module failed" (IGC passes
 * nullptr as the verifier stream, hiding the underlying LLVM IR error).
 *
 * IGC already contains an official compatibility path for this exact pattern
 * in IGC/VectorCompiler/lib/GenXOpts/CMTrans/GenXBTIAssignment.cpp:371-388:
 * when the call target name contains "__spirv_ConvertPtrToU" and returns i32,
 * GenXBTIAssignment replaces the call with the real BTI constant (or a real
 * bindless ptrtoint after retyping the TargetExtTy argument to a pointer).
 *
 * Why VectorComputeFunctionINTEL (5626) is also required
 * ------------------------------------------------------
 * Without OpDecorate <fn_id> 5626 on the injected import declaration, IGC's
 * VLD splitter rejects the module with:
 *   "The list of SPIR-V modules contains more than one module with an entry point!"
 *
 * Adding both LinkageAttributes(Import) and VectorComputeFunctionINTEL makes
 * all 116 tested XeSS kernels compile cleanly through system ocloc (26.44+)
 * in both binding-table and bindless heap modes.
 *
 * Performance
 * -----------
 * - Kernels <= 128 KiB are read into a stack buffer (no input malloc).
 * - A read-only pre-scan returns 0 with zero heap allocations when a module
 *   lacks surface types or OpConvertPtrToU instructions.
 * - Surface type and value lookups use direct-indexed arrays bounded by the
 *   SPIR-V ID bound (O(1) per instruction).
 * - Output is sized exactly once and written in a single linear sweep.
 */
#include "spv_fix.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum {
   SPV_MAGIC = 0x07230203u,
   SPV_MAX_BOUND = 1u << 20, /* sanity cap against corrupt headers */

   OP_SOURCE_CONTINUED = 2,
   OP_SOURCE = 3,
   OP_SOURCE_EXTENSION = 4,
   OP_NAME = 5,
   OP_MEMBER_NAME = 6,
   OP_STRING = 7,
   OP_EXTENSION = 10,
   OP_EXT_INST_IMPORT = 11,
   OP_MEMORY_MODEL = 14,
   OP_ENTRY_POINT = 15,
   OP_EXECUTION_MODE = 16,
   OP_CAPABILITY = 17,
   OP_TYPE_IMAGE = 25,
   OP_TYPE_SAMPLER = 26,
   OP_TYPE_FUNCTION = 33,
   OP_CONSTANT_FALSE = 42,
   OP_FUNCTION = 54,
   OP_FUNCTION_PARAMETER = 55,
   OP_FUNCTION_END = 56,
   OP_FUNCTION_CALL = 57,
   OP_VARIABLE = 59,
   OP_LOAD = 61,
   OP_DECORATE = 71,
   OP_MEMBER_DECORATE = 72,
   OP_DECORATION_GROUP = 73,
   OP_GROUP_DECORATE = 74,
   OP_GROUP_MEMBER_DECORATE = 75,
   OP_CONVERT_PTR_TO_U = 117,
   OP_DECORATE_ID = 5632,
   OP_DECORATE_STRING = 5633,
   OP_TYPE_BUFFER_SURFACE_INTEL = 6086,

   DEC_LINKAGE_ATTRIBUTES = 41,
   DEC_VECTOR_COMPUTE_FUNCTION_INTEL = 5626,
   LINKAGE_IMPORT = 1,

   SURF_NONE = 0,
   SURF_IMAGE = 1,
   SURF_SAMPLER = 2,
   SURF_BUFFER_INTEL = 3,
};

struct sig_entry {
   uint32_t ret_ty;
   uint32_t src_ty;
   uint32_t fn_id;
   uint32_t fnty_id;
   uint32_t param_id;
   uint8_t src_kind;
   uint32_t acc;
   char mangled[96];
   uint32_t mangled_words;
};

static inline uint32_t
spv_str_words(const char *s)
{
   return (uint32_t)((strlen(s) + 4u) / 4u);
}

static inline void
emit_word(uint32_t **p, uint32_t w)
{
   *(*p)++ = w;
}

static inline void
emit_hdr(uint32_t **p, uint16_t op, uint16_t wc)
{
   *(*p)++ = ((uint32_t)wc << 16) | (uint32_t)op;
}

static inline void
emit_str(uint32_t **p, const char *s, uint32_t sw)
{
   size_t len = strlen(s) + 1;
   memset(*p, 0, (size_t)sw * 4u);
   memcpy(*p, s, len);
   *p += sw;
}

static inline int
is_pre_type_op(uint16_t op)
{
   switch (op) {
   case OP_CAPABILITY:
   case OP_EXTENSION:
   case OP_EXT_INST_IMPORT:
   case OP_MEMORY_MODEL:
   case OP_ENTRY_POINT:
   case OP_EXECUTION_MODE:
   case OP_STRING:
   case OP_SOURCE:
   case OP_SOURCE_CONTINUED:
   case OP_SOURCE_EXTENSION:
   case OP_NAME:
   case OP_MEMBER_NAME:
   case OP_CONSTANT_FALSE:
   case OP_DECORATE:
   case OP_MEMBER_DECORATE:
   case OP_DECORATION_GROUP:
   case OP_GROUP_DECORATE:
   case OP_GROUP_MEMBER_DECORATE:
   case OP_DECORATE_ID:
   case OP_DECORATE_STRING:
      return 1;
   default:
      return 0;
   }
}

static void
format_mangled_name(struct sig_entry *e)
{
   if (e->src_kind == SURF_BUFFER_INTEL)
      snprintf(e->mangled, sizeof(e->mangled),
               "_Z26__spirv_ConvertPtrToU_RintPU3AS129__spirv_BufferSurfaceINTEL__%u",
               e->acc);
   else if (e->src_kind == SURF_SAMPLER)
      snprintf(e->mangled, sizeof(e->mangled),
               "_Z26__spirv_ConvertPtrToU_RintPU3AS215__spirv_Sampler");
   else
      snprintf(e->mangled, sizeof(e->mangled),
               "_Z26__spirv_ConvertPtrToU_RintPU3AS113__spirv_Image_%u",
               e->src_ty);
   e->mangled_words = spv_str_words(e->mangled);
}

int
xmx_spv_rewrite_buf(const uint32_t *words, size_t nwords,
                    uint32_t **out_words, size_t *out_nwords)
{
   if (!words || nwords < 5 || !out_words || !out_nwords)
      return -1;
   if (words[0] != SPV_MAGIC)
      return -1;

   const uint32_t orig_bound = words[3];
   uint32_t bound = orig_bound;
   if (orig_bound == 0 || orig_bound > SPV_MAX_BOUND)
      return -1;

   size_t n_surf_types = 0;
   size_t n_ptr2u = 0;
   size_t i = 5;
   while (i < nwords) {
      uint32_t wc = words[i] >> 16;
      uint16_t op = (uint16_t)(words[i] & 0xffffu);
      if (wc == 0 || i + wc > nwords)
         return -1;
      if (op == OP_TYPE_IMAGE || op == OP_TYPE_SAMPLER || op == OP_TYPE_BUFFER_SURFACE_INTEL)
         n_surf_types++;
      else if (op == OP_CONVERT_PTR_TO_U && wc == 4)
         n_ptr2u++;
      i += wc;
   }
   if (n_surf_types == 0 || n_ptr2u == 0)
      return 0;

   uint8_t *surf_kind = calloc(orig_bound, sizeof(uint8_t));
   uint32_t *surf_acc = calloc(orig_bound, sizeof(uint32_t));
   uint32_t *val_surf_ty = calloc(orig_bound, sizeof(uint32_t));
   if (!surf_kind || !surf_acc || !val_surf_ty) {
      free(surf_kind);
      free(surf_acc);
      free(val_surf_ty);
      return -1;
   }

   struct sig_entry sigs_stack[16];
   struct sig_entry *sigs = sigs_stack;
   size_t sig_cap = 16;
   size_t n_sigs = 0;
   int hits = 0;
   int err = 0;

   i = 5;
   while (i < nwords) {
      uint32_t wc = words[i] >> 16;
      uint16_t op = (uint16_t)(words[i] & 0xffffu);
      const uint32_t *ops = words + i + 1;

      if (op == OP_TYPE_BUFFER_SURFACE_INTEL && wc >= 2 && ops[0] < orig_bound) {
         surf_kind[ops[0]] = SURF_BUFFER_INTEL;
         surf_acc[ops[0]] = (wc >= 3) ? ops[1] : 0;
      } else if (op == OP_TYPE_IMAGE && wc >= 2 && ops[0] < orig_bound) {
         surf_kind[ops[0]] = SURF_IMAGE;
      } else if (op == OP_TYPE_SAMPLER && wc >= 2 && ops[0] < orig_bound) {
         surf_kind[ops[0]] = SURF_SAMPLER;
      } else if ((op == OP_FUNCTION_PARAMETER || op == OP_VARIABLE) && wc >= 3) {
         if (ops[0] < orig_bound && ops[1] < orig_bound && surf_kind[ops[0]])
            val_surf_ty[ops[1]] = ops[0];
      } else if (op == OP_LOAD && wc >= 4) {
         if (ops[0] < orig_bound && ops[1] < orig_bound && surf_kind[ops[0]])
            val_surf_ty[ops[1]] = ops[0];
      } else if (op == OP_CONVERT_PTR_TO_U && wc == 4) {
         uint32_t ret_ty = ops[0];
         uint32_t ptr_id = ops[2];
         if (ptr_id < orig_bound && val_surf_ty[ptr_id]) {
            uint32_t src_ty = val_surf_ty[ptr_id];
            size_t s = 0;
            for (; s < n_sigs; s++) {
               if (sigs[s].ret_ty == ret_ty && sigs[s].src_ty == src_ty)
                  break;
            }
            if (s == n_sigs) {
               if (n_sigs == sig_cap) {
                  size_t new_cap = sig_cap * 2;
                  struct sig_entry *ns;
                  if (sigs == sigs_stack) {
                     ns = malloc(new_cap * sizeof(*ns));
                     if (ns)
                        memcpy(ns, sigs_stack, n_sigs * sizeof(*ns));
                  } else {
                     ns = realloc(sigs, new_cap * sizeof(*ns));
                  }
                  if (!ns) {
                     err = -1;
                     break;
                  }
                  sigs = ns;
                  sig_cap = new_cap;
               }
               struct sig_entry *e = &sigs[n_sigs++];
               e->ret_ty = ret_ty;
               e->src_ty = src_ty;
               e->fn_id = bound++;
               e->fnty_id = bound++;
               e->param_id = bound++;
               e->src_kind = surf_kind[src_ty];
               e->acc = surf_acc[src_ty];
               format_mangled_name(e);
            }
            hits++;
         }
      }
      i += wc;
   }

   if (err || hits == 0) {
      free(surf_kind);
      free(surf_acc);
      free(val_surf_ty);
      if (sigs != sigs_stack)
         free(sigs);
      return err;
   }

   size_t extra_words = (size_t)hits;
   for (size_t s = 0; s < n_sigs; s++)
      extra_words += 4u + sigs[s].mangled_words + 3u + 4u + 9u;

   uint32_t *out = malloc((nwords + extra_words) * sizeof(uint32_t));
   if (!out) {
      free(surf_kind);
      free(surf_acc);
      free(val_surf_ty);
      if (sigs != sigs_stack)
         free(sigs);
      return -1;
   }

   memcpy(out, words, 5 * sizeof(uint32_t));
   out[3] = bound;

   uint32_t *wp = out + 5;
   int ins_dec = 0, ins_ty = 0, ins_fn = 0;

   i = 5;
   while (i < nwords) {
      uint32_t wc = words[i] >> 16;
      uint16_t op = (uint16_t)(words[i] & 0xffffu);
      const uint32_t *ops = words + i + 1;

      if (!ins_dec && !is_pre_type_op(op)) {
         for (size_t s = 0; s < n_sigs; s++) {
            const struct sig_entry *e = &sigs[s];
            emit_hdr(&wp, OP_DECORATE, (uint16_t)(4u + e->mangled_words));
            emit_word(&wp, e->fn_id);
            emit_word(&wp, DEC_LINKAGE_ATTRIBUTES);
            emit_str(&wp, e->mangled, e->mangled_words);
            emit_word(&wp, LINKAGE_IMPORT);

            emit_hdr(&wp, OP_DECORATE, 3);
            emit_word(&wp, e->fn_id);
            emit_word(&wp, DEC_VECTOR_COMPUTE_FUNCTION_INTEL);
         }
         ins_dec = 1;
      }
      if (!ins_ty && (op == OP_FUNCTION || op == OP_VARIABLE)) {
         for (size_t s = 0; s < n_sigs; s++) {
            const struct sig_entry *e = &sigs[s];
            emit_hdr(&wp, OP_TYPE_FUNCTION, 4);
            emit_word(&wp, e->fnty_id);
            emit_word(&wp, e->ret_ty);
            emit_word(&wp, e->src_ty);
         }
         ins_ty = 1;
      }
      if (!ins_fn && op == OP_FUNCTION) {
         for (size_t s = 0; s < n_sigs; s++) {
            const struct sig_entry *e = &sigs[s];
            emit_hdr(&wp, OP_FUNCTION, 5);
            emit_word(&wp, e->ret_ty);
            emit_word(&wp, e->fn_id);
            emit_word(&wp, 0);
            emit_word(&wp, e->fnty_id);

            emit_hdr(&wp, OP_FUNCTION_PARAMETER, 3);
            emit_word(&wp, e->src_ty);
            emit_word(&wp, e->param_id);

            emit_hdr(&wp, OP_FUNCTION_END, 1);
         }
         ins_fn = 1;
      }

      if (op == OP_CONVERT_PTR_TO_U && wc == 4 && ops[2] < orig_bound && val_surf_ty[ops[2]]) {
         uint32_t ret_ty = ops[0];
         uint32_t res_id = ops[1];
         uint32_t ptr_id = ops[2];
         uint32_t src_ty = val_surf_ty[ptr_id];
         uint32_t fn_id = 0;
         for (size_t s = 0; s < n_sigs; s++) {
            if (sigs[s].ret_ty == ret_ty && sigs[s].src_ty == src_ty) {
               fn_id = sigs[s].fn_id;
               break;
            }
         }
         emit_hdr(&wp, OP_FUNCTION_CALL, 5);
         emit_word(&wp, ret_ty);
         emit_word(&wp, res_id);
         emit_word(&wp, fn_id);
         emit_word(&wp, ptr_id);
      } else {
         memcpy(wp, words + i, (size_t)wc * sizeof(uint32_t));
         wp += wc;
      }
      i += wc;
   }

   free(surf_kind);
   free(surf_acc);
   free(val_surf_ty);
   if (sigs != sigs_stack)
      free(sigs);

   *out_words = out;
   *out_nwords = (size_t)(wp - out);
   return hits;
}

int
xmx_spv_rewrite_file(const char *in_path, const char *out_path)
{
   struct stat st;
   if (stat(in_path, &st) != 0 || st.st_size < 20 || (st.st_size & 3) != 0)
      return -1;

   size_t bytes = (size_t)st.st_size;
   size_t nwords = bytes / 4u;

   uint32_t stack_buf[32768];
   uint32_t *in_words = (bytes <= sizeof(stack_buf)) ? stack_buf : malloc(bytes);
   if (!in_words)
      return -1;

   FILE *f = fopen(in_path, "rb");
   if (!f || fread(in_words, 1, bytes, f) != bytes) {
      if (f)
         fclose(f);
      if (in_words != stack_buf)
         free(in_words);
      return -1;
   }
   fclose(f);

   uint32_t *out_words = NULL;
   size_t out_nwords = 0;
   int rc = xmx_spv_rewrite_buf(in_words, nwords, &out_words, &out_nwords);
   if (in_words != stack_buf)
      free(in_words);

   if (rc <= 0)
      return rc;

   FILE *of = fopen(out_path, "wb");
   if (!of || fwrite(out_words, 4, out_nwords, of) != out_nwords) {
      if (of)
         fclose(of);
      free(out_words);
      return -1;
   }
   int close_rc = fclose(of);
   free(out_words);
   return (close_rc == 0) ? rc : -1;
}
