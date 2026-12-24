/* Isolated test, compiled against the same precision.inc as the bridge.
 * A square root clamp and a free tip at (L,0,0) give an analytically
 * known 2-by-2 transverse problem. No solver stubs are used in the live build. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <stdarg.h>
#define MIB (UINT64_C(1024)*1024)
typedef struct {const int *rows,*columns; const double *values;} Call;
static struct {int n,base;double matrix_norm;} matrix={3,0,2.0};
static uint64_t freeb=32*1024*MIB;
static uint64_t available_bytes(int phase){(void)phase;return freeb;}
static void record(const char *fmt,...){(void)fmt;}
static bool read_env(const wchar_t *name,wchar_t *out,DWORD length){
    return GetEnvironmentVariableW(name,out,length)>0;
}
static double max_double(double x,double y){return x>y?x:y;}
#include "source/cpu/source/precision.inc"
#define TEST(x) do { if(!(x)){fprintf(stderr,"FAIL line %d %s\n",__LINE__,#x);return 1;}++checks; } while(0)
int main(void){
    int checks=0;
    double xyz[]={0,-1,-1, 0,-1,1, 0,1,1, 0,1,-1, 3,0,0};
    double b[]={0,1,-1},k[]={2,1,1.-1e-8,1},before[4];
    int idx[20]={0},off[]={0,1,3,4},col[]={0,1,2,2};
    Call c={off,col,k};
    TrialPair v[3]; double r=0,a=0,l=0;
    for(int i=0;i<4;i++)for(int j=1;j<4;j++)idx[4*i+j]=-2*(i*3+j);
    idx[17]=1;idx[18]=2;idx[19]=3;
    memcpy(before,k,sizeof(k));
    SetEnvironmentVariableW(L"CCX_CPU_PRECISION",L"auto");
    TEST(!choose_direct_before_factor(&c));
    ccx_preview_context(5,4,3,idx,xyz,b);
    TEST(!precision_trial(&preview,&c,v,&r,&a,&l));
    TEST(fabs(r/1e-8-1)<1e-6);
    TEST(fabs(a/(2*sqrt(2.)*1e8)-1)<1e-6);
    TEST(choose_direct_before_factor(&c));
    TEST(!memcmp(before,k,sizeof(k)));
    TEST(b[0]==0.&&b[1]==1.&&b[2]==-1.);
    b[2]=1;
    TEST(!choose_direct_before_factor(&c));
    b[2]=-1;
    for(int j=0;j<4;j++){++off[j];++col[j];}
    matrix.base=1;
    TEST(choose_direct_before_factor(&c));
    for(int j=0;j<15;j++)xyz[j]*=1e3;
    for(int j=0;j<4;j++)k[j]*=7.;
    matrix.matrix_norm*=7.;
    TEST(choose_direct_before_factor(&c));
    freeb=1*MIB; TEST(!choose_direct_before_factor(&c)); freeb=32*1024*MIB;
    idx[1]=0; TEST(!choose_direct_before_factor(&c));idx[1]=-2;
    idx[1]=-1; TEST(!choose_direct_before_factor(&c));idx[1]=-2;
    idx[18]=3; TEST(!choose_direct_before_factor(&c));idx[18]=2;
    idx[19]=4; TEST(!choose_direct_before_factor(&c));idx[19]=3;
    idx[17]=0; TEST(!choose_direct_before_factor(&c));idx[17]=1;
    b[2]=NAN;TEST(!choose_direct_before_factor(&c));b[2]=-1;
    k[2]=7;TEST(!choose_direct_before_factor(&c));k[2]=7*(1.-1e-8);
    k[0]=-2; TEST(!choose_direct_before_factor(&c));k[0]=14;
    SetEnvironmentVariableW(L"CCX_CPU_PRECISION",L"fixed");
    TEST(!choose_direct_before_factor(&c));
    SetEnvironmentVariableW(L"CCX_CPU_PRECISION",L"auto");
    TEST(choose_direct_before_factor(&c));
    ccx_preview_context(0,0,0,NULL,NULL,NULL);
    TEST(!choose_direct_before_factor(&c));
    printf("PASS %d checks. Normalized low eigenvalue %.12g, projected amplification %.12g.\n",checks,r,a);
    return 0;
}
