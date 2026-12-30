#ifndef CCX_GPU_SYMBOLIC_ABI_H
#define CCX_GPU_SYMBOLIC_ABI_H
#include <stddef.h>
#include <stdint.h>
/* Owned result buffers are allocated and freed by the calling CRT. Return 0
 * commits output, positive declines without changing output, negative is fatal. */
typedef void *(__cdecl *ccx_symbolic_alloc)(void *,size_t);
typedef void (__cdecl *ccx_symbolic_free)(void *,void *);
typedef struct {
 int nk,ne,neq,nkon;
 const int *ipkon,*kon,*nactdof;
 const char *lakon;
 void *allocator_context;
 ccx_symbolic_alloc alloc;
 ccx_symbolic_free release;
 uint64_t host_cap_bytes;
} ccx_symbolic_input;
typedef struct {int *jq,*icol,*irow;int nnz;uint64_t host_bytes;} ccx_symbolic_output;
#endif
