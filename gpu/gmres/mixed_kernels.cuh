// GPU conversions for an experimental FP32 cuDSS factorization with FP64 refinement.
// Keep the original FP64 CSR and both original vectors outside cuDSS ownership.
#include "mixed_api.h"

namespace {
__global__ void mix_scales(int n, const int* row, const double* a, double* scale) {
    const int i = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (i >= n) return;
    // Rows are validated, nonempty and finite on entry. The same D is applied
    // to both sides of A so that SPD and symmetric inputs stay symmetric.
    double biggest = 0.0;
    for (int p = row[i]; p < row[i+1]; ++p) biggest = fmax(biggest, fabs(a[p]));
    scale[i] = 1.0 / sqrt(biggest);
}

__global__ void mix_matrix(int n, const int* row, const int* col, const double* a,
                           const double* scale, float* out, unsigned* bad) {
    const int i = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (i >= n) return;
    const double di = scale[i];
    for (int p = row[i]; p < row[i+1]; ++p) {
        const float value = __double2float_rn(a[p] * (di * scale[col[p]]));
        if (!isfinite(value)) atomicOr(bad, 1u);
        out[p] = value;
    }
}

__global__ void mix_input(int n, const double* scale, const double* b, float* out) {
    const int i = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (i < n) out[i] = __double2float_rn(scale[i] * b[i]);
}

__global__ void mix_output(int n, const double* scale, const float* y, double* x, bool add) {
    const int i = static_cast<int>(blockIdx.x * blockDim.x + threadIdx.x);
    if (i < n) x[i] = fma(scale[i], static_cast<double>(y[i]), add ? x[i] : 0.0);
}
}

cudaError_t mix_prepare(int n, const void* rows, const void* cols, const void* values,
                        void* scale, void* fp32, void* bad, unsigned* host_bad) {
    auto status = cudaMemset(bad, 0, sizeof(unsigned));
    if (status != cudaSuccess) return status;
    const unsigned blocks = (static_cast<unsigned>(n) + 255u) / 256u;
    mix_scales<<<blocks, 256>>>(n, static_cast<const int*>(rows),
        static_cast<const double*>(values), static_cast<double*>(scale));
    status = cudaGetLastError();
    if (status != cudaSuccess) return status;
    mix_matrix<<<blocks, 256>>>(n, static_cast<const int*>(rows), static_cast<const int*>(cols),
        static_cast<const double*>(values), static_cast<const double*>(scale), static_cast<float*>(fp32),
        static_cast<unsigned*>(bad));
    status = cudaGetLastError();
    if (status != cudaSuccess) return status;
    return cudaMemcpy(host_bad, bad, sizeof(unsigned), cudaMemcpyDeviceToHost);
}

cudaError_t mix_pack(int n, const void* scale, const void* b, void* fp32) {
    mix_input<<<(static_cast<unsigned>(n)+255u)/256u, 256>>>(n, static_cast<const double*>(scale),
        static_cast<const double*>(b), static_cast<float*>(fp32));
    return cudaGetLastError();
}

cudaError_t mix_update(int n, const void* scale, const void* fp32, void* x, bool add) {
    mix_output<<<(static_cast<unsigned>(n)+255u)/256u, 256>>>(n, static_cast<const double*>(scale),
        static_cast<const float*>(fp32), static_cast<double*>(x), add);
    return cudaGetLastError();
}
