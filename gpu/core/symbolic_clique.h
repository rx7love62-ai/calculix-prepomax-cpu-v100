#ifndef CCX_SYMBOLIC_CLIQUE_H
#define CCX_SYMBOLIC_CLIQUE_H
#include <stddef.h>
#include <stdint.h>
#ifdef _WIN32
#define CCX_CLIQUE_CALL __cdecl
#else
#define CCX_CLIQUE_CALL
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef void *(CCX_CLIQUE_CALL *ccx_clique_alloc)(void *,size_t);
typedef void (CCX_CLIQUE_CALL *ccx_clique_free)(void *,void *);
typedef struct {
    int nk,ne,nkon,mortar;
    const int *ipkon,*kon;
    const char *lakon; /* Exactly 8 bytes per source element. */
    void *allocator_context;
    ccx_clique_alloc alloc;
    ccx_clique_free release;
    uint64_t host_cap_bytes; /* Internal workspace plus exported arrays. Zero declines. */
} ccx_symbolic_clique_input;
typedef struct {
    int ne,nkon;
    int *ipkon,*kon;
    char *lakon;
    uint64_t active_source_elements,unique_source_cliques;
    uint64_t generated_cliques,unique_cliques,workspace_peak_bound,host_bytes;
} ccx_symbolic_clique_output;
enum {
    CCX_CLIQUE_OK=0,CCX_CLIQUE_UNSUPPORTED=1,CCX_CLIQUE_INVALID=2,
    CCX_CLIQUE_CAPACITY=3,CCX_CLIQUE_ALLOCATION=4,CCX_CLIQUE_EMPTY=5,
    CCX_CLIQUE_EXCEPTION=6
};
/* Symbolic connectivity ONLY: never use these fake C3D10s for numerical work.
 * Caller must guard 3 mechanical DOFs, no MPC/thermal/network/user elements,
 * then let the existing symbolic DLL validate canonical nactdof and coverage.
 * Source arrays must remain read-only throughout the call.
 * Return 0 commits all output. Any positive status leaves output untouched.
 * Returned arrays use caller callbacks; callbacks must not throw. */
int CCX_CLIQUE_CALL ccx_symbolic_clique_build(const ccx_symbolic_clique_input *,ccx_symbolic_clique_output *);
void CCX_CLIQUE_CALL ccx_symbolic_clique_release(const ccx_symbolic_clique_input *,ccx_symbolic_clique_output *);
const char *CCX_CLIQUE_CALL ccx_symbolic_clique_status_name(int);
#ifdef __cplusplus
}
#endif
#endif
