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
    const int *row, *col;
    const double *up;
    int n, base, blocks;
    vector<int> lr, lc, factor_lower_row, factor_upper_row;
    vector<double> low, factor_lower, factor_upper, diagonal, inverse_pivot, rounded_pivot;

    BlockIC(const int *ar, const int *ac, const double *av, int count, int first, int threads)
        : row(ar), col(ac), up(av), n(count), base(first), blocks(std::min(n, 2*threads)),
          lr(n+1), factor_lower_row(n+1), factor_upper_row(n+1), diagonal(n), inverse_pivot(n), rounded_pivot(n) {}

    int boundary(int block) const {
        return int(int64_t(block)*n/blocks);
    }

    bool count() {
        for (int blk=0; blk<blocks; ++blk) {
            const int lo=boundary(blk), hi=boundary(blk+1);
            for (int i=lo; i<hi; ++i) {
                diagonal[i]=up[row[i]-base];
                if (!(diagonal[i]>0 && std::isfinite(diagonal[i]))) return false;
                for (int k=row[i]-base+1; k<row[i+1]-base; ++k) {
                    const int j=col[k]-base;
                    ++lr[j+1];
                    if (j<hi) {
                        ++factor_lower_row[j+1];
                        ++factor_upper_row[i+1];
                    }
                }
            }
        }
        for (int i=0; i<n; ++i) {
            lr[i+1]+=lr[i];
            factor_lower_row[i+1]+=factor_lower_row[i];
            factor_upper_row[i+1]+=factor_upper_row[i];
        }
        return true;
    }

    int local_lower_start(int i) const {
        return lr[i+1]-(factor_lower_row[i+1]-factor_lower_row[i]);
    }

    void prepare() {
        lc.resize(lr[n]);
        low.resize(lr[n]);
        factor_lower.resize(factor_lower_row[n]);
        factor_upper.resize(factor_upper_row[n]);
        {
            vector<int> cursor(lr);
            for (int i=0; i<n; ++i) {
                for (int k=row[i]-base+1; k<row[i+1]-base; ++k) {
                    const int p=cursor[col[k]-base]++;
                    lc[p]=i;
                    low[p]=up[k];
                }
            }
        }
#pragma omp parallel for schedule(static)
        for (int blk=0; blk<blocks; ++blk) {
            const int lo=boundary(blk), hi=boundary(blk+1);
            for (int i=lo; i<hi; ++i) {
                // Lower indices for the block are the suffix of each full lower row.
                const int offset=factor_lower_row[i]-local_lower_start(i);
                double pivot=diagonal[i];
                for (int p=local_lower_start(i); p<lr[i+1]; ++p) {
                    const int j=lc[p];
                    const int jb=local_lower_start(j);
                    const int j_offset=factor_lower_row[j]-jb;
                    int u=local_lower_start(i), v=jb;
                    double val=low[p];
                    while (u<p && v<lr[j+1]) {
                        if (lc[u]<lc[v]) ++u;
                        else if (lc[v]<lc[u]) ++v;
                        else {
                            val-=factor_lower[u+offset]*rounded_pivot[lc[u]]*factor_lower[v+j_offset];
                            ++u;
                            ++v;
                        }
                    }
                    factor_lower[p+offset]=val*inverse_pivot[j];
                    pivot-=val*factor_lower[p+offset];
                }
                if (!std::isfinite(pivot) || pivot<=diagonal[i]*1e-7) {
                    std::fill(factor_lower.begin()+factor_lower_row[i], factor_lower.begin()+factor_lower_row[i+1], 0.0);
                    pivot=diagonal[i];
                }
                inverse_pivot[i]=1.0/pivot;
                rounded_pivot[i]=1.0/inverse_pivot[i];
            }
        }
        // Writing the transpose by ascending lower row preserves each original upper row's order.
        vector<int> cursor(factor_upper_row);
#pragma omp parallel for schedule(static)
        for (int blk=0; blk<blocks; ++blk) {
            const int lo=boundary(blk), hi=boundary(blk+1);
            for (int i=lo; i<hi; ++i) {
                int p=local_lower_start(i);
                for (int k=factor_lower_row[i]; k<factor_lower_row[i+1]; ++k, ++p) {
                    factor_upper[cursor[lc[p]]++]=factor_lower[k];
                }
            }
        }
    }

    void multiply(const double *x, double *y) const {
#pragma omp parallel for schedule(static)
        for (int i=0; i<n; ++i) {
            double sum=0;
            for (int k=row[i]-base; k<row[i+1]-base; ++k) sum+=up[k]*x[col[k]-base];
            for (int p=lr[i]; p<lr[i+1]; ++p) sum+=low[p]*x[lc[p]];
            y[i]=sum;
        }
    }

    double multiply_dot(const double *x, double *y) const {
        double result=0;
#pragma omp parallel for reduction(+:result) schedule(static)
        for (int i=0; i<n; ++i) {
            double sum=0;
            for (int k=row[i]-base; k<row[i+1]-base; ++k) sum+=up[k]*x[col[k]-base];
            for (int p=lr[i]; p<lr[i+1]; ++p) sum+=low[p]*x[lc[p]];
            y[i]=sum;
            result+=x[i]*sum;
        }
        return result;
    }

    void apply(const double *r, double *z) const {
#pragma omp parallel for schedule(static)
        for (int blk=0; blk<blocks; ++blk) {
            const int lo=boundary(blk), hi=boundary(blk+1);
            for (int i=lo; i<hi; ++i) {
                double val=r[i];
                int p=local_lower_start(i);
                for (int k=factor_lower_row[i]; k<factor_lower_row[i+1]; ++k, ++p) val-=factor_lower[k]*z[lc[p]];
                z[i]=val;
            }
            for (int i=hi-1; i>=lo; --i) {
                double val=z[i]*inverse_pivot[i];
                int p=row[i]-base+1;
                for (int k=factor_upper_row[i]; k<factor_upper_row[i+1]; ++k, ++p) val-=factor_upper[k]*z[col[p]-base];
                z[i]=val;
            }
        }
    }
};
}
extern "C" QaAmgStatus qa_amg(const int *row,const int *col,const double *a,int n,int base,
              const double *b,double *x,uint64_t available,int maximum,double tolerance,
              int threads,bool limit_stagnation,QaAmgReport *report) {
    try {
        if(n<=0 || threads<1 || threads>64 || !report)return QA_AMG_INELIGIBLE;
        omp_set_num_threads(threads);
        const int nz=row[n]-base;
        if(nz<n)return QA_AMG_INELIGIBLE;
        report->method=threads;
        const uint64_t lower_bytes=uint64_t(nz-n)*12;
        const uint64_t fixed=uint64_t(n)*72+16+16*1048576;
        report->predicted_bytes=lower_bytes+fixed;
        if(report->predicted_bytes>=available)return QA_AMG_CAPACITY;
        BlockIC matrix(row,col,a,n,base,threads);
        if(!matrix.count())return QA_AMG_INELIGIBLE;
        const uint64_t factors=uint64_t(matrix.factor_upper_row[n])*16;
        report->predicted_bytes+=factors;
        if(report->predicted_bytes>=available)return QA_AMG_CAPACITY;
        matrix.prepare();
        report->hierarchy_bytes=lower_bytes+factors+uint64_t(n)*36+12;
        vector<double> r(b,b+n),z(n),p(n),q(n);
        std::fill(x,x+n,0.0);
        const double bn2=dot(b,b,n);
        if(bn2==0){report->relative_residual=0;return QA_AMG_OK;}
        if(!std::isfinite(bn2))return QA_AMG_NONFINITE;
        double rho=0;
        bool restart = true;
        double best_residual = 1.0, last_checkpoint = 1.0;
        int stagnant_windows = 0;
        for(int it=1;it<=maximum;++it) {
            matrix.apply(r.data(),z.data());
            const double next=dot(r.data(),z.data(),n);
            if(!(std::isfinite(next)&&next>0))return QA_AMG_CURVATURE;
            const double beta=restart?0:next/rho;
#pragma omp parallel for schedule(static)
            for(int i=0;i<n;++i)p[i]=z[i]+beta*p[i];
            const double pq=matrix.multiply_dot(p.data(),q.data());
            if(!(std::isfinite(pq)&&pq>0))return QA_AMG_CURVATURE;
            double alpha=next/pq,rr=0;
#pragma omp parallel for reduction(+:rr) schedule(static)
            for(int i=0;i<n;++i){x[i]+=alpha*p[i];r[i]-=alpha*q[i];rr+=r[i]*r[i];}
            if(!std::isfinite(rr))return QA_AMG_NONFINITE;
            rho=next;restart=false;
            report->iterations=it;report->relative_residual=std::sqrt(rr/bn2);
            if (limit_stagnation) {
                best_residual = std::min(best_residual, report->relative_residual);
                if (it % 64 == 0) {
                    if (best_residual > 1e-5 && best_residual >= last_checkpoint * 0.95) {
                        ++stagnant_windows;
                        if (stagnant_windows == 3) return QA_AMG_STAGNATION;
                    } else {
                        stagnant_windows = 0;
                    }
                    last_checkpoint = best_residual;
                }
            }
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
