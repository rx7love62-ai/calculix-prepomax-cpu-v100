/* Local C ABI declaration only. No Intel headers or implementation copied.
 * This build forwards the one required service call to the selected DLL.
 */
#ifndef CCX_NATIVE_MKL_SERVICE_H
#define CCX_NATIVE_MKL_SERVICE_H
#define MKL_DOMAIN_PARDISO 4
#define MKL_DOMAIN_BLAS 1
int mkl_domain_set_num_threads(int threads, int domain);
#endif
