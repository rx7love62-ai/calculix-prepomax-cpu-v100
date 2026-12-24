// MSVC x64, separate translation unit compiled with /arch:AVX2.
#include "wall_rows.h"
#include <immintrin.h>

#if !defined(__AVX2__) || defined(__AVX512F__)
#error Build wall_avx2.cpp with /arch:AVX2
#endif

namespace wall_detail {
static __forceinline __m256i difference(const int *a, const int *b, const int *c)
{
    const __m256i u = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(a));
    const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(b));
    const __m256i w = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(c));
    return _mm256_or_si256(_mm256_xor_si256(u,v), _mm256_xor_si256(u,w));
}

// Compare every column. The final 8 can overlap the prior 8 but never
// extend beyond the row, even for the very last row of the matrix.
static __forceinline bool equal_suffix(const int *a, const int *b, const int *c, int len)
{
    int k = len - 8;
    __m256i diff = difference(a+k,b+k,c+k);
    for (k=0; k<len-8; k+=8) {
        diff = _mm256_or_si256(diff,difference(a+k,b+k,c+k));
    }
    return _mm256_testz_si256(diff,diff) != 0;
}

// Three translational DOFs often share exactly the same neighboring nodes.
// Only fuse rows after checking the full pattern. The (3x3) leading block
// is triangular. For every other j, keep row order when subtracting from
// r[j] and column order when subtracting from r[i], r[i+1], r[i+2].
static __forceinline bool three_rows(int i, int base, const int *rows, const int *cols,
                                     const double *values, const double *x,
                                     double *__restrict r)
{
    const int a = rows[i] - base;
    const int b = rows[i+1] - base;
    const int c = rows[i+2] - base;
    const int len = b-a-3;
    if (len<8 || c-b-2 != len || rows[i+3]-base-c-1 != len) return false;
    // Since each row is strictly ascending and upper triangular, its last
    // entry in the local block suffices to identify all preceding entries.
    const int end = i+2+base;
    if (cols[a+2]!=end || cols[b+1]!=end || cols[c]!=end ||
        !equal_suffix(cols+a+3,cols+b+2,cols+c+1,len)) return false;

    const double x0=x[i], x1=x[i+1], x2=x[i+2];
    double r0=r[i], r1=r[i+1], r2=r[i+2];
    r0 -= values[a]*x0;
    r0 -= values[a+1]*x1;
    r0 -= values[a+2]*x2;
    r1 -= values[a+1]*x0;
    r1 -= values[b]*x1;
    r1 -= values[b+1]*x2;
    r2 -= values[a+2]*x0;
    r2 -= values[b+1]*x1;
    r2 -= values[c]*x2;

    const double *v0 = values+a+3;
    const double *v1 = values+b+2;
    const double *v2 = values+c+1;
    const int *jcol = cols+a+3;
    int k=0;
    const __m256d sx0=_mm256_set1_pd(x0), sx1=_mm256_set1_pd(x1), sx2=_mm256_set1_pd(x2);
    for (; k<len-3; k+=4) {
        const int j=jcol[k]-base, h=jcol[k+1]-base, o=jcol[k+2]-base, p=jcol[k+3]-base;
        const __m256d xx=_mm256_set_pd(x[p],x[o],x[h],x[j]);
        __m256d rr = _mm256_set_pd(r[p],r[o],r[h],r[j]);
        const __m256d a0=_mm256_loadu_pd(v0+k), a1=_mm256_loadu_pd(v1+k), a2=_mm256_loadu_pd(v2+k);
        rr=_mm256_sub_pd(rr,_mm256_mul_pd(a0,sx0));
        rr=_mm256_sub_pd(rr,_mm256_mul_pd(a1,sx1));
        rr=_mm256_sub_pd(rr,_mm256_mul_pd(a2,sx2));
        auto reduce = [] (double q, __m256d t) {
            const __m128d lo=_mm256_castpd256_pd128(t), hi=_mm256_extractf128_pd(t,1);
            q -= _mm_cvtsd_f64(lo); q -= _mm_cvtsd_f64(_mm_unpackhi_pd(lo,lo));
            q -= _mm_cvtsd_f64(hi); q -= _mm_cvtsd_f64(_mm_unpackhi_pd(hi,hi));
            return q;
        };
        r0 = reduce(r0,_mm256_mul_pd(a0,xx));
        r1 = reduce(r1,_mm256_mul_pd(a1,xx));
        r2 = reduce(r2,_mm256_mul_pd(a2,xx));
        _mm_storel_pd(r+j,_mm256_castpd256_pd128(rr));
        _mm_storeh_pd(r+h,_mm256_castpd256_pd128(rr));
        _mm_storel_pd(r+o,_mm256_extractf128_pd(rr,1));
        _mm_storeh_pd(r+p,_mm256_extractf128_pd(rr,1));
    }
    for (; k<len; ++k) {
        const int j = jcol[k]-base;
        const double a0=v0[k], a1=v1[k], a2=v2[k];
        const double xj=x[j];
        r0 -= a0*xj;
        r1 -= a1*xj;
        r2 -= a2*xj;
        double rj = r[j];
        rj -= a0*x0;
        rj -= a1*x1;
        rj -= a2*x2;
        r[j]=rj;
    }
    r[i]=r0;
    r[i+1]=r1;
    r[i+2]=r2;
    return true;
}

void avx2(int n, int base, const int *rows, const int *cols,
          const double *values, const double *x, double *r)
{
    int i=0;
    while (i<n) {
        if (n-i>=3 && three_rows(i,base,rows,cols,values,x,r)) {
            i+=3;
        } else {
            one_row(i,base,rows,cols,values,x,r);
            ++i;
        }
    }
    _mm256_zeroupper();
}
}

