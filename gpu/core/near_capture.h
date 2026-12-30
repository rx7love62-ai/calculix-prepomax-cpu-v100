#ifndef CCX_NEAR_CAPTURE_H
#define CCX_NEAR_CAPTURE_H
#ifdef __cplusplus
extern "C" {
#endif
/* C hook: precontact, immediately after the three master-coordinate sorts. */
void ccx_near_capture_begin_group(int tie, int n,
    const double *xo,const double *yo,const double *zo,
    const double *x,const double *y,const double *z,
    const int *nx,const int *ny,const int *nz);
void ccx_near_capture_end_group(void);
/* Fortran hook: gencontelem_f2f, same arguments passed by reference. */
void ccx_near_capture_begin_group_(const int *tie,const int *n,
    const double *xo,const double *yo,const double *zo,
    const double *x,const double *y,const double *z,
    const int *nx,const int *ny,const int *nz);
void ccx_near_capture_end_group_(void);
#ifdef __cplusplus
}
#endif
#endif
