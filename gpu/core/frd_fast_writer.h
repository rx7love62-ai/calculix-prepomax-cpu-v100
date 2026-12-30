/* Optional bounded ASCII FRD output. Numerical solver fields are not changed. */
#ifndef CCX_FRD_FAST_WRITER_H
#define CCX_FRD_FAST_WRITER_H
#include <stdio.h>
#ifdef INTSIZE64
typedef long long ccx_frd_int;
#else
typedef int ccx_frd_int;
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* 1: complete frame plus terminator written; 0: untouched, use original code.
 * A stream failure is fatal, so a partially written frame is never retried.
 */
int ccx_frd_fast_select(FILE *stream, ccx_frd_int nk,
    const ccx_frd_int *inum, const char *m1, const char *m3,
    ccx_frd_int ioutall, ccx_frd_int iselect, ccx_frd_int ncomp,
    const ccx_frd_int *ifield, const ccx_frd_int *icomp,
    const ccx_frd_int *nfield, const double *field1, const double *field2);
/* Complete ordinary C3D10 topology, without the section terminator. */
int ccx_frd_fast_tet_topology(FILE *stream,ccx_frd_int ne,ccx_frd_int mat_stride,
    const ccx_frd_int *ipkon,const ccx_frd_int *kon,const ccx_frd_int *ielmat,
    const char *lakon);
#ifdef __cplusplus
}
#endif
#endif
