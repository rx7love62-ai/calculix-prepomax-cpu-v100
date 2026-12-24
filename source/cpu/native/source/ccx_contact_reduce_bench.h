#ifndef CCX_CONTACT_REDUCE_BENCH_H
#define CCX_CONTACT_REDUCE_BENCH_H
#include <windows.h>
#include <stdio.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
static double ccx_cr_wall(void) {
    LARGE_INTEGER c,f; QueryPerformanceCounter(&c);QueryPerformanceFrequency(&f);
    return (double)c.QuadPart/(double)f.QuadPart;
}
static double ccx_cr_cpu(void) {
    FILETIME a,b,k,u;ULARGE_INTEGER x,y;
    if(!GetProcessTimes(GetCurrentProcess(),&a,&b,&k,&u)) exit(86);
    x.LowPart=k.dwLowDateTime;x.HighPart=k.dwHighDateTime;
    y.LowPart=u.dwLowDateTime;y.HighPart=u.dwHighDateTime;
    return ((double)x.QuadPart+(double)y.QuadPart)*1e-7;
}
static void ccx_cr_legacy(double *out,const double *src,size_t n,int planes,int workers) {
    if(ccx_cpu_reduce_blocked(out,src,n,planes,1,workers,1)) return;
    #pragma omp parallel for schedule(static) num_threads(workers)
    for(size_t i=0;i<n;++i) for(int j=0;j<planes;++j) out[i]+=src[(size_t)j*n+i];
}
static void ccx_cr_benchmark_part(FILE *log,const char *name,const double *input,
    const double *src,size_t n,int planes,int workers,const unsigned char *mask,
    size_t marked,size_t blocks) {
    double *ref=malloc((n?n:1)*sizeof(double)),*test=malloc((n?n:1)*sizeof(double));
    if(!ref||!test||!ccx_contact_mask_source_valid(src,n,planes,mask)) exit(86);
    memcpy(ref,input,n*sizeof(double));ccx_cr_legacy(ref,src,n,planes,workers);
    fprintf(log,"{\"part\":\"%s\",\"count\":%llu,\"planes\":%d,\"workers\":%d,\"masked_blocks\":%llu,\"total_blocks\":%llu,\"source_support_verified\":true,\"trials\":[",
        name,(unsigned long long)n,planes,workers,(unsigned long long)marked,(unsigned long long)blocks);
    /* Only 3 measured calls per version. Alternate order. Copy and comparison
     * are outside timing, identical inputs and complete arrays on every call. */
    for(int r=0;r<3;++r) for(int s=0;s<2;++s) {
        int fast=(s+r)%2;memcpy(test,input,n*sizeof(double));
        double c=ccx_cr_cpu(),w=ccx_cr_wall();
        if(fast) ccx_contact_reduce(test,src,n,planes,workers,mask);
        else ccx_cr_legacy(test,src,n,planes,workers);
        w=ccx_cr_wall()-w;c=ccx_cr_cpu()-c;
        int exact=memcmp(test,ref,n*sizeof(double))==0;
        fprintf(log,"%s{\"repeat\":%d,\"optimized\":%s,\"wall_s\":%.9g,\"process_cpu_s\":%.9g,\"all_bytes_equal\":%s}",
            (r||s)?",":"",r+1,fast?"true":"false",w,c,exact?"true":"false");
        fflush(log);if(!exact) exit(86);
    }
    fprintf(log,"]}");free(ref);free(test);
}
static void ccx_cr_benchmark(const double *ad,const double *ad1,size_t nd,
    const double *au,const double *au1,size_t nu,int planes,int workers,const CCXContactMask *m) {
    static int done=0;const char *path=getenv("CCX_CONTACT_REDUCE_BENCH");
    if(done||!path||!*path) return; done=1;
    int fd=_open(path,_O_WRONLY|_O_CREAT|_O_EXCL|_O_BINARY,_S_IREAD|_S_IWRITE);
    if(fd<0) {fprintf(stderr,"[CCX-contact-reduce] cannot exclusively create benchmark file\n");exit(86);}
    FILE *f=_fdopen(fd,"wb");if(!f) exit(86);
    fprintf(f,"{\"schema\":\"CCX.contact-reduce-benchmark/1\",\"scope\":\"actual input arrays at asymmetric reduction; excludes assembly, allocation, copies, mask build and verification\",\"parts\":[");
    ccx_cr_benchmark_part(f,"diagonal",ad,ad1,nd,planes,workers,m->diagonal,m->marked_d,m->nd);
    fprintf(f,",");
    ccx_cr_benchmark_part(f,"offdiagonal",au,au1,nu,planes,workers,m->offdiagonal,m->marked_u,m->nu);
    fprintf(f,"]}\n");fclose(f);
    fprintf(stderr,"[CCX-contact-reduce] benchmark_complete repeats=3 exact=1\n");
}
#endif
