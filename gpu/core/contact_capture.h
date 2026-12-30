#ifndef CCX_V12_CONTACT_CAPTURE_H
#define CCX_V12_CONTACT_CAPTURE_H
#include <stdint.h>
/* LP64 experiment only. No numerical procedure is changed by these hooks.
 * Configure dimensions from nonlingeo immediately before precontact. */
void ccx_contact_capture_dimensions(int32_t nk, int32_t ne, int32_t nkon,
                                    int32_t nfaces);
/* Place after adjustcontactnodes and before the integration loop. */
void ccx_contact_capture_input(int32_t ntie, int32_t ncont,
    const int32_t *mi, const char *tieset, const int32_t *itietri,
    const int32_t *itiefac, const int32_t *ipkon, const int32_t *kon,
    const char *lakon, const int32_t *koncont, const double *co,
    const double *vold, const double *cg, const double *straight,
    const int32_t *islavsurf, const int32_t *imastop,
    const int32_t *ipe, const int32_t *ime);
/* Place after all original slavintpoints calls and before precontact returns. */
void ccx_contact_capture_expected(int32_t nintpoint,
    const int32_t *islavsurf, const double *pslavsurf);
#endif
