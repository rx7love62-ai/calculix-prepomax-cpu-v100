// Compiled twice. Dispatch from baseline C code after checking both CPU and OS.
#include <immintrin.h>
#include <cmath>
#include <cfloat>
#include <cstring>
#ifdef __AVX2__
#define WALL_NAME(name) name##_avx
#else
#define WALL_NAME(name) name##_sse
#endif

extern "C" int WALL_NAME(scale_matrix)(int n,int base,const int *rows,const int *col,
    const double *a,const double *scale,float *out)
{
    const __m128 finite=_mm_set1_ps(FLT_MAX);
    const __m128 mask=_mm_set1_ps(-0.0f);
    for(int i=0;i<n;++i) {
        int k=rows[i]-base, end=rows[i+1]-base;
        const double d=scale[i];
#ifdef __AVX2__
        for(;end-k>=4;k+=4){
            const auto cols=_mm_sub_epi32(_mm_loadu_si128((const __m128i*)(col+k)),_mm_set1_epi32(base));
            const auto mult=_mm256_i32gather_pd(scale,cols,8);
            const auto v=_mm256_mul_pd(_mm256_loadu_pd(a+k),_mm256_set1_pd(d));
            const auto f=_mm256_cvtpd_ps(_mm256_mul_pd(v,mult));
            if(_mm_movemask_ps(_mm_cmple_ps(_mm_andnot_ps(mask,f),finite))!=15) return 0;
            _mm_storeu_ps(out+k,f);
        }
#else
        for(;end-k>=2;k+=2) {
            auto mult=_mm_set_pd(scale[col[k+1]-base],scale[col[k]-base]);
            auto v=_mm_mul_pd(_mm_loadu_pd(a+k),_mm_set1_pd(d));
            auto f=_mm_cvtpd_ps(_mm_mul_pd(v,mult));
            if(_mm_movemask_ps(_mm_cmple_ps(_mm_andnot_ps(mask,f),finite))!=15) return 0;
            _mm_storel_epi64((__m128i*)(out+k),_mm_castps_si128(f));
        }
#endif
        for(;k<end;++k) {
            out[k]=(float)(a[k]*d*scale[col[k]-base]);
            if(!std::isfinite(out[k]))return 0;
        }
    }
    return 1;
}

// TwoSum for the accumulation, plus rounding error of the product.
// On baseline builds fma is the standard CRT operation with its software fallback.
static __forceinline void add_term(double& s,double& low,double a,double x) {
    const double p=-a*x;
#ifdef __AVX2__
    const double pe=_mm_cvtsd_f64(_mm_fmsub_sd(_mm_set_sd(-a),_mm_set_sd(x),_mm_set_sd(p)));
#else
    const double pe=std::fma(-a,x,-p);
#endif
    const double t=s+p, z=t-s;
    low+=((s-(t-z))+(p-z))+pe;
    s=t;
}
extern "C" void WALL_NAME(compensate)(int n,int base,const int *rows,const int *cols,
    const double *a,const double *b,const double *x,double *r,double *low)
{
    std::memcpy(r,b,n*sizeof(double));
    std::memset(low,0,n*sizeof(double));
    for(int i=0;i<n;++i){
        double ri=r[i], li=low[i];
        for(int k=rows[i]-base;k<rows[i+1]-base;++k) {
            const int j=cols[k]-base;
            add_term(ri,li,a[k],x[j]);
            if(j!=i)add_term(r[j],low[j],a[k],x[i]);
        }
        r[i]=ri+li;
    }
}

