#ifndef MIXED_GPU_RESIDUAL_H
#define MIXED_GPU_RESIDUAL_H

/* The legacy entry points take host arrays; explicitly named device entry
 * points below borrow device arrays under their documented contract.
 * CSR indices are zero
 * based: row has n + 1 entries, row[0] == 0, row[n] == nnz. Columns need not be
 * sorted. Duplicate column entries within a row are rejected, so the cached
 * matrix norm is the norm of the mathematical matrix without ambiguity.
 * The handle owns a device copy of the matrix and remains on its chosen CUDA
 * device. Every call restores the CUDA device that was active on entry.
 * Calls using the same handle must not overlap; distinct handles may be used
 * by distinct host threads. The strict entry points validate the full input;
 * the explicitly named validated entry points require the contract below.
 */

#ifdef __cplusplus
extern "C" {
#endif

enum residual_status {
    RESIDUAL_SUCCESS = 0,
    RESIDUAL_INVALID_ARGUMENT = 1,
    RESIDUAL_CUDA_ERROR = 2,
    RESIDUAL_NONFINITE = 3,
    RESIDUAL_ALLOCATION_ERROR = 4
};

/* Returns NULL on failure. Empty rows and nnz == 0 are allowed. When nnz == 0,
 * col and values may be NULL. The matrix structure is fixed until destruction.
 */
void* residual_create(int device, int n, int nnz, const int* row,
                      const int* col, const double* values);

/* Replaces all matrix coefficients and refreshes the cached infinity norm.
 * An invalid/non-finite input leaves the previous coefficients intact. A CUDA
 * failure can invalidate the handle; destroy and recreate it in that case.
 */
int residual_update_values(void* handle, const double* values);

/* Fast entry points for an integration that has ALREADY validated the original
 * FP64 matrix. The caller guarantees all of the following for every call:
 * - n >= 1, nnz >= 1, row has n + 1 entries and col/values have nnz entries;
 * - zero-based, monotone, bounded row offsets, row[0] == 0, row[n] == nnz,
 *   column indices in [0,n), and no duplicate columns within a row;
 * - every coefficient is finite, and each row sum of absolute coefficients is
 *   finite, computed in FP64 by serial addition in the stored CSR row order;
 * - norm_a is EXACTLY the maximum of those row sums and is finite and > 0.
 * Updates use the unchanged structure from creation and must provide the norm
 * for the new coefficients, never the previous matrix or a scaled matrix.
 *
 * Only constant-time argument checks are repeated here: dimensions, pointers,
 * row endpoints (create only), and a finite positive norm. No column, duplicate,
 * coefficient or row-sum scan is performed. Violating the full contract can
 * cause an incorrect backward error or invalid device access. Use the strict
 * API when this validation is not already available, or for a zero matrix.
 *
 * Device storage remains owned by the handle. Both create variants produce
 * handles compatible with both update variants. GPU compute validation and
 * failure/output/device-restoration semantics are identical to the strict API.
 * Invalid norm arguments return NULL (create) or RESIDUAL_INVALID_ARGUMENT
 * (update) without changing the existing coefficients or cached norm.
 */
void* residual_create_validated(int device, int n, int nnz, const int* row,
                                const int* col, const double* values,
                                double norm_a);
int residual_update_values_validated(void* handle, const double* values,
                                     double norm_a);

/* Computes r = b - A*x in FP64 on the handle's device, and returns:
 *   ||r||inf / (||A||inf * ||x||inf + ||b||inf)
 *   max_i |r_i| / (|b_i| + sum_j |A_ij * x_j|).
 * A zero numerator and denominator gives zero. All output arrays/scalars are
 * written only after a successful operation. residual has n entries. The two
 * scalar output pointers must be distinct from one another and the arrays.
 * Dot products and denominators use serial FP64 FMA within each matrix row.
 * Input checks, norms, and error maxima are reduced on the GPU; only the
 * residual vector and a constant-size summary are transferred back to host.
 */
int residual_compute(void* handle, const double* b, const double* x,
                     double* residual, double* global_norm_backward,
                     double* componentwise_backward);

/* Validated borrowed-device CSR. The caller owns row/col/values, keeps their
 * allocations alive, and satisfies the validated API's full matrix contract.
 * All pointers below named device_* reside on the specified CUDA device.
 * Row/col remain unchanged; update_device can rebind only the coefficients and
 * their exact norm. No matrix or vector copy is made. Host-value update APIs
 * reject borrowed handles. Calls are synchronous on the CUDA default stream.
 * The optional host residual may be NULL; scalar output is still verified.
 * Compute preserves the strict API's serial FP64 FMA order and errors.
 */
void* residual_create_device(int device, int n, int nnz, const int* device_row,
                             const int* device_col, const double* device_values,
                             double norm_a);
int residual_update_device(void* handle, const double* device_values, double norm_a);
int residual_compute_device(void* handle, const double* device_b, const double* device_x,
                             double* optional_host_residual, double* global_norm_backward,
                             double* componentwise_backward);

/* Cached input-to-canonical-CSR conversion. row is borrowed device storage;
 * source_index is a validated host map of nnz entries into input_nnz values.
 * Creation checks all map indices once and discovers the identity fast path.
 * prepare uploads the compact input once, gathers if needed, and validates all
 * FP64 coefficients and nonzero, finite row sums. Row sums use serial addition
 * in CSR order; only maxima/flags are reduced in parallel. host_norm_a is
 * written only on success. Matrix output may be changed on failure and must
 * not be consumed in that case. No same-handle concurrent calls are allowed.
 */
void* resident_values_create(int device, int n, int nnz, int input_nnz,
                             const int* source_index, const int* device_row);
int resident_values_prepare(void* handle, const double* host_input,
                             double* device_values, double* host_norm_a);
void resident_values_destroy(void* handle);

/* Accepts NULL. CUDA resources are released on their owning device. */
void residual_destroy(void* handle);

#ifdef __cplusplus
}
#endif

#endif
