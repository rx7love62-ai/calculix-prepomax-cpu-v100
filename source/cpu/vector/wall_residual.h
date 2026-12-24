#ifndef WALL_RESIDUAL_H
#define WALL_RESIDUAL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Validated upper-triangular CSR, strictly increasing columns, base 0 or 1.
   r is an n-double work array disjoint from all inputs. */
void wall_residual(int n, int base, const int *rows, const int *cols,
                   const double *values, const double *b, const double *x, double *r);
const char *wall_isa(void);

#ifdef __cplusplus
}
#endif
#endif
