/* Isolated CUDA element backend; C ABI shared with the native LP64 solver. */
#include "../cuda_targets.h"
#include "element_stiffness.cuh"
#include "element_results.cuh"
#include <stdio.h>
#include <string.h>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <algorithm>

namespace {
std::mutex element_mutex;
struct CcxCudaError : std::runtime_error {
 cudaError_t code;
 CcxCudaError(cudaError_t c,const char *where)
  : std::runtime_error(std::string(where)+": "+cudaGetErrorString(c)),code(c){}
};
void checked(cudaError_t code,const char *where) {
    if(code!=cudaSuccess) throw CcxCudaError(code,where);
}
struct Buffers {
    double *x=nullptr,*u=nullptr,*s=nullptr,*e=nullptr,*nu=nullptr,*k=nullptr;
    double *strain=nullptr,*pk2=nullptr,*cauchy=nullptr,*force=nullptr;
    int *nl=nullptr,*status=nullptr;
    cudaEvent_t start=nullptr,stop=nullptr;
    bool initialized=false,attempted=false;
    static constexpr int capacity=4096;
    void init() {
        checked(cudaSetDevice(0),"set CUDA device");
        if(initialized)return;
        if(attempted)throw std::runtime_error("Element backend initialization previously failed");
        attempted=true;
        cudaDeviceProp p{};
        checked(cudaGetDeviceProperties(&p,0),"get device");
        if(!ppm_v100::supported(p.name,p.major,p.minor))
            throw std::runtime_error("Unsupported CUDA device zero for element assembly");
        checked(cudaMalloc(&x,capacity*30*sizeof(double)),"allocate coordinates");
        checked(cudaMalloc(&u,capacity*30*sizeof(double)),"allocate displacement");
        checked(cudaMalloc(&s,capacity*24*sizeof(double)),"allocate stress");
        checked(cudaMalloc(&e,capacity*4*sizeof(double)),"allocate Young modulus");
        checked(cudaMalloc(&nu,capacity*4*sizeof(double)),"allocate Poisson ratio");
        checked(cudaMalloc(&k,capacity*465*sizeof(double)),"allocate local stiffness");
        checked(cudaMalloc(&nl,capacity*sizeof(int)),"allocate flags");
        checked(cudaMalloc(&status,capacity*sizeof(int)),"allocate status");
        checked(cudaMalloc(&strain,capacity*24*sizeof(double)),"allocate strain");
        checked(cudaMalloc(&pk2,capacity*24*sizeof(double)),"allocate PK2");
        checked(cudaMalloc(&cauchy,capacity*24*sizeof(double)),"allocate Cauchy");
        checked(cudaMalloc(&force,capacity*30*sizeof(double)),"allocate force");
        checked(cudaEventCreate(&start),"create timer");
        checked(cudaEventCreate(&stop),"create timer");
        initialized=true;
        fprintf(stderr,"[CCX-elements] backend=CUDA device=%s precision=FP64 fmad=off chunk=%d\n",p.name,capacity);
    }
};
Buffers buffers; // CUDA resources stay alive until process exit, shared with cuDSS primary context.
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_results_v2(
    int ne,const double *co,const double *u,const double *young,const double *nu,
    const int *nlgeom,double *strain,double *pk2,double *cauchy,double *force,int *status,int download_mask) {
    /* The unchanged kernel computes and checks every field; only D2H is selective. */
    if(ne<0 || download_mask<0 || download_mask>15 ||
       (ne && (!co||!u||!young||!nu||!nlgeom||!status||
        ((download_mask&1)&&!strain)||((download_mask&2)&&!pk2)||
        ((download_mask&4)&&!cauchy)||((download_mask&8)&&!force))))return -1;
    if(!ne)return 0;
    std::lock_guard<std::mutex> guard(element_mutex);
    const auto begin=std::chrono::steady_clock::now();
    double kernel_ms=0;
    try {
        buffers.init();
        for(int first=0;first<ne;first+=Buffers::capacity) {
            const int n=std::min(Buffers::capacity,ne-first);
            const size_t offset=static_cast<size_t>(first);
            checked(cudaMemcpy(buffers.x,co+offset*30,n*30*sizeof(double),cudaMemcpyHostToDevice),"results upload x");
            checked(cudaMemcpy(buffers.u,u+offset*30,n*30*sizeof(double),cudaMemcpyHostToDevice),"results upload u");
            checked(cudaMemcpy(buffers.e,young+offset*4,n*4*sizeof(double),cudaMemcpyHostToDevice),"results upload E");
            checked(cudaMemcpy(buffers.nu,nu+offset*4,n*4*sizeof(double),cudaMemcpyHostToDevice),"results upload nu");
            checked(cudaMemcpy(buffers.nl,nlgeom+offset,n*sizeof(int),cudaMemcpyHostToDevice),"results upload flags");
            checked(cudaEventRecord(buffers.start),"results start timer");
            ccx_c3d10_results_kernel<<<n,32>>>(buffers.x,buffers.u,buffers.e,buffers.nu,buffers.nl,
                buffers.strain,buffers.pk2,buffers.cauchy,buffers.force,buffers.status,n);
            checked(cudaGetLastError(),"launch results kernel");
            checked(cudaEventRecord(buffers.stop),"results stop timer");
            checked(cudaMemcpy(status+offset,buffers.status,n*sizeof(int),cudaMemcpyDeviceToHost),"results download status");
            if(download_mask&1) checked(cudaMemcpy(strain+offset*24,buffers.strain,n*24*sizeof(double),cudaMemcpyDeviceToHost),"download strain");
            if(download_mask&2) checked(cudaMemcpy(pk2+offset*24,buffers.pk2,n*24*sizeof(double),cudaMemcpyDeviceToHost),"download PK2");
            if(download_mask&4) checked(cudaMemcpy(cauchy+offset*24,buffers.cauchy,n*24*sizeof(double),cudaMemcpyDeviceToHost),"download Cauchy");
            if(download_mask&8) checked(cudaMemcpy(force+offset*30,buffers.force,n*30*sizeof(double),cudaMemcpyDeviceToHost),"download internal force");
            float ms=0;checked(cudaEventElapsedTime(&ms,buffers.start,buffers.stop),"results elapsed timer");
            kernel_ms+=ms;
        }
        const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
        const unsigned long long bytes=static_cast<unsigned long long>(ne)*
            (sizeof(int)+sizeof(double)*(24*((download_mask&1)!=0)+24*((download_mask&2)!=0)+
             24*((download_mask&4)!=0)+30*((download_mask&8)!=0)));
        fprintf(stderr,"[CCX-elements] operation=results elements=%d download_mask=%d download_bytes=%llu kernel_seconds=%.9f backend_total_seconds=%.9f\n",
            ne,download_mask,bytes,kernel_ms*0.001,seconds);fflush(stderr);
        return 0;
    }catch(const std::exception &e){
        fprintf(stderr,"[CCX-elements] FATAL CUDA results: %s\n",e.what());fflush(stderr);return -2;
    }
}
/* Preserve all-output ABI for existing callers and the independent oracle. */
extern "C" __declspec(dllexport) int __cdecl ccx_elements_results_v1(
    int ne,const double *co,const double *u,const double *young,const double *nu,
    const int *nlgeom,double *strain,double *pk2,double *cauchy,double *force,int *status) {
    return ccx_elements_results_v2(ne,co,u,young,nu,nlgeom,strain,pk2,cauchy,force,status,15);
}
extern "C" __declspec(dllexport) int __cdecl ccx_elements_ke_v1(
    int ne,const double *co,const double *u,const double *stress,
    const double *young,const double *poisson,const int *nlgeom,
    double *out,int *status) {
    if(ne<0 || (ne&&(!co||!u||!stress||!young||!poisson||!nlgeom||!out||!status)))return -1;
    if(!ne)return 0;
    std::lock_guard<std::mutex> guard(element_mutex);
    const auto begin=std::chrono::steady_clock::now();
    double kernel_ms=0.0;
    try {
        buffers.init();
        for(int first=0;first<ne;first+=Buffers::capacity) {
            const size_t n=std::min(Buffers::capacity,ne-first);
            const size_t offset=static_cast<size_t>(first);
            checked(cudaMemcpy(buffers.x,co+offset*30,n*30*sizeof(double),cudaMemcpyHostToDevice),"upload x");
            checked(cudaMemcpy(buffers.u,u+offset*30,n*30*sizeof(double),cudaMemcpyHostToDevice),"upload u");
            checked(cudaMemcpy(buffers.s,stress+offset*24,n*24*sizeof(double),cudaMemcpyHostToDevice),"upload S");
            checked(cudaMemcpy(buffers.e,young+offset*4,n*4*sizeof(double),cudaMemcpyHostToDevice),"upload E");
            checked(cudaMemcpy(buffers.nu,poisson+offset*4,n*4*sizeof(double),cudaMemcpyHostToDevice),"upload nu");
            checked(cudaMemcpy(buffers.nl,nlgeom+offset,n*sizeof(int),cudaMemcpyHostToDevice),"upload flags");
            checked(cudaEventRecord(buffers.start),"start timer");
            ccx_c3d10_stiffness_kernel<<<static_cast<unsigned>(n),128>>>(
                buffers.x,buffers.u,buffers.s,buffers.e,buffers.nu,buffers.nl,buffers.k,buffers.status,n);
            checked(cudaGetLastError(),"launch stiffness kernel");
            checked(cudaEventRecord(buffers.stop),"stop timer");
            checked(cudaMemcpy(status+offset,buffers.status,n*sizeof(int),cudaMemcpyDeviceToHost),"download status");
            checked(cudaMemcpy(out+offset*465,buffers.k,n*465*sizeof(double),cudaMemcpyDeviceToHost),"download stiffness");
            float ms=0;
            checked(cudaEventElapsedTime(&ms,buffers.start,buffers.stop),"elapsed timer");
            kernel_ms+=ms;
        }
        const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
        fprintf(stderr,"[CCX-elements] operation=ke elements=%d kernel_seconds=%.9f backend_total_seconds=%.9f\n",
            ne,kernel_ms*0.001,seconds);
        fflush(stderr);
        return 0;
    } catch(const std::exception &e) {
        fprintf(stderr,"[CCX-elements] FATAL CUDA Ke: %s\n",e.what());fflush(stderr);
        return -2;
    }
}
#include "assembly_backend.cuh"
#include "tiled_assembly.cuh"
#include "gpu_assembly_map.cuh"
#include "gpu_error_estimator.cuh"
#include "gpu_symbolic_structure.cuh"
