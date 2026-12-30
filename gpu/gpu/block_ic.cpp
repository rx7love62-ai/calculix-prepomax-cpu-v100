// Block IC(0) with double-precision PCG. The original symmetric upper CSR is read only.
#include "amg_trial.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <vector>
#include <omp.h>

using std::vector;
namespace {
double dot(const double *a,const double *b,int n) {
    double sum=0;
#pragma omp parallel for reduction(+:sum) schedule(static)
    for (int i=0;i<n;++i) sum+=a[i]*b[i];
    return sum;
}
struct BlockIC {
    const int *row,*col; const double *up;
    int n,base,blocks;
    vector<int> lr,lc,mirror;
    vector<double> low,lower_factor,diagonal,inverse_pivot;
    BlockIC(const int *ar,const int *ac,const double *av,int count,int first,int threads)
        :row(ar),col(ac),up(av),n(count),base(first),blocks(std::min(n,std::max(threads,2*threads))),
         lr(n+1),mirror(ar[n]-base),diagonal(n),inverse_pivot(n) {}
    bool prepare() {
        for(int i=0;i<n;++i) {
            for(int k=row[i]-base;k<row[i+1]-base;++k) {
                const int j=col[k]-base;
                if(j==i)diagonal[i]=up[k];
                else ++lr[j+1];
            }
            if(!(diagonal[i]>0 && std::isfinite(diagonal[i]))) return false;
        }
        for(int i=0;i<n;++i) lr[i+1]+=lr[i];
        lc.resize(lr[n]); low.resize(lr[n]); lower_factor.resize(lr[n]);
        {
            vector<int> cursor(lr);
            for(int i=0;i<n;++i)for(int k=row[i]-base;k<row[i+1]-base;++k) {
                int j=col[k]-base;
                if(j==i)continue;
                int p=cursor[j]++;
                lc[p]=i; low[p]=up[k]; mirror[k]=p;
            }
        }
#pragma omp parallel for schedule(static)
        for(int blk=0;blk<blocks;++blk) {
            int lo=(int)((int64_t)blk*n/blocks);
            int hi=(int)((int64_t)(blk+1)*n/blocks);
            for(int i=lo;i<hi;++i) {
                int ib=lr[i];
                while (ib<lr[i+1] && lc[ib]<lo)++ib;
                double pivot=diagonal[i];
                for(int p=ib;p<lr[i+1];++p) {
                    int j=lc[p],u=ib,v=lr[j];
                    while(v<lr[j+1] && lc[v]<lo)++v;
                    double val=low[p];
                    while(u<p && v<lr[j+1]) {
                        if(lc[u]<lc[v]) ++u;
                        else if(lc[v]<lc[u]) ++v;
                        else {
                            val-=lower_factor[u]*(1.0/inverse_pivot[lc[u]])*lower_factor[v];
                            ++u;++v;
                        }
                    }
                    lower_factor[p]=val*inverse_pivot[j];
                    pivot-=val*lower_factor[p];
                }
                if(!std::isfinite(pivot) || pivot<=diagonal[i]*1e-7) {
                    // Restart the incomplete row at its positive Jacobi pivot.
                    std::fill(lower_factor.begin()+ib,lower_factor.begin()+lr[i+1],0.0);
                    pivot=diagonal[i];
                }
                inverse_pivot[i]=1.0/pivot;
            }
        }
        return true;
    }
    void multiply(const double *x,double *y) const {
#pragma omp parallel for schedule(static)
        for(int i=0;i<n;++i) {
            double sum=0;
            for(int k=row[i]-base;k<row[i+1]-base;++k)sum+=up[k]*x[col[k]-base];
            for(int p=lr[i];p<lr[i+1];++p)sum+=low[p]*x[lc[p]];
            y[i]=sum;
        }
    }
    void apply(const double *r,double *z) const {
#pragma omp parallel for schedule(static)
        for(int blk=0;blk<blocks;++blk) {
            int lo=(int)((int64_t)blk*n/blocks);
            int hi=(int)((int64_t)(blk+1)*n/blocks);
            for(int i=lo;i<hi;++i) {
                double val=r[i];
                for(int p=lr[i];p<lr[i+1];++p)if(lc[p]>=lo)val-=lower_factor[p]*z[lc[p]];
                z[i]=val;
            }
            for(int i=hi-1;i>=lo;--i) {
                double val=z[i]*inverse_pivot[i];
                for(int k=row[i]-base;k<row[i+1]-base;++k) {
                    int j=col[k]-base;
                    if(j>=hi)break;
                    if(j!=i)val-=lower_factor[mirror[k]]*z[j];
                }
                z[i]=val;
            }
        }
    }
};
}
extern "C" QaAmgStatus qa_amg(const int *row,const int *col,const double *a,int n,int base,
              const double *b,double *x,uint64_t available,int maximum,double tolerance,
              int threads,QaAmgReport *report) {
    try {
        if(n<=0 || threads<1 || threads>64 || !report)return QA_AMG_INELIGIBLE;
        omp_set_num_threads(threads);
        const int nz=row[n]-base;
        if(nz<n)return QA_AMG_INELIGIBLE;
        const uint64_t need=uint64_t(nz-n)*20+uint64_t(nz)*4+uint64_t(n)*60+16*1048576;
        report->predicted_bytes=need;report->method=threads;
        if(need>=available)return QA_AMG_CAPACITY;
        BlockIC matrix(row,col,a,n,base,threads);
        if(!matrix.prepare())return QA_AMG_INELIGIBLE;
        report->hierarchy_bytes=uint64_t(nz-n)*20+uint64_t(nz)*4+uint64_t(n)*20;
        vector<double> r(b,b+n),z(n),p(n),q(n);
        std::fill(x,x+n,0.0);
        const double bn2=dot(b,b,n);
        if(bn2==0){report->relative_residual=0;return QA_AMG_OK;}
        if(!std::isfinite(bn2))return QA_AMG_NONFINITE;
        double rho=0;
        bool restart=true;
        for(int it=1;it<=maximum;++it) {
            matrix.apply(r.data(),z.data());
            const double next=dot(r.data(),z.data(),n);
            if(!(std::isfinite(next)&&next>0))return QA_AMG_CURVATURE;
            const double beta=restart?0:next/rho;
#pragma omp parallel for schedule(static)
            for(int i=0;i<n;++i)p[i]=z[i]+beta*p[i];
            matrix.multiply(p.data(),q.data());
            const double pq=dot(p.data(),q.data(),n);
            if(!(std::isfinite(pq)&&pq>0))return QA_AMG_CURVATURE;
            double alpha=next/pq,rr=0;
#pragma omp parallel for reduction(+:rr) schedule(static)
            for(int i=0;i<n;++i){x[i]+=alpha*p[i];r[i]-=alpha*q[i];rr+=r[i]*r[i];}
            if(!std::isfinite(rr))return QA_AMG_NONFINITE;
            rho=next;restart=false;
            report->iterations=it;report->relative_residual=std::sqrt(rr/bn2);
            if(report->relative_residual<=tolerance*.02) {
                matrix.multiply(x,q.data());
                rr=0;
#pragma omp parallel for reduction(+:rr) schedule(static)
                for(int i=0;i<n;++i){r[i]=b[i]-q[i];rr+=r[i]*r[i];}
                report->relative_residual=std::sqrt(rr/bn2);
                if(std::isfinite(report->relative_residual)&&report->relative_residual<=tolerance*.2)return QA_AMG_OK;
                restart=true;
            }
        }
        return QA_AMG_ITERATIONS;
    } catch(const std::bad_alloc&) {return QA_AMG_CAPACITY;}
      catch(...) {return QA_AMG_LIBRARY;}
}
