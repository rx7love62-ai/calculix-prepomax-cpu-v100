#ifndef CCX_RETAINED_LU_FGMRES_H
#define CCX_RETAINED_LU_FGMRES_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
enum ccx_fgmres_status { CCX_FGMRES_OK=0, CCX_FGMRES_ITERATION_LIMIT=1,
 CCX_FGMRES_TIME_LIMIT=2, CCX_FGMRES_STAGNATION=3, CCX_FGMRES_RESOURCE_LIMIT=4,
 CCX_FGMRES_INVALID=5, CCX_FGMRES_FATAL=6 };
typedef int (*ccx_fgmres_preconditioner)(void* context,const double* rhs_device,double* solution_device);
struct ccx_fgmres_result {int iterations,applications,status;double seconds,relative_residual;};
/* row/col are BORROWED device arrays from a validated zero-based full CSR.
 * They must stay alive and immutable until destruction. Values are separately
 * owned here, so the old cuDSS descriptor/coefficients and LU never change.
 * All calls execute on the already-selected device and default stream.
 * No entry point may overlap another call on this context. */
int ccx_fgmres_create(void** context,int n,int nnz,const int* row_device,const int* col_device,int maximum_iterations);
int ccx_fgmres_update(void* context,const double* current_values_host);
/* Device producer protocol. begin invalidates the old current-matrix tag;
 * commit is allowed ONLY after all n/nnz coefficients and row norms have been
 * validated and the producer's default-stream work has completed successfully.
 * On any producer failure, do not commit. Rows/columns must remain unchanged. */
double* ccx_fgmres_begin_values_update(void* context);
int ccx_fgmres_commit_values_update(void* context);
int ccx_fgmres_solve(void* context,const double* rhs_host,double* solution_device,
 ccx_fgmres_preconditioner apply,void* apply_context,int maximum_iterations,
 double relative_tolerance,double budget_seconds,struct ccx_fgmres_result* result);
const double* ccx_fgmres_current_values_device(void* context);
void ccx_fgmres_destroy(void* context);
#ifdef __cplusplus
}
#endif
#endif
