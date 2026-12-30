/* Modified for the Windows V100 solver, 2026-12-20. See CHANGES.md. */
/* Derived from CalculiX 2.22 errorestimator.f and calceigenvalues.f.
 * Copyright (C) 1998-2024 Guido Dhondt. GNU GPL version 2; no warranty.
 * Mechanical ordinary C3D10 only. Compile FP64, --fmad=false, no fast math.
 * The native caller validates lakon, connectivity bounds and cflag scope.
 * This header is included after elements.cu's checked/buffers definitions.
 */
#ifndef CCX_GPU_ERROR_ESTIMATOR_CUH
#define CCX_GPU_ERROR_ESTIMATOR_CUH
#include <climits>
#include <cstddef>
#include <limits>
#include <vector>

namespace {

/* Preserve the original six-component order: XX, YY, ZZ, XY, XZ, YZ.
 * In particular, use pow(cc,1/3), not a different cubic-root algorithm.
 * Nonfinite results decline this backend before any host output is changed.
 */
__device__ __forceinline__ bool ccx_error_eigenvalues(
    const double *s,double *al) {
    for(int j=0;j<6;++j)if(!isfinite(s[j]))return false;
    const double c11=s[0],c22=s[1],c33=s[2];
    const double c12=s[3],c13=s[4],c23=s[5];
    const double pi=4.0*atan(1.0);
    const double v1=c11+c22+c33;
    const double v2=c22*c33+c11*c33+c11*c22-
        (c23*c23+c13*c13+c12*c12);
    const double v3=c11*(c22*c33-c23*c23)
        -c12*(c12*c33-c13*c23)+c13*(c12*c23-c13*c22);
    const double bb=v2-v1*v1/3.0;
    const double cc=-2.0*((v1*v1)*v1)/27.0+v1*v2/3.0-v3;
    if(!isfinite(v1)||!isfinite(v2)||!isfinite(v3)||
       !isfinite(bb)||!isfinite(cc))return false;
    if(fabs(bb)<=1.0e-10) {
        al[0]=(fabs(cc)>1.0e-10)?-pow(cc,1.0/3.0):0.0;
        al[1]=al[0];al[2]=al[0];
    }else {
        const double cm=2.0*sqrt(-bb/3.0);
        double cn=3.0*cc/(cm*bb);
        if(fabs(cn)>1.0)cn=cn>1.0?1.0:-1.0;
        const double tt=atan2(sqrt(1.0-cn*cn),cn)/3.0;
        al[0]=cm*cos(tt);
        al[1]=cm*cos(tt+2.0*pi/3.0);
        al[2]=cm*cos(tt+4.0*pi/3.0);
    }
    for(int j=0;j<3;++j) {
        al[j]=al[j]+v1/3.0;
        if(!isfinite(al[j]))return false;
    }
    /* insertsortd(al,3), in ascending order, as in the original routine. */
    for(int j=1;j<3;++j) {
        const double value=al[j];int k=j-1;
        while(k>=0&&al[k]>value){al[k+1]=al[k];--k;}
        al[k+1]=value;
    }
    return true;
}

static __global__ void ccx_error_element_kernel(
    int nk,int ne,const int *ipkon,const int *kon,const double *yi,
    double *yn,unsigned int *roles,int *owner,int *bad) {
    const int e=static_cast<int>(blockIdx.x*blockDim.x+threadIdx.x);
    if(e>=ne||ipkon[e]<0)return;
    const size_t first=static_cast<size_t>(ipkon[e]);
    for(int j=0;j<10;++j) {
        const int node=kon[first+j]-1;
        if(node<0||node>=nk){atomicExch(bad,1);return;}
        atomicOr(roles+node,j<4?1U:2U);
        /* The original midside loop overwrites in element/local-edge order.
         * Exactly one winning writer will reproduce its final assignment.
         */
        if(j>=4)atomicMax(owner+node,e*6+j-4);
    }
    double wpsmin1=1.0e30,wpsmax1=-static_cast<double>(1.0e30f);
    double wpsmin3=1.0e30,wpsmax3=-static_cast<double>(1.0e30f);
    for(int gp=0;gp<4;++gp) {
        double al[3];
        if(!ccx_error_eigenvalues(yi+static_cast<size_t>(e)*24+gp*6,al)) {
            atomicExch(bad,2);return;
        }
        wpsmin1=fmin(wpsmin1,al[0]);wpsmax1=fmax(wpsmax1,al[0]);
        wpsmin3=fmin(wpsmin3,al[2]);wpsmax3=fmax(wpsmax3,al[2]);
    }
    double wpsmin,wpsmax;
    if(wpsmax3>=-wpsmin1){wpsmin=wpsmin3;wpsmax=wpsmax3;}
    else {wpsmin=wpsmin1;wpsmax=wpsmax1;}
    const double absdiff=wpsmax-wpsmin;
    const double denominator=fmax(fabs(wpsmax),fabs(wpsmin));
    const double reldiff=denominator<1.0e-30?0.0:absdiff/denominator;
    if(!isfinite(reldiff)||reldiff<0.0){atomicExch(bad,3);return;}
    /* yn[1] starts at +0 and relative errors are nonnegative. Unsigned
     * IEEE-754 bit order is then the same as numerical order; no summation
     * or scheduling-dependent reduction is introduced.
     */
    for(int j=0;j<4;++j) {
        const size_t node=static_cast<size_t>(kon[first+j]-1);
        atomicMax(reinterpret_cast<unsigned long long *>(yn+node*6+1),
            static_cast<unsigned long long>(__double_as_longlong(reldiff)));
    }
}

static __global__ void ccx_error_corner_kernel(
    int nk,double *yn,const unsigned int *roles,int *bad) {
    const int node=static_cast<int>(blockIdx.x*blockDim.x+threadIdx.x);
    if(node>=nk)return;
    /* A node used as both corner and midside introduces a serial dependency
     * in the original final loop. Decline instead of changing that meaning.
     */
    if(roles[node]==3U){atomicExch(bad,4);return;}
    if(roles[node]&1U) {
        const double stress_error=30.000*yn[static_cast<size_t>(node)*6+1];
        if(!isfinite(stress_error)){atomicExch(bad,5);return;}
        yn[static_cast<size_t>(node)*6]=stress_error;
    }
}

static __global__ void ccx_error_midside_kernel(
    int nk,const int *ipkon,const int *kon,const int *owner,
    const unsigned int *roles,double *yn,int *bad) {
    const int node=static_cast<int>(blockIdx.x*blockDim.x+threadIdx.x);
    if(node>=nk||owner[node]<0)return;
    if(roles[node]==3U)return;
    const int e=owner[node]/6,edge=owner[node]%6;
    /* nonei10, converted from Fortran's 1-based endpoint indices. */
    const int edge_a[6]={0,1,2,0,1,2};
    const int edge_b[6]={1,2,0,3,3,3};
    const size_t first=static_cast<size_t>(ipkon[e]);
    const size_t a=static_cast<size_t>(kon[first+edge_a[edge]]-1);
    const size_t b=static_cast<size_t>(kon[first+edge_b[edge]]-1);
    for(int k=0;k<2;++k) {
        const double value=(yn[a*6+k]+yn[b*6+k])/2.0;
        if(!isfinite(value)){atomicExch(bad,6);return;}
        yn[static_cast<size_t>(node)*6+k]=value;
    }
}

struct CcxErrorDeviceStorage {
    int *ipkon=nullptr,*kon=nullptr,*owner=nullptr,*bad=nullptr;
    unsigned int *roles=nullptr;
    double *yi=nullptr,*yn=nullptr;
    cudaError_t close() noexcept {
        cudaError_t first_error=cudaSuccess;
        /* Clear each owner before freeing, so an error cannot cause an
         * implicit destructor retry or a second release of that pointer.
         */
#define CCX_ERROR_FREE(member) do { \
        if(member) { \
            void *allocation=member;member=nullptr; \
            const cudaError_t error=cudaFree(allocation); \
            if(first_error==cudaSuccess&&error!=cudaSuccess)first_error=error; \
        } \
    } while(0)
        CCX_ERROR_FREE(ipkon);CCX_ERROR_FREE(kon);
        CCX_ERROR_FREE(owner);CCX_ERROR_FREE(bad);
        CCX_ERROR_FREE(roles);CCX_ERROR_FREE(yi);CCX_ERROR_FREE(yn);
#undef CCX_ERROR_FREE
        return first_error;
    }
    ~CcxErrorDeviceStorage() {
        const cudaError_t error=close();
        if(error!=cudaSuccess) {
            fprintf(stderr,"[CCX-elements] operation=error_estimator FATAL destructor_release=%s\n",cudaGetErrorString(error));
            fflush(stderr);
        }
    }
};

} /* anonymous namespace */

/* Return 0 only after all kernels, diagnostics and output transfer succeed.
 * Positive returns leave yn byte-for-byte untouched, allowing CPU fallback.
 * A negative return also leaves yn untouched but requires a fatal stop.
 * The caller must supply allocated yi(6,mi0,ne), kon and ipkon arrays and
 * validate that all active elements are ordinary C3D10 with no 1D/2D map.
 */
extern "C" __declspec(dllexport) int __cdecl ccx_error_estimator_c3d10_v1(
    int nk,int ne,int mi0,const int *ipkon,const int *kon,
    const double *yi,double *yn) {
    if(nk<=0||ne<=0||ne>INT_MAX/6||mi0<4||!ipkon||!kon||!yi||!yn)return 1;
    size_t kon_count=0;
    for(int e=0;e<ne;++e)if(ipkon[e]>=0) {
        const size_t end=static_cast<size_t>(ipkon[e])+10;
        if(end>kon_count)kon_count=end;
    }
    if(!kon_count)return 1;
    const size_t nk_size=static_cast<size_t>(nk),ne_size=static_cast<size_t>(ne);
    if(nk_size>std::numeric_limits<size_t>::max()/(6*sizeof(double))||
       ne_size>std::numeric_limits<size_t>::max()/(24*sizeof(double))||
       static_cast<size_t>(mi0)>std::numeric_limits<size_t>::max()/(6*sizeof(double)))return 1;
    const size_t output_bytes=nk_size*6*sizeof(double);
    const size_t stress_bytes=ne_size*24*sizeof(double);
    const size_t kon_bytes=kon_count*sizeof(int),element_bytes=ne_size*sizeof(int);
    const size_t node_bytes=nk_size*sizeof(int);
    const size_t device_bytes=output_bytes+stress_bytes+kon_bytes+element_bytes+node_bytes*2+sizeof(int);
    /* Keep this independent output phase bounded. No arena survives the call
     * to compete with the next cuDSS factorization's memory requirements.
     */
    if(device_bytes>static_cast<size_t>(1024)*1024*1024)return 1;
    std::lock_guard<std::mutex> guard(element_mutex);
    const auto begin=std::chrono::steady_clock::now();
    CcxErrorDeviceStorage d;
    std::vector<double> host_output;
    float kernel_ms=0.0f;
    int status=1,bad=0;
    try {
        auto execute=[&]()->int {
        buffers.init();
        size_t free_bytes=0,total_bytes=0;
        checked(cudaMemGetInfo(&free_bytes,&total_bytes),"error estimator free memory");
        const size_t reserve=static_cast<size_t>(512)*1024*1024;
        if(device_bytes>free_bytes||free_bytes-device_bytes<reserve)return 1;
        checked(cudaMalloc(&d.ipkon,element_bytes),"error estimator allocate ipkon");
        checked(cudaMalloc(&d.kon,kon_bytes),"error estimator allocate connectivity");
        checked(cudaMalloc(&d.owner,node_bytes),"error estimator allocate owner");
        checked(cudaMalloc(&d.roles,node_bytes),"error estimator allocate roles");
        checked(cudaMalloc(&d.bad,sizeof(int)),"error estimator allocate status");
        checked(cudaMalloc(&d.yi,stress_bytes),"error estimator allocate stress");
        checked(cudaMalloc(&d.yn,output_bytes),"error estimator allocate output");
        checked(cudaMemcpy(d.ipkon,ipkon,element_bytes,cudaMemcpyHostToDevice),"error estimator upload ipkon");
        checked(cudaMemcpy(d.kon,kon,kon_bytes,cudaMemcpyHostToDevice),"error estimator upload connectivity");
        /* Read only the four C3D10 Gauss points even if global mi0 is larger. */
        checked(cudaMemcpy2D(d.yi,24*sizeof(double),yi,static_cast<size_t>(mi0)*6*sizeof(double),
            24*sizeof(double),ne_size,cudaMemcpyHostToDevice),"error estimator upload stress");
        checked(cudaMemset(d.yn,0,output_bytes),"error estimator clear output");
        checked(cudaMemset(d.roles,0,node_bytes),"error estimator clear roles");
        checked(cudaMemset(d.owner,0xff,node_bytes),"error estimator clear owner");
        checked(cudaMemset(d.bad,0,sizeof(int)),"error estimator clear status");
        checked(cudaEventRecord(buffers.start),"error estimator start timer");
        const unsigned int threads=128;
        ccx_error_element_kernel<<<(ne_size+threads-1)/threads,threads>>>(
            nk,ne,d.ipkon,d.kon,d.yi,d.yn,d.roles,d.owner,d.bad);
        checked(cudaGetLastError(),"launch error estimator elements");
        ccx_error_corner_kernel<<<(nk_size+threads-1)/threads,threads>>>(nk,d.yn,d.roles,d.bad);
        checked(cudaGetLastError(),"launch error estimator corners");
        /* Validate before the final kernel dereferences owner endpoints;
         * malformed connectivity must not turn a declined input into an
         * asynchronous illegal-address error in the CUDA primary context.
         */
        checked(cudaMemcpy(&bad,d.bad,sizeof(int),cudaMemcpyDeviceToHost),"error estimator validate element status");
        if(bad) {
            return 1;
        }
        ccx_error_midside_kernel<<<(nk_size+threads-1)/threads,threads>>>(
            nk,d.ipkon,d.kon,d.owner,d.roles,d.yn,d.bad);
        checked(cudaGetLastError(),"launch error estimator midsides");
        checked(cudaEventRecord(buffers.stop),"error estimator stop timer");
        checked(cudaMemcpy(&bad,d.bad,sizeof(int),cudaMemcpyDeviceToHost),"error estimator download status");
        if(bad) {
            return 1;
        }
        host_output.resize(nk_size*6);
        checked(cudaMemcpy(host_output.data(),d.yn,output_bytes,cudaMemcpyDeviceToHost),"error estimator download output");
        checked(cudaEventElapsedTime(&kernel_ms,buffers.start,buffers.stop),"error estimator elapsed timer");
        return 0;
        };
        status=execute();
    }catch(const CcxCudaError &e) {
        if(e.code==cudaErrorMemoryAllocation) {
            (void)cudaGetLastError();status=1;
        }else {
            status=-2;
            fprintf(stderr,"[CCX-elements] operation=error_estimator FATAL cuda=%s\n",e.what());
        }
    }catch(const std::bad_alloc &) {
        status=1;
    }catch(const std::exception &e) {
        status=-2;
        fprintf(stderr,"[CCX-elements] operation=error_estimator FATAL backend=%s\n",e.what());
    }
    const cudaError_t release_error=d.close();
    if(release_error!=cudaSuccess) {
        status=-2;
        fprintf(stderr,"[CCX-elements] operation=error_estimator FATAL release=%s\n",cudaGetErrorString(release_error));
    }
    if(status==0)memcpy(yn,host_output.data(),output_bytes);
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
    fprintf(stderr,"[CCX-elements] operation=error_estimator result=%d declined_status=%d elements=%d nodes=%d device_bytes=%llu upload_bytes=%llu download_bytes=%llu kernel_seconds=%.9f backend_total_seconds=%.9f\n",
        status,bad,ne,nk,static_cast<unsigned long long>(device_bytes),
        static_cast<unsigned long long>(element_bytes+kon_bytes+stress_bytes),
        static_cast<unsigned long long>(output_bytes+2*sizeof(int)),kernel_ms*0.001,seconds);
    fflush(stderr);return status;
}
#endif
