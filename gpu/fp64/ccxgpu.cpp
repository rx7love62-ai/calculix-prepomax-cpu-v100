// Experimental FP64 cuDSS bridge for the LP64 PARDISO ABI used by CalculiX 2.24.
// Original implementation; no changes to finite-element assembly or contact laws.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cuda_runtime_api.h>
#include <cudss.h>
#include "../cuda_targets.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <climits>
#include <cstdio>
#include <share.h>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using Clock=std::chrono::steady_clock;
static double elapsed(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
static bool flag(const char* name){const char* s=std::getenv(name);return s&&std::strcmp(s,"1")==0;}
static void log_event(const char* event, int n, long long nnz, double seconds, double residual=-1){
    const char* path=std::getenv("CCX_GPU_LOG");
    static FILE* f=path?_fsopen(path,"a",_SH_DENYNO):nullptr;
    if(f){std::fprintf(f,"{\"event\":\"%s\",\"n\":%d,\"nnz\":%lld,\"seconds\":%.9g,\"backward_error\":%.17g}\n",event,n,nnz,seconds,residual);if(!std::strcmp(event,"componentwise_verified")||!std::strcmp(event,"fatal")||!std::strcmp(event,"cache_retained_until_next_matrix_or_process_exit"))std::fflush(f);}
    std::printf("[CCX-cuDSS] %s n=%d nnz=%lld time=%.6f backward_error=%.3e\n",event,n,nnz,seconds,residual);std::fflush(stdout);
}
static void cuda_check(cudaError_t s,const char* name){if(s!=cudaSuccess)throw std::runtime_error(std::string(name)+": "+cudaGetErrorString(s));}
static void dss_check(cudssStatus_t s,const char* name){if(s!=CUDSS_STATUS_SUCCESS)throw std::runtime_error(std::string(name)+" status="+std::to_string(int(s)));}
#define CU(x) cuda_check((x),#x)
#define DSS(x) dss_check((x),#x)
#include "capacity_policy.h"

struct DeviceBuffer {
    void* p=nullptr;size_t bytes=0;
    ~DeviceBuffer(){release();}
    void release(){if(p)cudaFree(p);p=nullptr;bytes=0;}
    void allocate(size_t size){if(p){CU(cudaFree(p));p=nullptr;}bytes=size;CU(cudaMalloc(&p,size));}
    void upload(const void* src,size_t size){if(size>bytes)throw std::runtime_error("Buffer overflow rejected");CU(cudaMemcpy(p,src,size,cudaMemcpyHostToDevice));}
};
#include "solver_tuning.h"
#include "solver_options.h"
struct Session {
    int n=0,nrhs=0;bool factored=false;
    cudssHandle_t handle=nullptr;cudssConfig_t config=nullptr;cudssData_t data=nullptr;
    cudssMatrix_t A=nullptr,B=nullptr,X=nullptr;
    DeviceBuffer rows_d,cols_d,values_d,b_d,x_d;
    std::vector<int> rows,cols;std::vector<double> values;
    double norm_a=0;
    void clear_gpu(){
        if(A)cudssMatrixDestroy(A);if(B)cudssMatrixDestroy(B);if(X)cudssMatrixDestroy(X);
        if(data)cudssDataDestroy(handle,data);if(config)cudssConfigDestroy(config);if(handle)cudssDestroy(handle);
        A=nullptr;B=nullptr;X=nullptr;data=nullptr;config=nullptr;handle=nullptr;nrhs=0;factored=false;
        rows_d.release();cols_d.release();values_d.release();b_d.release();x_d.release();
    }
    ~Session(){clear_gpu();}
    void dense(int rhs){
        if(rhs<1||rhs>4096)throw std::runtime_error("Invalid right-hand side count");
        if(nrhs==rhs)return;
        if(B){DSS(cudssMatrixDestroy(B));B=nullptr;}if(X){DSS(cudssMatrixDestroy(X));X=nullptr;}
        b_d.allocate(size_t(n)*rhs*sizeof(double));x_d.allocate(size_t(n)*rhs*sizeof(double));
        DSS(cudssMatrixCreateDn(&B,n,rhs,n,b_d.p,CUDSS_R_64F,CUDSS_LAYOUT_COL_MAJOR));
        DSS(cudssMatrixCreateDn(&X,n,rhs,n,x_d.p,CUDSS_R_64F,CUDSS_LAYOUT_COL_MAJOR));nrhs=rhs;
    }
    void check_info(){
        int info=0;size_t written=0;
        DSS(cudssDataGet(handle,data,CUDSS_DATA_INFO,&info,sizeof(info),&written));
        if(info!=0)throw std::runtime_error("cuDSS numerical info="+std::to_string(info));
    }
    void factor(int dim,int mtype,const double* a,const int* ia,const int* ja){
        auto total=Clock::now();int previous_n=n;auto previous_rows=std::move(rows);auto previous_cols=std::move(cols);n=dim;factored=false;
        if(n<1||!a||!ia||!ja)throw std::runtime_error("Invalid sparse matrix pointers/size");
        int base=ia[0];if(base!=0&&base!=1)throw std::runtime_error("Only CSR base zero/one is supported");
        long long input_nnz=static_cast<long long>(ia[n])-base;
        if(input_nnz<1||input_nnz>std::numeric_limits<int>::max())throw std::runtime_error("LP64 nonzero limit");
        bool sym=(mtype==2||mtype==-2);
        if(!sym&&mtype!=1&&mtype!=11)throw std::runtime_error("Unsupported PARDISO matrix type "+std::to_string(mtype));
        // Convert symmetric upper storage to a full general matrix. Never assume SPD.
        std::vector<int> counts(n,0);
        for(int r=0;r<n;++r){
            if(ia[r+1]<ia[r])throw std::runtime_error("Nonmonotone CSR row offsets");
            for(int k=ia[r]-base;k<ia[r+1]-base;++k){int col=ja[k]-base;
                if(col<0||col>=n||!std::isfinite(a[k]))throw std::runtime_error("Invalid CSR column/value");
                if(sym&&col<r)throw std::runtime_error("Expected upper triangular symmetric PARDISO storage");
                ++counts[r];if(sym&&col!=r)++counts[col];
            }
        }
        rows.resize(size_t(n)+1);rows[0]=0;
        for(int r=0;r<n;++r){long long next=static_cast<long long>(rows[r])+counts[r];if(next>INT_MAX)throw std::runtime_error("Expanded CSR exceeds LP64");rows[r+1]=int(next);}
        cols.resize(rows[n]);values.resize(rows[n]);auto cursor=rows;
        for(int r=0;r<n;++r)for(int k=ia[r]-base;k<ia[r+1]-base;++k){int col=ja[k]-base;int pos=cursor[r]++;cols[pos]=col;values[pos]=a[k];
            if(sym&&col!=r){pos=cursor[col]++;cols[pos]=r;values[pos]=a[k];}
        }
        norm_a=0;std::vector<std::pair<int,double>> temp;
        for(int r=0;r<n;++r){temp.clear();for(int k=rows[r];k<rows[r+1];++k)temp.emplace_back(cols[k],values[k]);
            std::sort(temp.begin(),temp.end());double row_norm=0;int k=rows[r];int prev=-1;
            for(auto e:temp){if(e.first==prev)throw std::runtime_error("Duplicate CSR entry rejected");prev=e.first;cols[k]=e.first;values[k++]=e.second;row_norm+=std::fabs(e.second);}
            if(row_norm==0)throw std::runtime_error("Zero matrix row (singular system) rejected");norm_a=std::max(norm_a,row_norm);
        }
        int dev=0;CU(cudaGetDevice(&dev));cudaDeviceProp prop{};CU(cudaGetDeviceProperties(&prop,dev));
        if(!ppm_v100::supported(prop.name,prop.major,prop.minor))throw std::runtime_error("Unsupported CUDA device "+std::string(prop.name));
        std::printf("[CCX-cuDSS] device=%s compute=%d.%d FP64 GENERAL input_mtype=%d\n",prop.name,prop.major,prop.minor,mtype);std::fflush(stdout);
        bool reuse=handle&&A&&previous_n==n&&previous_rows==rows&&previous_cols==cols&&!flag("CCX_GPU_DISABLE_REUSE");
        if(!reuse){
            clear_gpu();
            DSS(cudssCreate(&handle));DSS(cudssConfigCreate(&config));DSS(cudssDataCreate(handle,&data));
            if(flag("CCX_GPU_HYBRID")){
                int enabled=1;DSS(cudssConfigSet(config,CUDSS_CONFIG_HYBRID_MEMORY_MODE,&enabled,sizeof(enabled)));
                size_t available=0,total_mem=0;CU(cudaMemGetInfo(&available,&total_mem));int64_t limit=static_cast<int64_t>(available*.75);
                DSS(cudssConfigSet(config,CUDSS_CONFIG_HYBRID_DEVICE_MEMORY_LIMIT,&limit,sizeof(limit)));
            }
            rows_d.allocate(rows.size()*sizeof(int));cols_d.allocate(cols.size()*sizeof(int));values_d.allocate(values.size()*sizeof(double));
            rows_d.upload(rows.data(),rows_d.bytes);cols_d.upload(cols.data(),cols_d.bytes);
            DSS(cudssMatrixCreateCsr(&A,n,n,values.size(),rows_d.p,nullptr,cols_d.p,values_d.p,CUDSS_R_32I,CUDSS_R_32I,CUDSS_R_64F,CUDSS_MTYPE_GENERAL,CUDSS_MVIEW_FULL,CUDSS_BASE_ZERO));
        }
        values_d.upload(values.data(),values_d.bytes);dense(1);
        auto t=Clock::now();
        if(!reuse){DSS(cudssExecute(handle,CUDSS_PHASE_ANALYSIS,config,data,A,X,B));CU(cudaDeviceSynchronize());check_info();log_event("analysis",n,values.size(),elapsed(t));}
        else log_event("analysis_reused_exact_pattern",n,values.size(),0);
        t=Clock::now();DSS(cudssExecute(handle,CUDSS_PHASE_FACTORIZATION,config,data,A,X,B));CU(cudaDeviceSynchronize());check_info();log_event("factor",n,values.size(),elapsed(t));
        factored=true;log_event("factor_total",n,values.size(),elapsed(total));
    }
    void solve(int rhs,const double* b,double* x){
        if(!factored||!b||!x)throw std::runtime_error("Solve before factor or null vectors");
        auto t=Clock::now();dense(rhs);b_d.upload(b,size_t(n)*rhs*sizeof(double));
        DSS(cudssExecute(handle,CUDSS_PHASE_SOLVE,config,data,A,X,B));CU(cudaDeviceSynchronize());check_info();
        CU(cudaMemcpy(x,x_d.p,size_t(n)*rhs*sizeof(double),cudaMemcpyDeviceToHost));
        double worst=0,componentwise=0;
        for(int j=0;j<rhs;++j){const double* bj=b+size_t(j)*n;const double* xj=x+size_t(j)*n;double norm_x=0,norm_b=0,norm_r=0;
            for(int r=0;r<n;++r){if(!std::isfinite(xj[r])||!std::isfinite(bj[r]))throw std::runtime_error("Nonfinite solution/RHS");norm_x=std::max(norm_x,std::fabs(xj[r]));norm_b=std::max(norm_b,std::fabs(bj[r]));}
            for(int r=0;r<n;++r){long double sum=0;double denominator=std::fabs(bj[r]);for(int k=rows[r];k<rows[r+1];++k){sum+=static_cast<long double>(values[k])*xj[cols[k]];denominator+=std::fabs(values[k]*xj[cols[k]]);}double residual=std::fabs(double(sum-bj[r]));norm_r=std::max(norm_r,residual);componentwise=std::max(componentwise,denominator?residual/denominator:residual);}
            double denominator=norm_a*norm_x+norm_b;double error=denominator?norm_r/denominator:norm_r;worst=std::max(worst,error);
        }
        if(!std::isfinite(worst)||worst>1e-9||!std::isfinite(componentwise)||componentwise>1e-9)throw std::runtime_error("Backward residual exceeds 1e-9");
        log_event("solve_verified",n,values.size(),elapsed(t),worst);
        log_event("componentwise_verified",n,values.size(),0,componentwise);
    }
};

#include "fast_session.h"
using PardisoFn=void(__cdecl*)(void*,const int*,const int*,const int*,const int*,const int*,const double*,const int*,const int*,int*,const int*,int*,const int*,double*,double*,int*);
using ThreadFn=int(__cdecl*)(int,int);
static HMODULE mkl_module(){
    static HMODULE module=[](){const char* path=std::getenv("CCX_CPU_MKL");HMODULE m=path?LoadLibraryA(path):LoadLibraryW(L"mkl_rt.2.dll");if(!m)throw std::runtime_error("Cannot load CPU MKL");return m;}();return module;
}
// At most one process-lifetime cache. The CUDA driver releases it at process exit.
// Avoid CUDA calls during DLL_PROCESS_DETACH under the Windows loader lock.
static FastV100Session* session=nullptr;
extern "C" __declspec(dllexport) int __cdecl MKL_Domain_Set_Num_Threads(int threads,int domain){
    try{auto fn=reinterpret_cast<ThreadFn>(GetProcAddress(mkl_module(),"MKL_Domain_Set_Num_Threads"));if(!fn)throw std::runtime_error("MKL threading export missing");return fn(threads,domain);}
    catch(const std::exception& e){std::fprintf(stderr,"[CCX-cuDSS] FATAL: %s\n",e.what());ExitProcess(222);}
}
extern "C" __declspec(dllexport) void __cdecl pardiso_(void* pt,const int* maxfct,const int* mnum,const int* mtype,const int* phase,const int* n,const double* a,const int* ia,const int* ja,int* perm,const int* nrhs,int* iparm,const int* msglvl,double* b,double* x,int* error){
    try{
        if(!flag("CCX_USE_CUDSS")){
            auto fn=reinterpret_cast<PardisoFn>(GetProcAddress(mkl_module(),"pardiso_"));if(!fn)throw std::runtime_error("MKL pardiso_ export missing");
            fn(pt,maxfct,mnum,mtype,phase,n,a,ia,ja,perm,nrhs,iparm,msglvl,b,x,error);return;
        }
        *error=0;
        if(*maxfct!=1||*mnum!=1)throw std::runtime_error("Only one factorization is supported");
        if(*phase==12){if(!session)session=new FastV100Session();try{session->factor(*n,*mtype,a,ia,ja);}
            catch(...){if(!session->recoverable)throw;session->retry_general();}}
        else if(*phase==33){if(!session||session->n!=*n)throw std::runtime_error("Missing or mismatched factorization");try{session->solve(*nrhs,b,x);}
            catch(...){if(!session->recoverable)throw;session->retry_general();session->solve(*nrhs,b,x);}}
        else if(*phase==-1){if(session)session->factored=false;log_event("cache_retained_until_next_matrix_or_process_exit",*n,0,0);}
        else throw std::runtime_error("Unsupported PARDISO phase "+std::to_string(*phase));
    }catch(const std::exception& e){
        if(error)*error=-999;std::fprintf(stderr,"[CCX-cuDSS] FATAL phase=%d: %s\n",phase?*phase:0,e.what());std::fflush(stderr);
        // Do not assume that every caller checks the PARDISO status. Stop instead of returning corrupt results.
        log_event("fatal",n?*n:0,0,0);ExitProcess(222);
    }
}
