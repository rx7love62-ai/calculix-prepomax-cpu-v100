// Tensor-product elasticity preconditioner on a certified Cartesian C3D8 grid.
// All products and acceptance tests use the original assembled FP64 coefficients.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <omp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>
#include "../certification/source/grid_contract.h"

namespace {
using Vector = std::vector<double>;
void require(bool ok) { if (!ok) throw std::runtime_error("unsupported input or failed residual check"); }

struct MappedGrid {
    HANDLE object{};
    const char* view{};
    ~MappedGrid() { if (view) UnmapViewOfFile(view); if (object) CloseHandle(object); }
    void open(int n) {
        wchar_t name[256]{};
        DWORD size = GetEnvironmentVariableW(L"CCX_CPU_GRID_MAP",name,256);
        require(size>0 && size<256);
        object=OpenFileMappingW(FILE_MAP_READ,FALSE,name);
        require(object!=nullptr);
        view=static_cast<const char*>(MapViewOfFile(object,FILE_MAP_READ,0,0,sizeof(ccx_cert::GridHeader)+sizeof(int)*static_cast<size_t>(n)));
        require(view!=nullptr);
    }
};
using Gemm=void (__cdecl *)(int,int,int,int,int,int,double,const double*,int,const double*,int,double,double*,int);
using LocalThreads=int (__cdecl *)(int);
struct Blas {
    Gemm gemm{};
    LocalThreads set_local{};
    int previous{};
    explicit Blas(int threads) {
        HMODULE mod=GetModuleHandleW(L"mkl_rt.2.dll");
        require(mod!=nullptr);
        gemm=reinterpret_cast<Gemm>(GetProcAddress(mod,"cblas_dgemm"));
        // The lowercase Windows export is the Fortran by-reference entry.
        set_local=reinterpret_cast<LocalThreads>(GetProcAddress(mod,"MKL_Set_Num_Threads_Local"));
        require(gemm!=nullptr && set_local!=nullptr);
        previous=set_local(threads);
    }
    ~Blas() { if(set_local) set_local(previous); }
    void multiply(bool ta,bool tb,int m,int n,int k,const double* a,int la,const double* b,int lb,double* c) const {
        gemm(101,ta?112:111,tb?112:111,m,n,k,1.0,a,la,b,lb,0.0,c,n);
    }
};
struct Axis {
    int n{};
    Vector basis, eigen;
    void build(int full,int ends,double h) {
        require(full>=2 && full<=513 && ends>=0 && ends<=3 && h>0 && std::isfinite(h));
        const int intervals=full-1, lo=ends&1, hi=(ends>>1)&1;
        n=full-lo-hi; require(n>0);
        basis.resize(size_t(n)*n); eigen.resize(n);
        const double pi=std::acos(-1.0);
        for(int k=0;k<n;++k) {
            double theta=pi*(double(k)+0.5*(lo+hi))/intervals;
            double half_sin=std::sin(0.5*theta);
            eigen[k]=12*half_sin*half_sin/(h*h*(2+std::cos(theta)));
            Vector v(full);
            for(int j=0;j<full;++j) v[j]=lo?std::sin(j*theta):std::cos(j*theta);
            if(lo) v.front()=0;
            if(hi) v.back()=0;
            double mass=0;
            for(int j=0;j<intervals;++j) mass+=v[j]*v[j]+v[j]*v[j+1]+v[j+1]*v[j+1];
            double scale=1/std::sqrt(mass*h/3);
            require(std::isfinite(scale));
            for(int j=0;j<n;++j) basis[size_t(j)*n+k]=v[j+lo]*scale;
        }
    }
};
struct Component {
    std::array<Axis,3> axis;
    int offset{}, count{};
    Vector inverse;
    void build(int comp,const ccx_cert::GridHeader& h,int base_index,int remaining) {
        offset=base_index;
        for(int a=0;a<3;++a) axis[a].build(h.full_nodes[a],h.ends[comp][a],h.spacing[a]);
        const int nx=axis[0].n,ny=axis[1].n,nz=axis[2].n;
        auto length=int64_t(nx)*ny*nz; require(length>0 && length<=remaining);
        count=static_cast<int>(length); inverse.resize(count);
        for(int z=0;z<nz;++z) for(int y=0;y<ny;++y) for(int x=0;x<nx;++x) {
            std::array<int,3> at{x,y,z};
            double value=0;
            for(int a=0;a<3;++a) value+=axis[a].eigen[at[a]]*(a==comp?h.lambda+2*h.mu:h.mu);
            require(value>0 && std::isfinite(value));
            inverse[(z*ny+y)*nx+x]=1/value;
        }
    }
    void apply(const Blas& blas,const int* map,const Vector& r,Vector& out,Vector& a,Vector& b,int threads) const {
        int nx=axis[0].n,ny=axis[1].n,nz=axis[2].n,plane=nx*ny;
        const double *vx=axis[0].basis.data(), *vy=axis[1].basis.data(), *vz=axis[2].basis.data();
        #pragma omp parallel for num_threads(threads) schedule(static)
        for(int i=0;i<count;++i) a[i]=r[map[offset+i]];
        blas.multiply(true,false,nz,plane,nz,vz,nz,a.data(),plane,b.data());
        for(int z=0;z<nz;++z) blas.multiply(true,false,ny,nx,ny,vy,ny,&b[z*plane],nx,&a[z*plane]);
        blas.multiply(false,false,nz*ny,nx,nx,a.data(),nx,vx,nx,b.data());
        #pragma omp parallel for num_threads(threads) schedule(static)
        for(int i=0;i<count;++i) b[i]*=inverse[i];
        blas.multiply(false,true,nz*ny,nx,nx,b.data(),nx,vx,nx,a.data());
        for(int z=0;z<nz;++z) blas.multiply(false,false,ny,nx,ny,vy,ny,&a[z*plane],nx,&b[z*plane]);
        blas.multiply(false,false,nz,plane,nz,vz,nz,b.data(),plane,a.data());
        #pragma omp parallel for num_threads(threads) schedule(static)
        for(int i=0;i<count;++i) out[map[offset+i]]=a[i];
    }
};
struct Matrix {
    int n,base,threads;
    const int *rows,*columns;
    const double* values;
    std::vector<int> lower_rows,lower_columns;
    Vector lower_values;
    Matrix(int size,int origin,const int* row,const int* col,const double* val,int nt):
        n(size),base(origin),threads(nt),rows(row),columns(col),values(val),lower_rows(size_t(n)+1) {
        for(int i=0;i<n;++i) {
            require(rows[i+1]>rows[i]);
            int prev=i-1;
            for(int p=rows[i]-base;p<rows[i+1]-base;++p) {
                int j=columns[p]-base; require(j>prev && j<n && std::isfinite(values[p]));
                if(p==rows[i]-base) require(j==i && values[p]>0);
                if(j!=i) ++lower_rows[j+1];
                prev=j;
            }
        }
        for(int i=0;i<n;++i) lower_rows[i+1]+=lower_rows[i];
        lower_columns.resize(lower_rows[n]); lower_values.resize(lower_rows[n]);
        auto next=lower_rows;
        for(int i=0;i<n;++i) for(int p=rows[i]-base+1;p<rows[i+1]-base;++p) {
            int k=next[columns[p]-base]++; lower_columns[k]=i; lower_values[k]=values[p];
        }
    }
    void product(const Vector& x, Vector& y) const {
        #pragma omp parallel for num_threads(threads) schedule(static)
        for(int i=0;i<n;++i) {
            double sum=0;
            for(int p=rows[i]-base;p<rows[i+1]-base;++p) sum+=values[p]*x[columns[p]-base];
            for(int p=lower_rows[i];p<lower_rows[i+1];++p) sum+=lower_values[p]*x[lower_columns[p]];
            y[i]=sum;
        }
    }
    void residual(const double* b,const Vector& x,Vector& r,double norm_b,double& relative,double& component) const {
        // Long accumulation with Neumaier compensation also covers MSVC's binary64 long double.
        double sumsq=0; struct alignas(64) PerThread { double value{}; }; std::array<PerThread,32> maxcomp{}; int finite=1;
        #pragma omp parallel for num_threads(threads) reduction(+:sumsq) reduction(&:finite) schedule(static)
        for(int i=0;i<n;++i) {
            double sum=b[i], correction=0, denom=std::abs(b[i]);
            auto subtract=[&](double term) {
                double y=-term,t=sum+y;
                correction+=std::abs(sum)>=std::abs(y)?(sum-t)+y:(y-t)+sum;
                sum=t; denom+=std::abs(term);
            };
            for(int p=rows[i]-base;p<rows[i+1]-base;++p) subtract(values[p]*x[columns[p]-base]);
            for(int p=lower_rows[i];p<lower_rows[i+1];++p) subtract(lower_values[p]*x[lower_columns[p]]);
            r[i]=sum+correction;
            double scaled=denom?std::abs(r[i])/denom:std::abs(r[i]);
            if(!std::isfinite(scaled)||!std::isfinite(r[i])||!std::isfinite(denom)) finite=0;
            auto& local_max=maxcomp[omp_get_thread_num()].value; local_max=std::max(local_max,scaled); sumsq+=r[i]*r[i];
        }
        require(finite!=0 && std::isfinite(sumsq));
        relative=std::sqrt(sumsq)/norm_b; component=0; for (const auto& v:maxcomp) component=std::max(component,v.value);
    }
};
double dot(const Vector& a,const Vector& b,int threads) {
    double sum=0; int n=static_cast<int>(a.size());
    #pragma omp parallel for num_threads(threads) reduction(+:sum) schedule(static)
    for(int i=0;i<n;++i) sum+=a[i]*b[i];
    return sum;
}
}
extern "C" __declspec(dllexport) int __cdecl ccx_grid_solve_v1(int n,int base,const int* rows,const int* cols,const double* values,
    const double* b,double* x,uint64_t allowance,int maxit,int threads,double* relative,double* component,int* iterations) noexcept {
    try {
        require(n>0 && (base==0||base==1) && rows&&cols&&values&&b&&x&&relative&&component&&iterations && maxit>0);
        require(rows[0]==base && int64_t(rows[n])-base>=n);
        const uint64_t entries=uint64_t(rows[n]-base), work=12*(entries-n)+uint64_t(n)*112+(64ull<<20);
        require(work<=allowance);
        threads=std::clamp(threads,1,32);
        MappedGrid mapping; mapping.open(n);
        ccx_cert::GridHeader h{}; std::memcpy(&h,mapping.view,sizeof(h));
        require(std::memcmp(h.magic,"CCXFD01",8)==0 && h.total_n==n && std::isfinite(h.lambda) && std::isfinite(h.mu) && h.mu>0 && h.lambda+2*h.mu>0);
        auto map=reinterpret_cast<const int*>(mapping.view+sizeof(h));
        {std::vector<unsigned char> seen(n);
         for(int i=0;i<n;++i) {int j=map[i]; require(j>=0 && j<n && !seen[j]); seen[j]=1;}}
        Blas blas(threads); std::array<Component,3> parts;
        int count=0,largest=0;
        for(int c=0;c<3;++c) { parts[c].build(c,h,count,n-count); count+=parts[c].count; largest=std::max(largest,parts[c].count); }
        require(count==n);
        Matrix matrix(n,base,rows,cols,values,threads);
        Vector r(b,b+n),solution(n),z(n),p(n),ap(n),a(largest),buf(largest);
        const double bnorm=std::sqrt(dot(r,r,threads));
        require(std::isfinite(bnorm));
        if(bnorm==0) {
            require(std::all_of(r.begin(),r.end(),[](double v){return v==0;}));
            std::fill(x,x+n,0.0); *relative=*component=0; *iterations=0; return 1;
        }
        int total=0;
        for(int cycle=0;cycle<4 && total<maxit;++cycle) {
            double rho_prev=0;
            const double startnorm=std::sqrt(dot(r,r,threads));
            const double target=cycle==0?5e-13*bnorm:1e-3*startnorm;
            for(int it=0;total<maxit;++it) {
                for(const auto& c:parts) c.apply(blas,map,r,z,a,buf,threads);
                double rho=dot(r,z,threads); require(rho>0 && std::isfinite(rho));
                const double beta=it?rho/rho_prev:0;
                #pragma omp parallel for num_threads(threads) schedule(static)
                for(int i=0;i<n;++i) p[i]=z[i]+beta*p[i];
                matrix.product(p,ap); double denom=dot(p,ap,threads); require(denom>0 && std::isfinite(denom));
                double alpha=rho/denom; require(std::isfinite(alpha));
                #pragma omp parallel for num_threads(threads) schedule(static)
                for(int i=0;i<n;++i) {solution[i]+=alpha*p[i]; r[i]-=alpha*ap[i];}
                ++total; rho_prev=rho;
                if(std::sqrt(dot(r,r,threads))<=target) break;
            }
            matrix.residual(b,solution,r,bnorm,*relative,*component);
            if(*relative<=2e-12 && *component<=1e-9) {
                std::copy(solution.begin(),solution.end(),x); *iterations=total; return 1;
            }
        }
        *iterations=total;
    } catch(...) {}
    return 0;
}

