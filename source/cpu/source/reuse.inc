/* The previous verified solution needs only two vectors. The fingerprint covers
   the exact CSR bytes. Adoption always recomputes the full current FP64 residual. */
typedef struct {
    int n, nnz, mtype, base;
    unsigned char digest[3][32];
    double *vectors;
    double rhs_max;
} SolveHistory;

static SolveHistory history;

static void clear_reuse(void)
{
    free(history.vectors);
    memset(&history, 0, sizeof(history));
}

static bool matrix_fingerprint(const Call *c)
{
    if (matrix.digested) return true;
    const uint64_t nnz = (uint64_t)c->rows[matrix.n] - matrix.base;
    const uint64_t sizes[3] = {((uint64_t)matrix.n + 1) * sizeof(int),
                              nnz * sizeof(int), nnz * sizeof(double)};
    const void *const buffers[3] = {c->rows, c->columns, c->values};
    for (unsigned i = 0; i < 3; ++i) {
        if (sizes[i] > ULONG_MAX ||
            BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (unsigned char *)buffers[i],
                       (ULONG)sizes[i], matrix.digest[i], sizeof(matrix.digest[i])) < 0) {
            return false;
        }
    }
    matrix.digested = true;
    return true;
}

static double residual(const Call *c, const double *b, const double *x);

static bool try_reuse(const Call *c, double *backward)
{
    if (!history.vectors) return false;
    const int n = matrix.n;
    if (*c->nrhs != 1 || history.n != n || history.mtype != matrix.mtype ||
        history.base != matrix.base || history.nnz != c->rows[n] - matrix.base ||
        !matrix_fingerprint(c) || memcmp(matrix.digest, history.digest, sizeof(history.digest))) {
        clear_reuse();
        record("CPU_REUSE factor=%llu used=0 reason=matrix", matrix.sequence);
        return false;
    }

    const double *const old_rhs = history.vectors;
    const double *const old_x = old_rhs + n;
    double bmax = 0.0;
    for (int i = 0; i < n; ++i) bmax = max_double(bmax, fabs(c->b[i]));
    if (bmax > 0.0 && history.rhs_max > 0.0) {
        double dot_old = 0.0, dot_rhs = 0.0, bnorm = 0.0;
        for (int i = 0; i < n; ++i) {
            const double old = old_rhs[i] / history.rhs_max;
            const double rhs = c->b[i] / bmax;
            dot_old += old * old;
            dot_rhs += old * rhs;
            bnorm += rhs * rhs;
        }
        const double scaled_alpha = dot_rhs / dot_old;
        double projected_error = 0.0;
        for (int i = 0; i < n; ++i) {
            const double delta = c->b[i] / bmax - scaled_alpha * (old_rhs[i] / history.rhs_max);
            projected_error += delta * delta;
        }
        const double alpha = scaled_alpha * (bmax / history.rhs_max);
        if (isfinite(alpha) && sqrt(projected_error / bnorm) <= ICCG_RELATIVE_LIMIT) {
            for (int i = 0; i < n; ++i) c->x[i] = old_x[i] * alpha;
            const double eta = residual(c, c->b, c->x);
            if (isfinite(eta) && eta <= BACKWARD_LIMIT) {
                double norm = 0.0;
                for (int i = 0; i < n; ++i) {
                    const double scaled = matrix.work[i] / bmax;
                    norm += scaled * scaled;
                }
                const double relative = sqrt(norm / bnorm);
                if (isfinite(relative) && relative <= ICCG_RELATIVE_LIMIT) {
                    record("CPU_REUSE factor=%llu used=1 iterations=0 relative=%.17g backward=%.17g",
                           matrix.sequence, relative, eta);
                    *backward = eta;
                    return true;
                }
            }
        }
    }
    clear_reuse();
    record("CPU_REUSE factor=%llu used=0 reason=rhs_or_residual", matrix.sequence);
    return false;
}

static void remember_solution(const Call *c)
{
    const size_t bytes = (size_t)matrix.n * sizeof(double);
    if (*c->nrhs != 1 || bytes * 2 > 16 * MIB) return;
    double rhs_max = 0.0;
    for (int i = 0; i < matrix.n; ++i) rhs_max = max_double(rhs_max, fabs(c->b[i]));
    if (rhs_max == 0.0) {
        clear_reuse();
        return;
    }
    if (!history.vectors) {
        if (bytes * 2 >= available_bytes(33) / 8 || !matrix_fingerprint(c)) return;
        history.vectors = malloc(2 * bytes);
        if (!history.vectors) return;
    }
    history.n = matrix.n;
    history.nnz = c->rows[matrix.n] - matrix.base;
    history.mtype = matrix.mtype;
    history.base = matrix.base;
    history.rhs_max = rhs_max;
    memcpy(history.digest, matrix.digest, sizeof(history.digest));
    memcpy(history.vectors, c->b, bytes);
    memcpy(history.vectors + matrix.n, c->x, bytes);
}
