#include "fgmres.h"
#include <cuda_runtime.h>
#include <cublas_v2.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <new>
#include <vector>
namespace {
using Clock=std::chrono::steady_clock;
struct Error {int status;};
void cu(cudaError_t e){if(e==cudaSuccess)return;if(e==cudaErrorMemoryAllocation){cudaGetLastError();throw Error{CCX_FGMRES_RESOURCE_LIMIT};}throw Error{CCX_FGMRES_FATAL};}
void cb(cublasStatus_t e){if(e!=CUBLAS_STATUS_SUCCESS)throw Error{e==CUBLAS_STATUS_ALLOC_FAILED?CCX_FGMRES_RESOURCE_LIMIT:CCX_FGMRES_FATAL};}
struct State{int n=0,nnz=0,capacity=0;const int* row=nullptr;const int*col=nullptr;double *a=nullptr,*b=nullptr,*v=nullptr,*z=nullptr,*w=nullptr,*x=nullptr,*coeff=nullptr;cublasHandle_t blas=nullptr;bool current=false;
 ~State(){if(blas)cublasDestroy(blas);for(void*p:{(void*)a,(void*)b,(void*)v,(void*)z,(void*)w,(void*)x,(void*)coeff})if(p)cudaFree(p);}
};
__global__ void product(int n,const int*row,const int*col,const double*a,const double*x,double*y){int r=blockIdx.x*blockDim.x+threadIdx.x;if(r<n){double s=0;for(int k=row[r];k<row[r+1];++k)s=fma(a[k],x[col[k]],s);y[r]=s;}}
__global__ void residual(int n,const int*row,const int*col,const double*a,const double*x,const double*b,double*r){int i=blockIdx.x*blockDim.x+threadIdx.x;if(i<n){double s=0;for(int k=row[i];k<row[i+1];++k)s=fma(a[k],x[col[k]],s);r[i]=b[i]-s;}}
double norm(State&s,const double*v){double value=0;cb(cublasDnrm2(s.blas,s.n,v,1,&value));if(!std::isfinite(value))throw Error{CCX_FGMRES_STAGNATION};return value;}
double seconds(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
}
extern "C" int ccx_fgmres_create(void**out,int n,int nnz,const int*row,const int*col,int cap){
 if(!out||n<1||nnz<1||!row||!col||cap<1||cap>24)return CCX_FGMRES_INVALID;*out=nullptr;State*s=nullptr;
 try{s=new State;s->n=n;s->nnz=nnz;s->row=row;s->col=col;s->capacity=cap;
  const size_t required=(size_t(nnz)+size_t(n)*(2*size_t(cap)+4)+cap)*sizeof(double);size_t free=0,total=0;cu(cudaMemGetInfo(&free,&total));if(required>free||free-required<(size_t(256)<<20))throw Error{CCX_FGMRES_RESOURCE_LIMIT};
  cu(cudaMalloc(&s->a,size_t(nnz)*8));cu(cudaMalloc(&s->b,size_t(n)*8));cu(cudaMalloc(&s->v,size_t(n)*(cap+1)*8));cu(cudaMalloc(&s->z,size_t(n)*cap*8));cu(cudaMalloc(&s->w,size_t(n)*8));cu(cudaMalloc(&s->x,size_t(n)*8));cu(cudaMalloc(&s->coeff,size_t(cap)*8));cb(cublasCreate(&s->blas));cb(cublasSetPointerMode(s->blas,CUBLAS_POINTER_MODE_HOST));*out=s;return CCX_FGMRES_OK;
 }catch(const Error&e){delete s;return e.status;}catch(...){delete s;return CCX_FGMRES_RESOURCE_LIMIT;}}
extern "C" int ccx_fgmres_update(void*p,const double*a){auto*s=static_cast<State*>(p);if(!s||!a)return CCX_FGMRES_INVALID;s->current=false;try{cu(cudaMemcpy(s->a,a,size_t(s->nnz)*8,cudaMemcpyHostToDevice));s->current=true;return CCX_FGMRES_OK;}catch(const Error&e){return e.status;}catch(...){return CCX_FGMRES_FATAL;}}
extern "C" double* ccx_fgmres_begin_values_update(void*p){auto*s=static_cast<State*>(p);if(!s)return nullptr;s->current=false;return s->a;}
extern "C" int ccx_fgmres_commit_values_update(void*p){auto*s=static_cast<State*>(p);if(!s||!s->a)return CCX_FGMRES_INVALID;s->current=true;return CCX_FGMRES_OK;}
extern "C" const double* ccx_fgmres_current_values_device(void*p){auto*s=static_cast<State*>(p);return s&&s->current?s->a:nullptr;}
extern "C" void ccx_fgmres_destroy(void*p){delete static_cast<State*>(p);}
extern "C" int ccx_fgmres_solve(void*p,const double*rhs,double*out,ccx_fgmres_preconditioner apply,void*user,int limit,double rtol,double budget,ccx_fgmres_result*info){
 if(!info)return CCX_FGMRES_INVALID;*info={0,0,CCX_FGMRES_INVALID,0,std::numeric_limits<double>::infinity()};auto*s=static_cast<State*>(p);
 if(!s||!s->current||!rhs||!out||!apply||limit<1||limit>s->capacity||!std::isfinite(rtol)||rtol<=0||rtol>1e-9||!std::isfinite(budget)||budget<=0)return info->status;
 const auto started=Clock::now();auto finish=[&](int status){info->status=status;info->seconds=seconds(started);return status;};
 try{
  const int n=s->n;const double one=1,zero=0;cu(cudaMemcpy(s->b,rhs,size_t(n)*8,cudaMemcpyHostToDevice));double beta=norm(*s,s->b);cu(cudaMemset(s->x,0,size_t(n)*8));
  if(beta==0){cu(cudaMemcpy(out,s->x,size_t(n)*8,cudaMemcpyDeviceToDevice));info->relative_residual=0;return finish(CCX_FGMRES_OK);}
  cb(cublasDcopy(s->blas,n,s->b,1,s->v,1));double inverse=1/beta;if(!std::isfinite(inverse))return finish(CCX_FGMRES_STAGNATION);cb(cublasDscal(s->blas,n,&inverse,s->v,1));
  std::vector<double> h(size_t(limit)*(limit+1),0),cs(limit),sn(limit),g(limit+1,0),y(limit);g[0]=beta;double previous=beta;int stalls=0;
  for(int j=0;j<limit;++j){
   if(seconds(started)>budget)return finish(CCX_FGMRES_TIME_LIMIT);
   double*vj=s->v+size_t(j)*n,*zj=s->z+size_t(j)*n;int status=apply(user,vj,zj);++info->applications;if(status!=0)return finish(status==CCX_FGMRES_STAGNATION?CCX_FGMRES_STAGNATION:CCX_FGMRES_FATAL);
   product<<<(n+255)/256,256>>>(n,s->row,s->col,s->a,zj,s->w);cu(cudaGetLastError());double*column=h.data()+size_t(j)*(limit+1);
   // Two-pass modified Gram-Schmidt avoids treating an increasingly inaccurate
   // one-pass Arnoldi estimate as convergence. Current-A residual is checked too.
   for(int pass=0;pass<2;++pass)for(int i=0;i<=j;++i){double dot=0;cb(cublasDdot(s->blas,n,s->v+size_t(i)*n,1,s->w,1,&dot));if(!std::isfinite(dot))return finish(CCX_FGMRES_STAGNATION);column[i]+=dot;double minus=-dot;cb(cublasDaxpy(s->blas,n,&minus,s->v+size_t(i)*n,1,s->w,1));}
   column[j+1]=norm(*s,s->w);bool breakdown=column[j+1]==0;
   if(!breakdown){cb(cublasDcopy(s->blas,n,s->w,1,s->v+size_t(j+1)*n,1));double scale=1/column[j+1];if(!std::isfinite(scale))return finish(CCX_FGMRES_STAGNATION);cb(cublasDscal(s->blas,n,&scale,s->v+size_t(j+1)*n,1));}
   for(int i=0;i<j;++i){double a=column[i],b=column[i+1];column[i]=cs[i]*a+sn[i]*b;column[i+1]=-sn[i]*a+cs[i]*b;}
   double rho=std::hypot(column[j],column[j+1]);if(rho==0||!std::isfinite(rho))return finish(CCX_FGMRES_STAGNATION);cs[j]=column[j]/rho;sn[j]=column[j+1]/rho;column[j]=rho;column[j+1]=0;g[j+1]=-sn[j]*g[j];g[j]=cs[j]*g[j];info->iterations=j+1;
   double predicted=std::fabs(g[j+1]);if(!std::isfinite(predicted))return finish(CCX_FGMRES_STAGNATION);
   if(predicted<=rtol*beta||breakdown||j+1==limit){
    for(int i=j;i>=0;--i){double sum=g[i];for(int k=i+1;k<=j;++k)sum-=h[size_t(k)*(limit+1)+i]*y[k];double pivot=h[size_t(i)*(limit+1)+i];if(!std::isfinite(sum)||!std::isfinite(pivot)||pivot==0)return finish(CCX_FGMRES_STAGNATION);y[i]=sum/pivot;if(!std::isfinite(y[i]))return finish(CCX_FGMRES_STAGNATION);}
    cu(cudaMemcpy(s->coeff,y.data(),size_t(j+1)*8,cudaMemcpyHostToDevice));cb(cublasDgemv(s->blas,CUBLAS_OP_N,n,j+1,&one,s->z,n,s->coeff,1,&zero,s->x,1));
    residual<<<(n+255)/256,256>>>(n,s->row,s->col,s->a,s->x,s->b,s->w);cu(cudaGetLastError());info->relative_residual=norm(*s,s->w)/beta;
    if(std::isfinite(info->relative_residual)&&info->relative_residual<=rtol){cu(cudaMemcpy(out,s->x,size_t(n)*8,cudaMemcpyDeviceToDevice));return finish(CCX_FGMRES_OK);}
    if(breakdown)return finish(CCX_FGMRES_STAGNATION);
   }
   stalls=predicted>=previous*.99?stalls+1:0;previous=predicted;if(stalls>=3)return finish(CCX_FGMRES_STAGNATION);
  }
  return finish(CCX_FGMRES_ITERATION_LIMIT);
 }catch(const Error&e){return finish(e.status);}catch(...){return finish(CCX_FGMRES_FATAL);}}
