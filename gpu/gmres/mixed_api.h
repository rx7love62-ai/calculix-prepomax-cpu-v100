#pragma once
#include <cuda_runtime_api.h>

cudaError_t mix_prepare(int n, const void* rows, const void* cols, const void* values,
                        void* scale, void* fp32, void* bad, unsigned* host_bad);
cudaError_t mix_pack(int n, const void* scale, const void* b, void* fp32);
cudaError_t mix_update(int n, const void* scale, const void* fp32, void* x, bool add);
// Writes device_r only for internal use. Its contents are undefined on failure.
int mix_residual(void* handle, const double* device_b, const double* device_x,
                 double* device_r, double* global, double* component);
