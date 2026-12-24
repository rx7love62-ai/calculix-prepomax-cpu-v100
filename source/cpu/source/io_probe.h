#ifndef QA_IO_PROBE_H
#define QA_IO_PROBE_H

#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>

bool probe_start_mkl(const wchar_t *runtime_path, const wchar_t *factor_prefix);
void probe_begin(uint64_t factor, int phase);
bool probe_finish(int provider_error);

#ifdef QA_IO_PROBE_FIXTURE
bool probe_attach(const wchar_t *module_path, const unsigned char digest[32],
                  const wchar_t *factor_prefix, const wchar_t *log_path);
#endif

#endif
