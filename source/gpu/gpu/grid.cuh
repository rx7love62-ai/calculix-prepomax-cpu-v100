// Included by iterative.cu after the shared CUDA wrappers.
using GridHeader = ccx_cert::GridHeader;

struct GridMapping {
    HANDLE file = nullptr;
    const void* contents = nullptr;
    GridMapping() = default;
    GridMapping(const GridMapping&) = delete;
    GridMapping& operator=(const GridMapping&) = delete;
    ~GridMapping() {
        if (contents) UnmapViewOfFile(contents);
        if (file) CloseHandle(file);
    }
    const void* open(int n) {
        wchar_t name[260]{};
        const DWORD length = GetEnvironmentVariableW(L"CCX_CERT_GRID_MAPPING", name, 260);
        if (length == 0 || length >= 260)
            throw std::runtime_error("certified Cartesian grid mapping is unavailable");
        file = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (!file) throw std::runtime_error("certified Cartesian grid mapping failed to open");
        contents = MapViewOfFile(file, FILE_MAP_READ, 0, 0, sizeof(GridHeader) + sizeof(int)*size_t(n));
        if (!contents) throw std::runtime_error("certified Cartesian grid equation count does not match");
        return contents;
    }
};

using LapackDsygv = int (__cdecl*)(int, int, char, char, int, double*, int, double*, int, double*);
constexpr int lapack_row_major = 101;
constexpr int max_axis_nodes = 512;
struct AxisBasis {
    std::vector<double> eigenvalues, modes;
};

AxisBasis basis(LapackDsygv solve, int nodes, int condition, double h) {
    const int left = condition & 1, right = (condition >> 1) & 1;
    const int n = nodes - left - right;
    if (nodes < 2 || nodes > max_axis_nodes || n < 1 || condition < 0 || condition > 3 ||
        !(std::isfinite(h) && h > 0))
        throw std::runtime_error("invalid geometry of Cartesian axis");
    AxisBasis result;
    result.eigenvalues.resize(n);
    result.modes.resize(size_t(n)*n);
    std::vector<double> mass(size_t(n)*n);
    for (int i = 0; i < n; ++i) {
        const bool is_domain_endpoint = i + left == 0 || i + left == nodes - 1;
        const double elements = is_domain_endpoint ? 1.0 : 2.0;
        result.modes[size_t(i)*n+i] = elements / h;
        mass[size_t(i)*n+i] = elements * h / 3;
        if (i+1 < n) {
            result.modes[size_t(i)*n+i+1] = -1 / h;
            mass[size_t(i)*n+i+1] = h / 6;
        }
    }
    if (solve(lapack_row_major, 1, 'V', 'U', n, result.modes.data(), n,
              mass.data(), n, result.eigenvalues.data()) != 0)
        throw std::runtime_error("generalized Cartesian axis eigenbasis failed");
    const double scale = 1.0 / (h*h);
    if (!std::isfinite(scale) || scale <= 0)
        throw std::runtime_error("Cartesian spacing exceeds FP64 range");
    for (double& eig : result.eigenvalues) {
        if (!std::isfinite(eig) || eig < -1e-12 * scale)
            throw std::runtime_error("invalid Cartesian eigenvalue");
        if (std::abs(eig) <= 1e-13 * scale) eig = 0;
    }
    return result;
}

__global__ void gather(int n, const double* source, const int* map, double* target) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) target[i] = source[map[i]];
}
__global__ void spectral_scale(int n, double* target, const double* scale) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) target[i] *= scale[i];
}
__global__ void scatter(int n, const double* source, const int* map, double* target) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) target[map[i]] = source[i];
}

struct TensorComponent {
    int n = 0, nx = 0, ny = 0, nz = 0;
    Device<int> map;
    Device<double> inverse, modes;
    void setup(const GridHeader& grid, int component, const int* eq, LapackDsygv solve) {
        AxisBasis axes[3];
        std::vector<double> basis_values;
        for (int axis = 0; axis < 3; ++axis) {
            axes[axis] = basis(solve, grid.full_nodes[axis], grid.ends[component][axis], grid.spacing[axis]);
            const auto& values = axes[axis].modes;
            basis_values.insert(basis_values.end(), values.begin(), values.end());
        }
        nx = int(axes[0].eigenvalues.size());
        ny = int(axes[1].eigenvalues.size());
        nz = int(axes[2].eigenvalues.size());
        n = nx * ny * nz;
        std::vector<double> reciprocal;
        reciprocal.reserve(n);
        const double normal = grid.lambda + 2*grid.mu;
        double weights[3] = {grid.mu, grid.mu, grid.mu};
        weights[component] = normal;
        for (double z : axes[2].eigenvalues)
            for (double y : axes[1].eigenvalues)
                for (double x : axes[0].eigenvalues) {
                    const double value = weights[0]*x + weights[1]*y + weights[2]*z;
                    if (!(std::isfinite(value) && value > 0 && std::isfinite(1/value)))
                        throw std::runtime_error("Cartesian modal diagonal is not positive");
                    reciprocal.push_back(1/value);
                }
        map.allocate(n);
        map.upload(eq, n);
        modes.set(basis_values);
        inverse.set(reciprocal);
    }

    void apply(cublasHandle_t handle, const double* residual, double* result,
               double* a, double* b) const {
        const int xy = nx * ny;
        const double* vx = modes.ptr;
        const double* vy = vx + nx*nx;
        const double* vz = vy + ny*ny;
        const int blocks = grid_count(n);

        // x is the contiguous axis in both the published map and each tensor.
        // The row-major fields and eigenvector matrices are viewed as transposes.
        gather<<<blocks, cuda_threads>>>(n, residual, map.ptr, a);
        check(cublasDgemm(handle, CUBLAS_OP_N, CUBLAS_OP_T, xy, nz, nz,
            &one, a, xy, vz, nz, &zero, b, xy));
        check(cublasDgemmStridedBatched(handle, CUBLAS_OP_N, CUBLAS_OP_T, nx, ny, ny,
            &one, b, nx, xy, vy, ny, 0, &zero, a, nx, xy, nz));
        check(cublasDgemm(handle, CUBLAS_OP_N, CUBLAS_OP_N, nx, ny*nz, nx,
            &one, vx, nx, a, nx, &zero, b, nx));
        spectral_scale<<<blocks, cuda_threads>>>(n, b, inverse.ptr);
        check(cublasDgemm(handle, CUBLAS_OP_T, CUBLAS_OP_N, nx, ny*nz, nx,
            &one, vx, nx, b, nx, &zero, a, nx));
        check(cublasDgemmStridedBatched(handle, CUBLAS_OP_N, CUBLAS_OP_N, nx, ny, ny,
            &one, a, nx, xy, vy, ny, 0, &zero, b, nx, xy, nz));
        check(cublasDgemm(handle, CUBLAS_OP_N, CUBLAS_OP_N, xy, nz, nz,
            &one, b, xy, vz, nz, &zero, a, xy));
        scatter<<<blocks, cuda_threads>>>(n, a, map.ptr, result);
        check(cudaGetLastError());
    }
};

struct GridPreconditioner : Preconditioner {
    TensorComponent components[3];
    Device<double> temporary, work;
    explicit GridPreconditioner(int n) {
        GridMapping mapping;
        const auto* raw = static_cast<const unsigned char*>(mapping.open(n));
        GridHeader grid{};
        std::memcpy(&grid, raw, sizeof(grid));
        const int* eq = reinterpret_cast<const int*>(raw+sizeof(grid));
        if (std::memcmp(grid.magic, "CCXFD01", sizeof(grid.magic)) || grid.total_n != n ||
            !std::isfinite(grid.lambda) || !std::isfinite(grid.mu) || !(grid.mu > 0) ||
            !(3*grid.lambda + 2*grid.mu > 0) || !std::isfinite(grid.lambda + 2*grid.mu))
            throw std::runtime_error("invalid certified Cartesian grid header");
        size_t total = 0;
        for (int i = 0; i < 3; ++i) {
            size_t size = 1;
            for (int axis = 0; axis < 3; ++axis) {
                const int nodes = grid.full_nodes[axis], ends = grid.ends[i][axis];
                if (nodes < 2 || nodes > max_axis_nodes || ends < 0 || ends > 3)
                    throw std::runtime_error("invalid certified Cartesian grid dimensions");
                const int dim = nodes - (ends&1) - ((ends>>1)&1);
                if (dim < 1) throw std::runtime_error("empty certified Cartesian component");
                size *= dim;
            }
            total += size;
        }
        if (total != size_t(n)) throw std::runtime_error("certified Cartesian grid dof count differs");
        std::vector<unsigned char> seen(n);
        for (int i = 0; i < n; ++i) {
            if (eq[i] < 0 || eq[i] >= n || seen[eq[i]])
                throw std::runtime_error("certified Cartesian equations are not a permutation");
            seen[eq[i]] = 1;
        }

        // libopenblas is already loaded by the inherited CalculiX executable.
        const auto module = GetModuleHandleW(L"libopenblas.dll");
        const auto solve = module ? reinterpret_cast<LapackDsygv>(GetProcAddress(module, "LAPACKE_dsygv")) : nullptr;
        if (!solve) throw std::runtime_error("native LAPACK generalized eigenproblem is unavailable");
        int offset = 0, largest = 0;
        for (int i = 0; i < 3; ++i) {
            components[i].setup(grid, i, eq+offset, solve);
            largest = std::max(largest, components[i].n);
            offset += components[i].n;
        }
        temporary.allocate(largest);
        work.allocate(largest);
    }
    const char* name() const override { return "v100_spectral"; }
    void apply(const Handles& handles, const Vector& r, const Vector& z) const override {
        for (const auto& component : components)
            component.apply(handles.blas, r.val.ptr, z.val.ptr, temporary.ptr, work.ptr);
    }
};

