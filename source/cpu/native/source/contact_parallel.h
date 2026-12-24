#ifndef CCX_CONTACT_PARALLEL_H
#define CCX_CONTACT_PARALLEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Returns 1 only after committing all faces in the legacy order. Returns 0
 * without changing inputs/outputs on disabled/unsupported/allocation failure. */
int ccx_contact_parallel_integrate(int32_t ntie,int32_t ncont,int32_t *mi,
 char *tieset,int32_t *itietri,int32_t *itiefac,int32_t *ipkon,int32_t *kon,
 char *lakon,int32_t *koncont,double *co,double *vold,double *cg,
 double *straight,int32_t *islavsurf,int32_t *imastop,int32_t *ipe,
 int32_t *ime,int32_t *nintpoint,double **pslavsurf);
#ifdef __cplusplus
}
#endif
#endif
