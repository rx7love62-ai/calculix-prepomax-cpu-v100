#include "residual.h"

#include <cuda_runtime.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <new>
#include <vector>

namespace {

constexpr unsigned kResidualThreads = 256;

struct ResidualMetrics {
    double norm_b;
    double norm_x;
    double norm_r;
    double componentwise;
    unsigned invalid;
};

class DeviceScope {
public:
    explicit DeviceScope(int target) noexcept : previous_(-1), changed_(false) {
        error_ = cudaGetDevice(&previous_);
        if (error_ == cudaSuccess && previous_ != target) {
            error_ = cudaSetDevice(target);
            changed_ = (error_ == cudaSuccess);
        }
    }

    ~DeviceScope() noexcept {
        if (changed_) cudaSetDevice(previous_);
    }

    cudaError_t status() const noexcept { return error_; }

    cudaError_t restore() noexcept {
        if (!changed_) return cudaSuccess;
        const cudaError_t result = cudaSetDevice(previous_);
        if (result == cudaSuccess) changed_ = false;
        return result;
    }

private:
    int previous_;
    bool changed_;
    cudaError_t error_;
    DeviceScope(const DeviceScope&) = delete;
    DeviceScope& operator=(const DeviceScope&) = delete;
};

struct ResidualState {
    int device = -1;
    int n = 0;
    int nnz = 0;
    bool usable = false;
    bool owns_matrix = true;
    double norm_a = 0.0;
    int* d_row = nullptr;
    int* d_col = nullptr;
    double* d_values = nullptr;
    double* d_b = nullptr;
    double* d_x = nullptr;
    double* d_residual = nullptr;
    ResidualMetrics* d_partials = nullptr;
    ResidualMetrics* d_summary = nullptr;
    unsigned blocks = 0;
    std::vector<int> row;
    std::vector<double> host_residual;
};

/* The caller must have selected state.device. Cleanup is best-effort after a
 * CUDA failure; every non-null allocation is still passed to cudaFree. */
void release_buffers(ResidualState& state) noexcept {
    if (state.owns_matrix && state.d_row) cudaFree(state.d_row);
    if (state.owns_matrix && state.d_col) cudaFree(state.d_col);
    if (state.owns_matrix && state.d_values) cudaFree(state.d_values);
    if (state.d_b) cudaFree(state.d_b);
    if (state.d_x) cudaFree(state.d_x);
    if (state.d_residual) cudaFree(state.d_residual);
    if (state.d_partials) cudaFree(state.d_partials);
    if (state.d_summary) cudaFree(state.d_summary);
}

template <typename T>
cudaError_t allocate(T** pointer, std::size_t count) noexcept {
    if (count == 0) return cudaSuccess;
    return cudaMalloc(reinterpret_cast<void**>(pointer), count * sizeof(T));
}

bool valid_structure(int n, int nnz, const int* row, const int* col) noexcept {
    if (n < 1 || nnz < 0 || !row || (nnz != 0 && !col)) return false;
    if (row[0] != 0 || row[n] != nnz) return false;
    for (int i = 0; i < n; ++i) {
        if (row[i] < 0 || row[i] > row[i + 1] || row[i + 1] > nnz)
            return false;
    }
    for (int p = 0; p < nnz; ++p) {
        if (col[p] < 0 || col[p] >= n) return false;
    }
    return true;
}

bool unique_columns(int n, const int* row, const int* col) {
    std::vector<int> last_row(static_cast<std::size_t>(n), -1);
    for (int i = 0; i < n; ++i) {
        for (int p = row[i]; p < row[i + 1]; ++p) {
            if (last_row[col[p]] == i) return false;
            last_row[col[p]] = i;
        }
    }
    return true;
}

/* Strict entry points calculate the infinity norm from the original FP64
 * coefficients. Validated entry points receive this exact result from the
 * caller's prior scan. Overflow is rejected by that scan in either path. */
int matrix_norm(const ResidualState& state, const double* values,
                double& norm_a) noexcept {
    if (state.nnz != 0 && !values) return RESIDUAL_INVALID_ARGUMENT;
    norm_a = 0.0;
    for (int i = 0; i < state.n; ++i) {
        double sum = 0.0;
        for (int p = state.row[i]; p < state.row[i + 1]; ++p) {
            if (!std::isfinite(values[p])) return RESIDUAL_NONFINITE;
            sum += std::fabs(values[p]);
            if (!std::isfinite(sum)) return RESIDUAL_NONFINITE;
        }
        norm_a = std::max(norm_a, sum);
    }
    return RESIDUAL_SUCCESS;
}

/* Only maxima and validity flags are reduced in parallel. Matrix-row dot
 * products and componentwise denominators retain the original serial FP64 FMA
 * order. A validity flag is never inferred from a floating-point maximum,
 * because fmax alone could silently ignore a NaN. */
__device__ ResidualMetrics combine_metrics(const ResidualMetrics& a,
                                           const ResidualMetrics& b) {
    ResidualMetrics combined;
    combined.norm_b = fmax(a.norm_b, b.norm_b);
    combined.norm_x = fmax(a.norm_x, b.norm_x);
    combined.norm_r = fmax(a.norm_r, b.norm_r);
    combined.componentwise = fmax(a.componentwise, b.componentwise);
    combined.invalid = a.invalid | b.invalid;
    return combined;
}

__device__ ResidualMetrics warp_reduce_metrics(ResidualMetrics local) {
    for (unsigned offset = 16; offset != 0; offset /= 2) {
        ResidualMetrics other;
        other.norm_b = __shfl_down_sync(0xffffffffu, local.norm_b, offset);
        other.norm_x = __shfl_down_sync(0xffffffffu, local.norm_x, offset);
        other.norm_r = __shfl_down_sync(0xffffffffu, local.norm_r, offset);
        other.componentwise = __shfl_down_sync(0xffffffffu, local.componentwise, offset);
        other.invalid = __shfl_down_sync(0xffffffffu, local.invalid, offset);
        local = combine_metrics(local, other);
    }
    return local;
}

__device__ void block_reduce_metrics(ResidualMetrics local,
                                     ResidualMetrics* shared,
                                     ResidualMetrics* output) {
    const unsigned tid = threadIdx.x;
    const unsigned lane = tid % 32;
    const unsigned warp = tid / 32;
    local = warp_reduce_metrics(local);
    if (lane == 0) shared[warp] = local;
    __syncthreads();
    if (warp == 0) {
        ResidualMetrics aggregate = {};
        if (lane < kResidualThreads / 32) aggregate = shared[lane];
        aggregate = warp_reduce_metrics(aggregate);
        if (lane == 0) *output = aggregate;
    }
}

__global__ void residual_kernel(int n, const int* row, const int* col,
                                const double* values, const double* b,
                                const double* x, double* residual,
                                ResidualMetrics* partials) {
    __shared__ ResidualMetrics shared[kResidualThreads / 32];
    ResidualMetrics local = {};
    const std::size_t first = static_cast<std::size_t>(blockIdx.x) * blockDim.x
                           + threadIdx.x;
    const std::size_t stride = static_cast<std::size_t>(blockDim.x) * gridDim.x;
    for (std::size_t i = first; i < static_cast<std::size_t>(n); i += stride) {
        const double bi = b[i];
        const double xi = x[i];
        if (!isfinite(bi) || !isfinite(xi)) local.invalid |= 1;
        else {
            local.norm_b = fmax(local.norm_b, fabs(bi));
            local.norm_x = fmax(local.norm_x, fabs(xi));
        }
        double ax = 0.0;
        double scale = fabs(bi);
        for (int p = row[i]; p < row[i + 1]; ++p) {
            const double a = values[p];
            const double xj = x[col[p]];
            ax = fma(a, xj, ax);
            scale = fma(fabs(a), fabs(xj), scale);
        }
        const double r = bi - ax;
        if (residual) residual[i] = r;
        if (!isfinite(ax) || !isfinite(r) || !isfinite(scale) || scale < 0.0) {
            local.invalid |= 1;
            continue;
        }
        const double numerator = fabs(r);
        double ratio = 0.0;
        if (scale == 0.0) {
            if (numerator != 0.0) local.invalid |= 1;
        } else ratio = numerator / scale;
        if (!isfinite(ratio)) local.invalid |= 1;
        else local.componentwise = fmax(local.componentwise, ratio);
        local.norm_r = fmax(local.norm_r, numerator);
    }
    block_reduce_metrics(local, shared, partials + blockIdx.x);
}

__global__ void reduce_metrics_kernel(const ResidualMetrics* partials,
                                      unsigned count, ResidualMetrics* summary) {
    __shared__ ResidualMetrics shared[kResidualThreads / 32];
    ResidualMetrics local = {};
    for (unsigned i = threadIdx.x; i < count; i += blockDim.x)
        local = combine_metrics(local, partials[i]);
    block_reduce_metrics(local, shared, summary);
}

int copy_coefficients(ResidualState& state, const double* values,
                      double new_norm) noexcept {
    if (state.nnz != 0 &&
        cudaMemcpy(state.d_values, values,
                   static_cast<std::size_t>(state.nnz) * sizeof(double),
                   cudaMemcpyHostToDevice) != cudaSuccess) {
        state.usable = false;
        return RESIDUAL_CUDA_ERROR;
    }
    state.norm_a = new_norm;
    state.usable = true;
    return RESIDUAL_SUCCESS;
}

/* Evaluate the quotient using separate mantissas and exponents. This avoids
 * intermediate overflow or premature underflow even when a*x is outside the
 * double range. Native MSVC long double cannot supply a wider exponent range. */
double normwise_error(double r, double a, double x, double b) noexcept {
    if (r == 0.0) return 0.0;
    if (a == 0.0 || x == 0.0) {
        return b == 0.0 ? std::numeric_limits<double>::infinity() : r / b;
    }
    int exponent_a = 0, exponent_x = 0, exponent_b = 0, exponent_r = 0;
    const double mantissa_a = std::frexp(a, &exponent_a);
    const double mantissa_x = std::frexp(x, &exponent_x);
    const double mantissa_r = std::frexp(r, &exponent_r);
    const int product_exponent = exponent_a + exponent_x;
    double denominator = mantissa_a * mantissa_x;
    int denominator_exponent = product_exponent;
    if (b != 0.0) {
        const double mantissa_b = std::frexp(b, &exponent_b);
        denominator_exponent = std::max(product_exponent, exponent_b);
        denominator = std::ldexp(denominator, product_exponent - denominator_exponent)
                    + std::ldexp(mantissa_b, exponent_b - denominator_exponent);
    }
    return std::ldexp(mantissa_r / denominator, exponent_r - denominator_exponent);
}

void* create_impl(int device, int n, int nnz, const int* row, const int* col,
                  const double* values, bool validated, double supplied_norm) {
    if (device < 0) return nullptr;
    if (validated) {
        // Full CSR/coefficient validation belongs to the caller in this path.
        if (n < 1 || nnz < 1 || !row || !col || !values ||
            !std::isfinite(supplied_norm) || supplied_norm <= 0.0 ||
            row[0] != 0 || row[n] != nnz) return nullptr;
    } else if (!valid_structure(n, nnz, row, col) ||
               (nnz != 0 && !values)) return nullptr;
    ResidualState* state = nullptr;
    try {
        if (!validated && !unique_columns(n, row, col)) return nullptr;
        state = new ResidualState();
        state->device = device;
        state->n = n;
        state->nnz = nnz;
        state->blocks = static_cast<unsigned>(std::min<std::size_t>(
            (static_cast<std::size_t>(n) + kResidualThreads - 1) / kResidualThreads, 65535));
        state->row.assign(row, row + static_cast<std::size_t>(n) + 1);
        state->host_residual.resize(static_cast<std::size_t>(n));
        double new_norm = supplied_norm;
        if (!validated && matrix_norm(*state, values, new_norm) != RESIDUAL_SUCCESS) {
            delete state;
            return nullptr;
        }
        DeviceScope scope(device);
        if (scope.status() != cudaSuccess) {
            delete state;
            return nullptr;
        }
        const std::size_t count = static_cast<std::size_t>(n);
        bool ok = allocate(&state->d_row, count + 1) == cudaSuccess &&
                  allocate(&state->d_col, static_cast<std::size_t>(nnz)) == cudaSuccess &&
                  allocate(&state->d_values, static_cast<std::size_t>(nnz)) == cudaSuccess &&
                  allocate(&state->d_b, count) == cudaSuccess &&
                  allocate(&state->d_x, count) == cudaSuccess &&
                  allocate(&state->d_residual, count) == cudaSuccess &&
                  allocate(&state->d_partials, static_cast<std::size_t>(state->blocks)) == cudaSuccess &&
                  allocate(&state->d_summary, 1) == cudaSuccess;
        if (ok) ok = cudaMemcpy(state->d_row, row, (count + 1) * sizeof(int),
                                cudaMemcpyHostToDevice) == cudaSuccess;
        if (ok && nnz != 0)
            ok = cudaMemcpy(state->d_col, col,
                            static_cast<std::size_t>(nnz) * sizeof(int),
                            cudaMemcpyHostToDevice) == cudaSuccess;
        if (ok) ok = copy_coefficients(*state, values, new_norm) == RESIDUAL_SUCCESS;
        if (!ok) {
            release_buffers(*state);
            delete state;
            return nullptr;
        }
        if (scope.restore() != cudaSuccess) {
            /* A failed restore normally leaves this device selected. Select it
             * explicitly before cleanup rather than freeing on another GPU. */
            if (cudaSetDevice(device) == cudaSuccess) release_buffers(*state);
            delete state;
            return nullptr;
        }
        return state;
    } catch (...) {
        /* All throwing allocations occur before any device allocation. */
        delete state;
        return nullptr;
    }
}

}  // namespace

extern "C" void* residual_create(int device, int n, int nnz, const int* row,
                                 const int* col, const double* values) {
    return create_impl(device, n, nnz, row, col, values, false, 0.0);
}

extern "C" void* residual_create_validated(int device, int n, int nnz, const int* row,
                                           const int* col, const double* values,
                                           double norm_a) {
    return create_impl(device, n, nnz, row, col, values, true, norm_a);
}

extern "C" int residual_update_values(void* handle, const double* values) {
    if (!handle) return RESIDUAL_INVALID_ARGUMENT;
    ResidualState& state = *static_cast<ResidualState*>(handle);
    if (!state.owns_matrix) return RESIDUAL_INVALID_ARGUMENT;
    if (!state.usable) return RESIDUAL_CUDA_ERROR;
    double new_norm = 0.0;
    const int validation = matrix_norm(state, values, new_norm);
    if (validation != RESIDUAL_SUCCESS) return validation;
    DeviceScope scope(state.device);
    if (scope.status() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    const int status = copy_coefficients(state, values, new_norm);
    if (scope.restore() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    return status;
}

extern "C" int residual_update_values_validated(void* handle, const double* values,
                                                double norm_a) {
    if (!handle || !values || !std::isfinite(norm_a) || norm_a <= 0.0)
        return RESIDUAL_INVALID_ARGUMENT;
    ResidualState& state = *static_cast<ResidualState*>(handle);
    if (!state.owns_matrix) return RESIDUAL_INVALID_ARGUMENT;
    if (!state.usable) return RESIDUAL_CUDA_ERROR;
    // A positive matrix norm cannot describe an empty matrix. Strict-created
    // nonempty handles are otherwise compatible with this entry point.
    if (state.nnz < 1) return RESIDUAL_INVALID_ARGUMENT;
    DeviceScope scope(state.device);
    if (scope.status() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    const int status = copy_coefficients(state, values, norm_a);
    if (scope.restore() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    return status;
}

extern "C" int residual_compute(void* handle, const double* b, const double* x,
                                double* residual, double* global_norm_backward,
                                double* componentwise_backward) {
    if (!handle || !b || !x || !residual || !global_norm_backward ||
        !componentwise_backward || global_norm_backward == componentwise_backward)
        return RESIDUAL_INVALID_ARGUMENT;
    ResidualState& state = *static_cast<ResidualState*>(handle);
    if (!state.usable) return RESIDUAL_CUDA_ERROR;
    DeviceScope scope(state.device);
    if (scope.status() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    const std::size_t bytes = static_cast<std::size_t>(state.n) * sizeof(double);
    // A borrowed matrix can also service the legacy host-vector entry point.
    if ((!state.d_b && allocate(&state.d_b, state.n) != cudaSuccess) ||
        (!state.d_x && allocate(&state.d_x, state.n) != cudaSuccess))
        return RESIDUAL_ALLOCATION_ERROR;
    if (cudaMemcpy(state.d_b, b, bytes, cudaMemcpyHostToDevice) != cudaSuccess ||
        cudaMemcpy(state.d_x, x, bytes, cudaMemcpyHostToDevice) != cudaSuccess)
        return RESIDUAL_CUDA_ERROR;
    if (scope.restore() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    return residual_compute_device(handle, state.d_b, state.d_x, residual,
                                    global_norm_backward, componentwise_backward);
}

static int compute_with_residual(double* device_r, void* handle, const double* device_b,
                                const double* device_x, double* residual,
                                double* global_norm_backward,
                                double* componentwise_backward) {
    if (!handle || !device_b || !device_x || !global_norm_backward ||
        !componentwise_backward || global_norm_backward == componentwise_backward)
        return RESIDUAL_INVALID_ARGUMENT;
    ResidualState& state = *static_cast<ResidualState*>(handle);
    if (!state.usable) return RESIDUAL_CUDA_ERROR;
    DeviceScope scope(state.device);
    if (scope.status() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    const std::size_t bytes = static_cast<std::size_t>(state.n) * sizeof(double);
    if (residual) {
        try { state.host_residual.resize(static_cast<std::size_t>(state.n)); }
        catch (...) { return RESIDUAL_ALLOCATION_ERROR; }
        if (!state.d_residual && allocate(&state.d_residual, state.n) != cudaSuccess)
            return RESIDUAL_ALLOCATION_ERROR;
    }
    residual_kernel<<<state.blocks, kResidualThreads>>>(state.n, state.d_row, state.d_col,
                                                       state.d_values, device_b, device_x,
                                                       residual ? state.d_residual : device_r,
                                                       state.d_partials);
    if (cudaGetLastError() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    reduce_metrics_kernel<<<1, kResidualThreads>>>(state.d_partials, state.blocks, state.d_summary);
    if (cudaGetLastError() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    ResidualMetrics summary = {};
    if (cudaMemcpy(&summary, state.d_summary, sizeof(summary), cudaMemcpyDeviceToHost)
            != cudaSuccess)
        return RESIDUAL_CUDA_ERROR;
    if (summary.invalid || !std::isfinite(summary.norm_b) || !std::isfinite(summary.norm_x) ||
        !std::isfinite(summary.norm_r) || !std::isfinite(summary.componentwise))
        return RESIDUAL_NONFINITE;
    const double global = normwise_error(summary.norm_r, state.norm_a,
                                         summary.norm_x, summary.norm_b);
    if (!std::isfinite(global)) return RESIDUAL_NONFINITE;
    if (residual && cudaMemcpy(state.host_residual.data(), state.d_residual, bytes,
                   cudaMemcpyDeviceToHost) != cudaSuccess)
        return RESIDUAL_CUDA_ERROR;
    if (scope.restore() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    if (residual) std::copy(state.host_residual.begin(), state.host_residual.end(), residual);
    *global_norm_backward = global;
    *componentwise_backward = summary.componentwise;
    return RESIDUAL_SUCCESS;
}

#include "mixed_kernels.cuh"

extern "C" int residual_compute_device(void* handle, const double* device_b,
                               const double* device_x, double* residual,
                               double* global, double* component) {
    return compute_with_residual(nullptr,handle,device_b,device_x,residual,global,component);
}

int mix_residual(void* handle, const double* device_b, const double* device_x,
                 double* device_r, double* global, double* component) {
    return compute_with_residual(device_r,handle,device_b,device_x,nullptr,global,component);
}

extern "C" void residual_destroy(void* handle) {
    if (!handle) return;
    ResidualState* state = static_cast<ResidualState*>(handle);
    DeviceScope scope(state->device);
    if (scope.status() == cudaSuccess) release_buffers(*state);
    delete state;
}

extern "C" void* residual_create_device(int device, int n, int nnz,
        const int* device_row, const int* device_col, const double* device_values,
        double norm_a) {
    if (device < 0 || n < 1 || nnz < 1 || !device_row || !device_col ||
        !device_values || !std::isfinite(norm_a) || norm_a <= 0.0) return nullptr;
    ResidualState* state = new (std::nothrow) ResidualState();
    if (!state) return nullptr;
    state->device = device; state->n = n; state->nnz = nnz;
    state->owns_matrix = false;
    state->d_row = const_cast<int*>(device_row);
    state->d_col = const_cast<int*>(device_col);
    state->d_values = const_cast<double*>(device_values);
    state->norm_a = norm_a;
    state->blocks = static_cast<unsigned>(std::min<std::size_t>(
        (static_cast<std::size_t>(n) + kResidualThreads - 1) / kResidualThreads, 65535));
    DeviceScope scope(device);
    if (scope.status() != cudaSuccess) { delete state; return nullptr; }
    if (allocate(&state->d_partials, state->blocks) != cudaSuccess ||
        allocate(&state->d_summary, 1) != cudaSuccess) {
        release_buffers(*state); delete state; return nullptr;
    }
    if (scope.restore() != cudaSuccess) {
        if (cudaSetDevice(device) == cudaSuccess) release_buffers(*state);
        delete state; return nullptr;
    }
    state->usable = true;
    return state;
}

extern "C" int residual_update_device(void* handle, const double* device_values,
                                       double norm_a) {
    if (!handle || !device_values || !std::isfinite(norm_a) || norm_a <= 0.0)
        return RESIDUAL_INVALID_ARGUMENT;
    ResidualState& state = *static_cast<ResidualState*>(handle);
    if (state.owns_matrix || state.nnz < 1) return RESIDUAL_INVALID_ARGUMENT;
    if (!state.usable) return RESIDUAL_CUDA_ERROR;
    state.d_values = const_cast<double*>(device_values);
    state.norm_a = norm_a;
    return RESIDUAL_SUCCESS;
}

namespace {
struct ValuesSummary { double norm; unsigned invalid; };
struct ValuesState {
    int device = -1, n = 0, nnz = 0, input_nnz = 0;
    bool identity = false;
    const int* row = nullptr; // borrowed from the solver
    int* map = nullptr;
    double* input = nullptr;
    ValuesSummary* partials = nullptr;
    ValuesSummary* summary = nullptr;
    unsigned blocks = 0;
};
void release_values(ValuesState& state) {
    if (state.map) cudaFree(state.map);
    if (state.input) cudaFree(state.input);
    if (state.partials) cudaFree(state.partials);
    if (state.summary) cudaFree(state.summary);
}
__device__ ValuesSummary warp_values(ValuesSummary local) {
    for (unsigned offset = 16; offset; offset /= 2) {
        local.norm = fmax(local.norm, __shfl_down_sync(0xffffffffu, local.norm, offset));
        local.invalid |= __shfl_down_sync(0xffffffffu, local.invalid, offset);
    }
    return local;
}
__device__ void block_values(ValuesSummary local, ValuesSummary* shared,
                             ValuesSummary* output) {
    const unsigned lane = threadIdx.x % 32, warp = threadIdx.x / 32;
    local = warp_values(local);
    if (lane == 0) shared[warp] = local;
    __syncthreads();
    if (warp == 0) {
        ValuesSummary aggregate = {};
        if (lane < kResidualThreads / 32) aggregate = shared[lane];
        aggregate = warp_values(aggregate);
        if (lane == 0) *output = aggregate;
    }
}
__global__ void gather_values_kernel(int nnz, const int* map,
                                      const double* input, double* values) {
    const std::size_t stride = std::size_t(blockDim.x) * gridDim.x;
    for (std::size_t k = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
         k < std::size_t(nnz); k += stride) values[k] = input[map[k]];
}
__global__ void validate_values_kernel(int n, const int* row, const double* values,
                                        ValuesSummary* partials) {
    __shared__ ValuesSummary shared[kResidualThreads / 32];
    ValuesSummary local = {};
    const std::size_t stride = std::size_t(blockDim.x) * gridDim.x;
    for (std::size_t r = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
         r < std::size_t(n); r += stride) {
        double sum = 0.0;
        for (int k = row[r]; k < row[r + 1]; ++k) {
            const double value = values[k];
            if (!isfinite(value)) local.invalid |= 1;
            // Match the host loop's serial binary64 additions, including when
            // a preceding coefficient made the row sum non-finite.
            sum = __dadd_rn(sum, fabs(value));
        }
        if (!isfinite(sum) || sum == 0.0) local.invalid |= 1;
        else local.norm = fmax(local.norm, sum);
    }
    block_values(local, shared, partials + blockIdx.x);
}
__global__ void reduce_values_kernel(const ValuesSummary* partials, unsigned count,
                                      ValuesSummary* output) {
    __shared__ ValuesSummary shared[kResidualThreads / 32];
    ValuesSummary local = {};
    for (unsigned k = threadIdx.x; k < count; k += blockDim.x) {
        local.norm = fmax(local.norm, partials[k].norm);
        local.invalid |= partials[k].invalid;
    }
    block_values(local, shared, output);
}
}

extern "C" void* resident_values_create(int device, int n, int nnz, int input_nnz,
                                         const int* source_index, const int* device_row) {
    if (device < 0 || n < 1 || nnz < 1 || input_nnz < 1 ||
        (!source_index && nnz != input_nnz) || !device_row) return nullptr;
    bool identity = (nnz == input_nnz);
    for (int k = 0; source_index && k < nnz; ++k) {
        if (source_index[k] < 0 || source_index[k] >= input_nnz) return nullptr;
        if (source_index[k] != k) identity = false;
    }
    ValuesState* state = new (std::nothrow) ValuesState();
    if (!state) return nullptr;
    state->device = device; state->n = n; state->nnz = nnz;
    state->input_nnz = input_nnz; state->row = device_row; state->identity = identity;
    state->blocks = static_cast<unsigned>(std::min<std::size_t>(
        (std::size_t(n) + kResidualThreads - 1) / kResidualThreads, 65535));
    DeviceScope scope(device);
    if (scope.status() != cudaSuccess) { delete state; return nullptr; }
    bool ok = allocate(&state->partials, state->blocks) == cudaSuccess &&
              allocate(&state->summary, 1) == cudaSuccess;
    if (ok && !identity) {
        ok = allocate(&state->map, nnz) == cudaSuccess &&
             allocate(&state->input, input_nnz) == cudaSuccess;
        if (ok) ok = cudaMemcpy(state->map, source_index, std::size_t(nnz) * sizeof(int),
                                 cudaMemcpyHostToDevice) == cudaSuccess;
    }
    if (!ok) { release_values(*state); delete state; return nullptr; }
    if (scope.restore() != cudaSuccess) {
        if (cudaSetDevice(device) == cudaSuccess) release_values(*state);
        delete state; return nullptr;
    }
    return state;
}

extern "C" int resident_values_prepare(void* handle, const double* host_input,
                                         double* device_values, double* host_norm_a) {
    if (!handle || !host_input || !device_values || !host_norm_a)
        return RESIDUAL_INVALID_ARGUMENT;
    ValuesState& state = *static_cast<ValuesState*>(handle);
    DeviceScope scope(state.device);
    if (scope.status() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    if (cudaMemcpy(state.identity ? device_values : state.input, host_input,
        std::size_t(state.input_nnz) * sizeof(double), cudaMemcpyHostToDevice) != cudaSuccess)
        return RESIDUAL_CUDA_ERROR;
    if (!state.identity) {
        const unsigned blocks = static_cast<unsigned>(std::min<std::size_t>(
            (std::size_t(state.nnz) + kResidualThreads - 1) / kResidualThreads, 65535));
        gather_values_kernel<<<blocks, kResidualThreads>>>(state.nnz, state.map,
                                                           state.input, device_values);
        if (cudaGetLastError() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    }
    validate_values_kernel<<<state.blocks, kResidualThreads>>>(state.n, state.row,
                                                              device_values, state.partials);
    if (cudaGetLastError() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    reduce_values_kernel<<<1, kResidualThreads>>>(state.partials, state.blocks, state.summary);
    if (cudaGetLastError() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    ValuesSummary summary = {};
    if (cudaMemcpy(&summary, state.summary, sizeof(summary), cudaMemcpyDeviceToHost) != cudaSuccess)
        return RESIDUAL_CUDA_ERROR;
    if (summary.invalid || !std::isfinite(summary.norm) || summary.norm <= 0.0)
        return RESIDUAL_NONFINITE;
    if (scope.restore() != cudaSuccess) return RESIDUAL_CUDA_ERROR;
    *host_norm_a = summary.norm;
    return RESIDUAL_SUCCESS;
}

extern "C" void resident_values_destroy(void* handle) {
    if (!handle) return;
    ValuesState* state = static_cast<ValuesState*>(handle);
    DeviceScope scope(state->device);
    if (scope.status() == cudaSuccess) release_values(*state);
    delete state;
}
