#include "../cuda_targets.h"
#include "iterative_api.h"
#include "../certification/source/grid_contract.h"
#include "block_ic.cpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cuda_runtime.h>
#include <cublas_v2.h>
#include <cusparse.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
constexpr double zero = 0.0, one = 1.0, minus_one = -1.0;
constexpr int cuda_threads = 256;
constexpr uint64_t mib = 1ULL << 20;
constexpr auto spmv_algorithm = CUSPARSE_SPMV_CSR_ALG2;
constexpr auto nontranspose = CUSPARSE_OPERATION_NON_TRANSPOSE;

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
int grid_count(int n) { return (n - 1) / cuda_threads + 1; }

void check(cudaError_t status) {
    if (status != cudaSuccess) throw std::runtime_error(cudaGetErrorString(status));
}
void check(cusparseStatus_t status) {
    if (status != CUSPARSE_STATUS_SUCCESS)
        throw std::runtime_error(cusparseGetErrorString(status));
}
void check(cublasStatus_t status) {
    if (status != CUBLAS_STATUS_SUCCESS)
        throw std::runtime_error("cuBLAS status " + std::to_string(status));
}

template<class T> struct Device {
    T* ptr = nullptr;
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device() { if (ptr) cudaFree(ptr); }

    void allocate(size_t count) {
        if (count) check(cudaMalloc(reinterpret_cast<void**>(&ptr), count * sizeof(T)));
    }
    void upload(const T* source, size_t count) {
        check(cudaMemcpy(ptr, source, count * sizeof(T), cudaMemcpyHostToDevice));
    }
    void set(const std::vector<T>& source) {
        allocate(source.size());
        if (!source.empty()) upload(source.data(), source.size());
    }
};

struct Csr {
    std::vector<int> row, col;
    std::vector<double> val;
};
struct Matrix {
    cusparseSpMatDescr_t desc = nullptr;
    Device<int> row, col;
    Device<double> val;
    void setup(int n, const Csr& csr) {
        row.set(csr.row);
        col.set(csr.col);
        val.set(csr.val);
        check(cusparseCreateCsr(&desc, n, n, csr.col.size(), row.ptr, col.ptr, val.ptr,
            CUSPARSE_INDEX_32I, CUSPARSE_INDEX_32I, CUSPARSE_INDEX_BASE_ZERO, CUDA_R_64F));
    }
    ~Matrix() { if (desc) cusparseDestroySpMat(desc); }
};
struct Vector {
    cusparseDnVecDescr_t desc = nullptr;
    Device<double> val;
    void setup(int n) {
        val.allocate(n);
        check(cusparseCreateDnVec(&desc, n, val.ptr, CUDA_R_64F));
    }
    ~Vector() { if (desc) cusparseDestroyDnVec(desc); }
};
struct Handles {
    cusparseHandle_t sparse = nullptr;
    cublasHandle_t blas = nullptr;
    void setup() {
        check(cusparseCreate(&sparse));
        check(cublasCreate(&blas));
    }
    ~Handles() {
        if (blas) cublasDestroy(blas);
        if (sparse) cusparseDestroy(sparse);
    }
};
struct Triangular {
    cusparseSpSVDescr_t desc = nullptr;
    Device<unsigned char> work;
    void setup(cusparseHandle_t handle, const Matrix& matrix, cusparseFillMode_t fill,
               const Vector& input, const Vector& output) {
        cusparseDiagType_t diagonal = CUSPARSE_DIAG_TYPE_UNIT;
        check(cusparseSpMatSetAttribute(matrix.desc, CUSPARSE_SPMAT_FILL_MODE, &fill, sizeof(fill)));
        check(cusparseSpMatSetAttribute(matrix.desc, CUSPARSE_SPMAT_DIAG_TYPE, &diagonal, sizeof(diagonal)));
        check(cusparseSpSV_createDescr(&desc));
        size_t size = 0;
        check(cusparseSpSV_bufferSize(handle, nontranspose, &one, matrix.desc,
            input.desc, output.desc, CUDA_R_64F, CUSPARSE_SPSV_ALG_DEFAULT, desc, &size));
        work.allocate(size);
        check(cusparseSpSV_analysis(handle, nontranspose, &one, matrix.desc,
            input.desc, output.desc, CUDA_R_64F, CUSPARSE_SPSV_ALG_DEFAULT, desc, work.ptr));
    }
    void apply(cusparseHandle_t handle, const Matrix& matrix, const Vector& input,
               const Vector& output) const {
        check(cusparseSpSV_solve(handle, nontranspose, &one, matrix.desc, input.desc,
            output.desc, CUDA_R_64F, CUSPARSE_SPSV_ALG_DEFAULT, desc));
    }
    ~Triangular() { if (desc) cusparseSpSV_destroyDescr(desc); }
};

// The original CalculiX upper triangle and the independently constructed
// resident full CSR represent the same matrix, including explicit zero entries.
struct Original {
    int n, base, nz;
    const int *row, *col;
    const double* a;

    Csr expand() const {
        Csr full;
        full.row.assign(size_t(n)+1, 0);
        for (int i = 0; i < n; ++i) {
            const int begin = row[i]-base, end = row[i+1]-base;
            full.row[i+1] += end - begin;
            for (int k = begin+1; k < end; ++k) ++full.row[col[k]-base+1];
        }
        for (int i = 0; i < n; ++i) full.row[i+1] += full.row[i];
        full.col.resize(full.row[n]);
        full.val.resize(full.row[n]);
        auto next = full.row;
        for (int i = 0; i < n; ++i) {
            const int begin = row[i]-base, end = row[i+1]-base;
            for (int k = begin; k < end; ++k) {
                const int j = col[k]-base;
                int at = next[i]++;
                full.col[at] = j;
                full.val[at] = a[k];
                if (j != i) {
                    at = next[j]++;
                    full.col[at] = i;
                    full.val[at] = a[k];
                }
            }
        }
        return full;
    }

    double norm() const {
        std::vector<double> magnitude(n);
        for (int i = 0; i < n; ++i) {
            for (int k = row[i]-base; k < row[i+1]-base; ++k) {
                const int j = col[k]-base;
                const double value = std::abs(a[k]);
                magnitude[i] += value;
                if (j != i) magnitude[j] += value;
            }
        }
        const double result = *std::max_element(magnitude.begin(), magnitude.end());
        if (!(std::isfinite(result) && result > 0)) throw std::runtime_error("invalid original matrix norm");
        return result;
    }

    void verify(const double* b, const double* x, double norm_a, double& global, double& comp) const {
        std::vector<double> product(n), magnitude(n);
        double norm_b = 0, norm_x = 0;
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(x[i]) || !std::isfinite(b[i]))
                throw std::runtime_error("nonfinite original RHS or candidate solution");
            norm_b = std::max(norm_b, std::abs(b[i]));
            norm_x = std::max(norm_x, std::abs(x[i]));
            for (int k = row[i]-base; k < row[i+1]-base; ++k) {
                const int j = col[k]-base;
                double value = a[k] * x[j];
                product[i] += value;
                magnitude[i] += std::abs(value);
                if (j != i) {
                    value = a[k] * x[i];
                    product[j] += value;
                    magnitude[j] += std::abs(value);
                }
            }
        }
        double worst = 0;
        comp = 0;
        for (int i = 0; i < n; ++i) {
            const double r = std::abs(b[i] - product[i]), scale = magnitude[i] + std::abs(b[i]);
            if (!std::isfinite(r) || !std::isfinite(scale))
                throw std::runtime_error("nonfinite FP64 row verification");
            worst = std::max(worst, r);
            comp = std::max(comp, scale ? r/scale : r);
        }
        const double scale = norm_a * norm_x + norm_b;
        if (!std::isfinite(scale)) throw std::runtime_error("nonfinite FP64 global verification");
        global = scale ? worst/scale : worst;
    }
};

__global__ void undo_pivot(double* x, const double* inverse, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) x[i] *= inverse[i];
}
__global__ void direction(double* p, const double* z, double beta, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) p[i] = beta == 0 ? z[i] : z[i] + beta * p[i];
}
__global__ void iterate(double* x, double* r, const double* p, const double* q, double alpha, int n) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) {
        x[i] += alpha * p[i];
        r[i] -= alpha * q[i];
    }
}

struct Preconditioner {
    virtual ~Preconditioner() = default;
    virtual const char* name() const = 0;
    virtual void apply(const Handles&, const Vector&, const Vector&) const = 0;
};
struct IcPreconditioner : Preconditioner {
    int n = 0;
    Matrix lhs, rhs;
    Vector scaled;
    Device<double> diagonal;
    Triangular lower, upper;

    IcPreconditioner(const Handles& handles, const Original& input, int threads,
                     const Vector& r, const Vector& z) : n(input.n) {
        BlockIC ic(input.row, input.col, input.a, n, input.base, threads);
        const int old_threads = omp_get_max_threads();
        omp_set_num_threads(threads);
        try {
            if (!ic.prepare()) throw std::runtime_error("block IC(0) coefficient preparation rejected");
        } catch (...) {
            omp_set_num_threads(old_threads);
            throw;
        }
        omp_set_num_threads(old_threads);

        Csr l, u;
        l.row.reserve(size_t(n)+1);
        u.row.reserve(size_t(n)+1);
        size_t size = n;
        for (int block = 0; block < ic.blocks; ++block) {
            const int start = int(int64_t(block) * n / ic.blocks);
            const int stop = int(int64_t(block + 1) * n / ic.blocks);
            for (int i = start; i < stop; ++i)
                for (int k = ic.lr[i]; k < ic.lr[i+1]; ++k)
                    if (ic.lc[k] >= start) ++size;
        }
        for (Csr* part : {&l, &u}) {
            part->col.reserve(size);
            part->val.reserve(size);
        }
        for (int block = 0; block < ic.blocks; ++block) {
            const int start = int(int64_t(block) * n / ic.blocks);
            const int stop = int(int64_t(block + 1) * n / ic.blocks);
            for (int i = start; i < stop; ++i) {
                if (!(std::isfinite(ic.inverse_pivot[i]) && ic.inverse_pivot[i] > 0))
                    throw std::runtime_error("invalid block IC(0) pivot");
                l.row.push_back(int(l.col.size()));
                u.row.push_back(int(u.col.size()));
                for (int k = ic.lr[i]; k < ic.lr[i+1]; ++k) {
                    const int j = ic.lc[k];
                    if (j >= start) {
                        const double factor = ic.lower_factor[k];
                        if (!std::isfinite(factor)) throw std::runtime_error("invalid block IC(0) coefficient");
                        l.col.push_back(j);
                        l.val.push_back(factor);
                    }
                }
                l.col.push_back(i);
                l.val.push_back(one);
                u.col.push_back(i);
                u.val.push_back(one);
                for (int k = input.row[i]-input.base+1; k < input.row[i+1]-input.base; ++k) {
                    const int j = input.col[k]-input.base;
                    if (j >= stop) break;
                    u.col.push_back(j);
                    u.val.push_back(ic.lower_factor[ic.mirror[k]]);
                }
            }
        }
        l.row.push_back(int(l.col.size()));
        u.row.push_back(int(u.col.size()));
        if (l.col.size() != size || u.col.size() != size)
            throw std::runtime_error("invalid block IC(0) layout");
        lhs.setup(n, l);
        rhs.setup(n, u);
        diagonal.set(ic.inverse_pivot);
        scaled.setup(n);
        lower.setup(handles.sparse, lhs, CUSPARSE_FILL_MODE_LOWER, r, scaled);
        upper.setup(handles.sparse, rhs, CUSPARSE_FILL_MODE_UPPER, scaled, z);
    }
    const char* name() const override { return "v100_block_ic"; }
    void apply(const Handles& handles, const Vector& r, const Vector& z) const override {
        lower.apply(handles.sparse, lhs, r, scaled);
        undo_pivot<<<grid_count(n), cuda_threads>>>(scaled.val.ptr, diagonal.ptr, n);
        check(cudaGetLastError());
        upper.apply(handles.sparse, rhs, scaled, z);
    }
};

#include "grid.cuh"

struct Session {
    Original original;
    Handles handles;
    Matrix A;
    Vector b, x, r, p, q, z;
    Device<unsigned char> spmv_work;
    std::unique_ptr<Preconditioner> preconditioner;
    double norm_a = 0;
    int iterations = 0;
    double seconds_limit;
    uint64_t reserve_bytes;

    Session(const Original& input, int method, uint64_t reserve, uint64_t cap,
            int threads, double time_limit) : original(input), seconds_limit(time_limit), reserve_bytes(reserve) {
        check(cudaSetDevice(0));
        cudaDeviceProp info{};
        check(cudaGetDeviceProperties(&info, 0));
        if (!ppm_v100::supported(info.name,info.major,info.minor))
            throw std::runtime_error("Unsupported CUDA device zero for iterative solver");
        handles.setup();
        size_t free_before = 0, total = 0;
        check(cudaMemGetInfo(&free_before, &total));
        const uint64_t estimate = (method == 2 ? 24ULL : 72ULL) * original.nz
                                + 192ULL * original.n + 96 * mib;
        if (estimate > free_before || free_before - estimate < reserve || (cap && estimate > cap))
            throw std::runtime_error("predicted iterative GPU memory exceeds budget");

        norm_a = original.norm();
        A.setup(original.n, original.expand());
        for (auto* v : {&b, &x, &r, &p, &q, &z}) v->setup(original.n);
        size_t work = 0;
        check(cusparseSpMV_bufferSize(handles.sparse, nontranspose, &one, A.desc, p.desc,
            &zero, q.desc, CUDA_R_64F, spmv_algorithm, &work));
        spmv_work.allocate(work);
        check(cusparseSpMV_preprocess(handles.sparse, nontranspose, &one, A.desc, p.desc,
            &zero, q.desc, CUDA_R_64F, spmv_algorithm, spmv_work.ptr));
        if (method == 2) {
            preconditioner = std::make_unique<GridPreconditioner>(original.n);
        } else {
            preconditioner = std::make_unique<IcPreconditioner>(handles, original, threads, r, z);
        }
        check(cudaDeviceSynchronize());
        size_t free_after = 0;
        check(cudaMemGetInfo(&free_after, &total));
        const uint64_t consumed = free_before > free_after ? free_before - free_after : 0;
        if (free_after < reserve || (cap && consumed > cap))
            throw std::runtime_error("observed iterative GPU memory exceeds budget");
    }

    void multiply(const double& alpha, const Vector& input, const double& beta, const Vector& output) const {
        check(cusparseSpMV(handles.sparse, nontranspose, &alpha, A.desc, input.desc, &beta,
            output.desc, CUDA_R_64F, spmv_algorithm, spmv_work.ptr));
    }

    void solve_one(const double* rhs, double* solution) {
        const int n = original.n, blocks = grid_count(n);
        const size_t bytes = sizeof(double)*size_t(n);
        const auto begin = Clock::now();
        b.val.upload(rhs, n);
        double bn = 0;
        check(cublasDnrm2(handles.blas, n, b.val.ptr, 1, &bn));
        if (!std::isfinite(bn)) throw std::runtime_error("nonfinite device RHS norm");
        if (bn == 0) {
            std::fill(solution, solution+n, zero);
            return;
        }
        check(cudaMemset(x.val.ptr, 0, bytes));
        check(cudaMemcpyAsync(r.val.ptr, b.val.ptr, bytes, cudaMemcpyDeviceToDevice));
        double rho = 0;
        bool restart = true;
        const int limit = std::strcmp(preconditioner->name(), "v100_spectral") == 0 ? 250 : 1200;
        for (int i = 0; i < limit; ++i) {
            double current_rho = 0, pq = 0, rn = 0;
            preconditioner->apply(handles, r, z);
            check(cublasDdot(handles.blas, n, r.val.ptr, 1, z.val.ptr, 1, &current_rho));
            if (!(std::isfinite(current_rho) && current_rho > 0))
                throw std::runtime_error("nonpositive FP64 preconditioner curvature");
            const double beta = restart ? zero : current_rho / rho;
            if (!std::isfinite(beta)) throw std::runtime_error("nonfinite FP64 PCG direction");
            direction<<<blocks, cuda_threads>>>(p.val.ptr, z.val.ptr, beta, n);
            check(cudaGetLastError());
            multiply(one, p, zero, q);
            check(cublasDdot(handles.blas, n, p.val.ptr, 1, q.val.ptr, 1, &pq));
            if (!(std::isfinite(pq) && pq > 0))
                throw std::runtime_error("nonpositive FP64 matrix curvature");
            const double alpha = current_rho / pq;
            if (!std::isfinite(alpha)) throw std::runtime_error("nonfinite FP64 PCG step");
            iterate<<<blocks, cuda_threads>>>(x.val.ptr, r.val.ptr, p.val.ptr, q.val.ptr, alpha, n);
            check(cudaGetLastError());
            check(cublasDnrm2(handles.blas, n, r.val.ptr, 1, &rn));
            iterations = i+1;
            double relative = rn / bn;
            if (!std::isfinite(relative)) throw std::runtime_error("nonfinite FP64 recurrence residual");
            rho = current_rho;
            restart = false;
            if (relative <= 2e-12) {
                check(cudaMemcpyAsync(r.val.ptr, b.val.ptr, bytes, cudaMemcpyDeviceToDevice));
                // Use the same analyzed descriptors with a zeroed work vector.
                check(cublasDcopy(handles.blas, n, x.val.ptr, 1, p.val.ptr, 1));
                multiply(one, p, zero, q);
                check(cublasDaxpy(handles.blas, n, &minus_one, q.val.ptr, 1, r.val.ptr, 1));
                check(cublasDnrm2(handles.blas, n, r.val.ptr, 1, &rn));
                relative = rn / bn;
                if (!std::isfinite(relative)) throw std::runtime_error("nonfinite FP64 true residual");
                if (relative <= 2e-12) {
                    check(cudaMemcpy(solution, x.val.ptr, bytes, cudaMemcpyDeviceToHost));
                    return;
                }
                restart = true;
            }
            if (elapsed(begin) > seconds_limit) throw std::runtime_error("FP64 PCG time limit reached");
        }
        throw std::runtime_error("FP64 PCG iteration limit reached");
    }

    void solve(const double* rhs, double* solution, int count, IterativeReport& report) {
        check(cudaSetDevice(0));
        size_t free = 0, total = 0;
        check(cudaMemGetInfo(&free, &total));
        if (free < reserve_bytes) throw std::runtime_error("live iterative GPU reserve unavailable");
        for (int j = 0; j < count; ++j) {
            const size_t offset = size_t(j)*original.n;
            iterations = 0;
            solve_one(rhs+offset, solution+offset);
            double global = 0, component = 0;
            original.verify(rhs+offset, solution+offset, norm_a, global, component);
            report.iterations = std::max(report.iterations, iterations);
            report.normwise = std::max(report.normwise, global);
            report.componentwise = std::max(report.componentwise, component);
            if (!(global <= 1e-9 && component <= 1e-9))
                throw std::runtime_error("original FP64 residual gate rejected candidate");
        }
    }
};

void reason_text(char* out, size_t capacity, const char* message) {
    if (out && capacity) std::snprintf(out, capacity, "%s", message);
}
}

extern "C" __declspec(dllexport) void* __cdecl ccx_iterative_create(
    int n, int method, const int* row, const int* col, const double* values, int threads,
    unsigned long long reserve, unsigned long long cap, int time_limit,
    char* reason, size_t reason_size, IterativeReport* report) {
    const auto start = Clock::now();
    try {
        auto state = std::make_unique<Session>(
            Original{n, row[0], row[n]-row[0], row, col, values},
            method, reserve, cap, threads, time_limit);
        *report = IterativeReport{state->preconditioner->name(), 0, -1, -1, elapsed(start)};
        return state.release();
    } catch (const std::exception& e) {
        reason_text(reason, reason_size, e.what());
    } catch (...) {
        reason_text(reason, reason_size, "unknown iterative allocation failure");
    }
    return nullptr;
}

extern "C" __declspec(dllexport) int __cdecl ccx_iterative_solve(
    void* state, const double* b, double* x, int count, char* reason,
    size_t reason_size, IterativeReport* report) {
    const auto start = Clock::now();
    auto& session = *static_cast<Session*>(state);
    *report = IterativeReport{session.preconditioner->name(), 0, 0, 0, 0};
    try {
        session.solve(b, x, count, *report);
        report->seconds = elapsed(start);
        return 1;
    } catch (const std::exception& e) {
        reason_text(reason, reason_size, e.what());
    } catch (...) {
        reason_text(reason, reason_size, "unknown iterative solve failure");
    }
    report->iterations = std::max(report->iterations, session.iterations);
    report->seconds = elapsed(start);
    return 0;
}

extern "C" __declspec(dllexport) void __cdecl ccx_iterative_destroy(void* state) {
    cudaSetDevice(0);
    delete static_cast<Session*>(state);
}

