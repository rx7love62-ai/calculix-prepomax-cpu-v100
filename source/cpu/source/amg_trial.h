#ifndef QA_AMG_TRIAL_H
#define QA_AMG_TRIAL_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    QA_AMG_OK, QA_AMG_INELIGIBLE, QA_AMG_CAPACITY, QA_AMG_CURVATURE,
    QA_AMG_ITERATIONS, QA_AMG_NONFINITE, QA_AMG_LIBRARY, QA_AMG_BACKWARD, QA_AMG_BREAKDOWN, QA_AMG_STAGNATION
} QaAmgStatus;

typedef struct {
    int iterations, method;
    double relative_residual;
    uint64_t predicted_bytes;
    uint64_t hierarchy_bytes;
} QaAmgReport;

#ifdef __cplusplus
extern "C" {
#endif
QaAmgStatus qa_amg(const int *rows, const int *columns, const double *values,
                  int n, int base, const double *rhs, double *solution,
                  uint64_t available, int maximum, double tolerance, int method, bool limit_stagnation, QaAmgReport *report);
#ifdef __cplusplus
}
#endif
#endif
