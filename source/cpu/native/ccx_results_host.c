/* FP64 C3D10 athermal elastic fields; CPU retains contact and convergence. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "ccx_results_host.h"
#include "source/ccx_phase_profile.h"
typedef char results_int32[(sizeof(int)==4)?1:-1];
typedef char results_fp64[(sizeof(double)==8)?1:-1];
typedef int (__cdecl *results_fn)(int,const double*,const double*,
 const double*,const double*,const int*,double*,double*,double*,double*,int*,int);
enum { STRAIN=0,PK2=1,CAUCHY=2,FORCE=3,TANGENT=4,NFIELDS=5,CAP=4 };
static const char *names[NFIELDS]={"strain","pk2","cauchy","force","tangent"};
static const double tolerance=1.e-11;
static HMODULE module;static results_fn bridge;
static unsigned long call_count,capture_batches;
struct record {
 double absolute[NFIELDS],peak[NFIELDS],ambient;
 int begun,consumed,bad,ipmask,cauchymask,force_valid;
};
struct capture {
 double co[30],u[30],young[4],poisson[4];
 double gpu[102],cpu[102],before[30],after[30];
};
static struct {
 struct ccx_results_inputs a;
 int mode,active,count,bulk,eligible,invalid,ncapture,download_mask;
 int *map,*ids,*status,*nlgeom,*nodes;
 double *strain,*pk2,*cauchy,*force,*young,*poisson,*before;
 struct record *records;struct capture capture[CAP];
 wchar_t capture_dir[32768];
 double prepare_seconds,gpu_seconds;
} b;
static void fail(const char *s) {
 fprintf(stderr,"[CCX-results-GPU] FATAL %s (Windows error %lu)\n",s,(unsigned long)GetLastError());
 fflush(stderr);ExitProcess(222);
}
static double seconds(void) {
 LARGE_INTEGER t,f;QueryPerformanceCounter(&t);QueryPerformanceFrequency(&f);
 return (double)t.QuadPart/(double)f.QuadPart;
}
static int absolute_path(const wchar_t *p) {
 return (p[0]&&p[1]==L':'&&(p[2]==L'\\'||p[2]==L'/'))||(p[0]==L'\\'&&p[1]==L'\\');
}
#include "host_scratch_pool.h"
#ifndef _OPENMP
#error OpenMP is required for parallel element packing
#endif
static int read_mode(void) {
 const char *s=getenv("CCX_GPU_RESULTS");
 if(!s||!*s||!strcmp(s,"off"))return 0;
 if(!strcmp(s,"verify"))return 1;
 if(!strcmp(s,"on"))return 2;
 fail("CCX_GPU_RESULTS must be off, verify, or on");return 0;
}
static void load_bridge(void) {
 wchar_t path[32768];DWORD n;if(bridge)return;
 n=GetEnvironmentVariableW(L"CCX_ELEMENT_BRIDGE",path,32768);
 if(!n||n>=32768||!absolute_path(path))fail("CCX_ELEMENT_BRIDGE must name an absolute existing DLL");
 module=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
 if(!module)fail("cannot load CCX_ELEMENT_BRIDGE");
 bridge=(results_fn)GetProcAddress(module,"ccx_elements_results_v2");
 if(!bridge)fail("DLL does not export ccx_elements_results_v2");
 fprintf(stderr,"[CCX-results-GPU] loaded FP64 C3D10 fields ABI v2\n");fflush(stderr);
}
static void release(void) {
 memset(&b,0,sizeof(b));scratch_cursor=0;
}
static int needed_download_mask(const struct ccx_results_inputs *a) {
 return (a->calcul_cauchy==1?4:2)|(a->iout>0?1:0)|(a->calcul_fn==1?8:0);
}
static int global_guard(const struct ccx_results_inputs *a) {
 return a->nmethod==1&&a->ithermal==0&&a->iprestr==0&&a->mortartrafo==0&&
  a->icmd==0&&a->nener==0&&a->ikin==0&&a->mi0>=4&&a->mi1==3&&a->mi2==1&&
  a->iout>=-1&&a->iout<=2&&(a->iperturb0==0||a->iperturb0>=2)&&
  (a->iperturb1==0||a->iperturb1==1)&&a->ntmat>=1&&a->ncmat>=2;
}
static int element_guard(const struct ccx_results_inputs *a,int e) {
 int m;if(a->ipkon[e]<0||memcmp(a->lakon+(size_t)e*8,"C3D10   ",8))return 0;
 m=a->ielmat[(size_t)e*a->mi2]-1;
 if(m<0||a->nelcon[2*m]!=2||a->nelcon[2*m+1]<1)return 0;
 if(a->norien&&(!a->ielorien||a->ielorien[(size_t)e*a->mi2]))return 0;
 return 1;
}
static int pack(const struct ccx_results_inputs *a,int e,int p,double *co,double *u) {
 int j,k,node,m=a->ielmat[(size_t)e*a->mi2]-1;
 size_t material=(size_t)m*a->ntmat*(a->ncmat+1);
 double E=a->elcon[material+1],nu=a->elcon[material+2];
 if(!isfinite(E)||!isfinite(nu)||E<=0.||nu<=-1.||nu>=.5)return 0;
 for(j=0;j<10;++j) {
  node=a->kon[a->ipkon[e]+j]-1;if(node<0||node>=a->nk)return 0;
  for(k=0;k<j;++k)if(node==b.nodes[(size_t)p*10+k])return 0;
  b.nodes[(size_t)p*10+j]=node;
  for(k=0;k<3;++k) {
   double x=a->co[(size_t)node*3+k],v=a->v[(size_t)node*4+k+1];
   if(!isfinite(x)||!isfinite(v))return 0;
   co[(size_t)p*30+j*3+k]=x;u[(size_t)p*30+j*3+k]=v;
  }
 }
 for(j=0;j<4;++j){b.young[(size_t)p*4+j]=E;b.poisson[(size_t)p*4+j]=nu;}
 b.nlgeom[p]=a->iperturb1;return 1;
}
void ccx_results_prepare(const struct ccx_results_inputs *a) {
 double *co,*u,start,gpu_start;int mode,e,p,result,*valid,capture_present;DWORD n,capture_error;
 if(b.active)fail("nested results batch unsupported");
 mode=read_mode();if(!mode)return;
 release();b.a=*a;b.active=1;b.mode=mode;++call_count;start=seconds();
 SetLastError(ERROR_SUCCESS);
 n=GetEnvironmentVariableW(L"CCX_ELEMENT_CAPTURE_DIR",b.capture_dir,32768);
 capture_error=GetLastError();
 if(n>=32700||(n&&!absolute_path(b.capture_dir)))fail("Invalid absolute capture directory");
 if(!n&&capture_error!=ERROR_SUCCESS&&capture_error!=ERROR_ENVVAR_NOT_FOUND)
  fail("Cannot read results capture environment");
 capture_present=(n!=0||capture_error==ERROR_SUCCESS);
 b.download_mask=(mode==1||capture_present)?15:needed_download_mask(a);
 if(!global_guard(a)) {
  fprintf(stderr,"[CCX-results-GPU] call=%lu mode=%s fallback=global_guard "
   "nmethod=%d thermal=%d iprestr=%d mortartrafo=%d icmd=%d nener=%d "
   "ikin=%d iperturb=%d,%d iout=%d mi=%d,%d,%d\n",call_count,
   mode==1?"verify":"on",a->nmethod,a->ithermal,a->iprestr,a->mortartrafo,
   a->icmd,a->nener,a->ikin,a->iperturb0,a->iperturb1,a->iout,a->mi0,a->mi1,a->mi2);return;
 }
 b.bulk=a->ne0<a->ne?a->ne0:a->ne;
 if(b.bulk<0||a->ne<0)fail("negative element count");
 b.map=alloc((size_t)a->ne,sizeof(int));for(e=0;e<a->ne;++e)b.map[e]=-1;
 for(e=0;e<b.bulk;++e)if(element_guard(a,e))++b.eligible;
 if(!b.eligible)return;
 load_bridge();
 b.ids=alloc(b.eligible,sizeof(int));b.status=alloc(b.eligible,sizeof(int));
 b.nlgeom=alloc(b.eligible,sizeof(int));b.nodes=alloc((size_t)b.eligible*10,sizeof(int));
 b.young=alloc((size_t)b.eligible*4,sizeof(double));b.poisson=alloc((size_t)b.eligible*4,sizeof(double));
 b.strain=alloc((size_t)b.eligible*24,sizeof(double));b.pk2=alloc((size_t)b.eligible*24,sizeof(double));
 b.cauchy=alloc((size_t)b.eligible*24,sizeof(double));b.force=alloc((size_t)b.eligible*30,sizeof(double));
 b.records=alloc(b.eligible,sizeof(struct record));
 memset(b.records,0,(size_t)b.eligible*sizeof(struct record));
 if(mode==1&&a->calcul_fn==1)b.before=alloc((size_t)b.eligible*30,sizeof(double));
 co=alloc((size_t)b.eligible*30,sizeof(double));u=alloc((size_t)b.eligible*30,sizeof(double));
 valid=alloc(b.eligible,sizeof(int));
 p=0;
 for(e=0;e<b.bulk;++e)if(element_guard(a,e))b.ids[p++]=e+1;
 if(p!=b.eligible)fail("candidate count changed before packing");
 #pragma omp parallel for schedule(static) num_threads(8)
 for(p=0;p<b.eligible;++p)valid[p]=pack(a,b.ids[p]-1,p,co,u);
 b.invalid=0;
 for(p=0;p<b.eligible;++p)b.invalid+=!valid[p];
 if(b.invalid) {
  p=0;
  for(e=0;e<b.eligible;++e)if(valid[e]) {
   if(p!=e) {
    b.ids[p]=b.ids[e];b.nlgeom[p]=b.nlgeom[e];
    memcpy(co+(size_t)p*30,co+(size_t)e*30,30*sizeof(double));
    memcpy(u+(size_t)p*30,u+(size_t)e*30,30*sizeof(double));
    memcpy(b.young+(size_t)p*4,b.young+(size_t)e*4,4*sizeof(double));
    memcpy(b.poisson+(size_t)p*4,b.poisson+(size_t)e*4,4*sizeof(double));
    memcpy(b.nodes+(size_t)p*10,b.nodes+(size_t)e*10,10*sizeof(int));
   }
   ++p;
  }
 }else p=b.eligible;
 for(e=0;e<p;++e){b.map[b.ids[e]-1]=e;b.status[e]=-999;}
 b.count=p;
 if(p) {
  gpu_start=seconds();
  {CCX_PROFILE_SCOPE("gpu_element_results");
   result=bridge(p,co,u,b.young,b.poisson,b.nlgeom,b.strain,b.pk2,b.cauchy,b.force,b.status,b.download_mask);}
  b.gpu_seconds=seconds()-gpu_start;
  if(result)fail("GPU fields failed; stop before reusing shared CUDA context");
  /* The GPU checks all fields and forces before returning status zero. */
 }
 if(n&&p&&capture_batches<2) {
  ++capture_batches;b.ncapture=p<CAP?p:CAP;
  for(e=0;e<b.ncapture;++e) {
   struct capture *c=&b.capture[e];
   memcpy(c->co,co+(size_t)e*30,sizeof(c->co));memcpy(c->u,u+(size_t)e*30,sizeof(c->u));
   memcpy(c->young,b.young+(size_t)e*4,sizeof(c->young));
   memcpy(c->poisson,b.poisson+(size_t)e*4,sizeof(c->poisson));
   memcpy(c->gpu,b.strain+(size_t)e*24,24*sizeof(double));
   memcpy(c->gpu+24,b.pk2+(size_t)e*24,24*sizeof(double));
   memcpy(c->gpu+48,b.cauchy+(size_t)e*24,24*sizeof(double));
   memcpy(c->gpu+72,b.force+(size_t)e*30,30*sizeof(double));
  }
 }
 b.prepare_seconds=seconds()-start;
}
int ccx_results_mode_(const int *element) {
 int p;if(!b.active||!b.map||*element<=0||*element>b.a.ne)return 0;
 p=b.map[*element-1];if(p<0||p>=b.count||b.status[p])return 0;return b.mode;
}
static int lookup(const int *element,int mode) {
 if(ccx_results_mode_(element)!=mode)fail("stale results lookup");
 if(mode==1&&b.download_mask!=15)fail("Verification requires every GPU result field");
 return b.map[*element-1];
}
static void compare(struct record *r,int field,double cpu,double gpu) {
 double d=fabs(cpu-gpu);
 if(!isfinite(cpu)||!isfinite(d)){r->bad=1;return;}
 if(d>r->absolute[field])r->absolute[field]=d;
 if(fabs(cpu)>r->peak[field])r->peak[field]=fabs(cpu);
}
void ccx_results_begin_(const int *element,const double *fn) {
 int p=lookup(element,1),j,k;struct record *r=&b.records[p];
 if(r->begun)fail("duplicate results begin");
 r->begun=1;
 if(b.a.calcul_fn==1)for(j=0;j<10;++j)for(k=0;k<3;++k) {
  int v=j*3+k;double x=fn[(size_t)b.nodes[(size_t)p*10+j]*4+k+1];
  b.before[(size_t)p*30+v]=x;if(!isfinite(x))r->bad=1;
  if(fabs(x)>r->ambient)r->ambient=fabs(x);
  if(p<b.ncapture)b.capture[p].before[v]=x;
 }
}
void ccx_results_apply_(const int *element,double *fn) {
 int p=lookup(element,2),e=*element-1,j,k;struct record *r=&b.records[p];
 if(r->consumed)fail("duplicate results apply");
 if((b.download_mask&needed_download_mask(&b.a))!=needed_download_mask(&b.a))
  fail("Results apply would read an undownloaded field");
 for(j=0;j<4;++j) {
  size_t ip=(size_t)e*b.a.mi0+j,packed=(size_t)p*24+j*6;
  b.a.xstiff[ip*27]=b.young[(size_t)p*4+j];b.a.xstiff[ip*27+1]=b.poisson[(size_t)p*4+j];
  for(k=0;k<6;++k) {
   b.a.stx[ip*6+k]=b.a.calcul_cauchy==1?b.cauchy[packed+k]:b.pk2[packed+k];
   if(b.a.iout>0){b.a.eme[ip*6+k]=b.strain[packed+k];b.a.eei[ip*6+k]=b.strain[packed+k];}
  }
 }
 if(b.a.calcul_fn==1)for(j=0;j<10;++j)for(k=0;k<3;++k) {
  size_t index=(size_t)b.nodes[(size_t)p*10+j]*4+k+1;
  fn[index]=fn[index]+b.force[(size_t)p*30+j*3+k];
 }
 r->consumed=1;
}
void ccx_results_verify_ip_(const int *element,const int *ip,const double *strain,const double *pk2,const double *stiff) {
 int p=lookup(element,1),j=*ip-1,k;struct record *r=&b.records[p];size_t off;
 if(j<0||j>=4||!r->begun||(r->ipmask&(1<<j)))fail("invalid results IP oracle");
 off=(size_t)p*24+j*6;
 for(k=0;k<6;++k) {
  compare(r,STRAIN,strain[k],b.strain[off+k]);compare(r,PK2,pk2[k],b.pk2[off+k]);
  if(p<b.ncapture){b.capture[p].cpu[j*6+k]=strain[k];b.capture[p].cpu[24+j*6+k]=pk2[k];}
 }
 compare(r,TANGENT,stiff[0],b.young[(size_t)p*4+j]);
 compare(r,TANGENT,stiff[1],b.poisson[(size_t)p*4+j]);
 if(stiff[0]!=b.young[(size_t)p*4+j]||stiff[1]!=b.poisson[(size_t)p*4+j])r->bad=1;
 r->ipmask|=1<<j;
}
void ccx_results_verify_cauchy_(const int *element,const int *ip,const double *stress) {
 int p=lookup(element,1),j=*ip-1,k;struct record *r=&b.records[p];
 if(j<0||j>=4||!r->begun||(r->cauchymask&(1<<j)))fail("invalid Cauchy oracle");
 for(k=0;k<6;++k) {
  compare(r,CAUCHY,stress[k],b.cauchy[(size_t)p*24+j*6+k]);
  if(p<b.ncapture)b.capture[p].cpu[48+j*6+k]=stress[k];
 }
 r->cauchymask|=1<<j;
}
void ccx_results_verify_force_(const int *element,const double *fn) {
 int p=lookup(element,1),j,k;struct record *r=&b.records[p];
 if(!r->begun||r->consumed)fail("invalid force oracle sequence");
 if(b.a.calcul_fn==1) {
  for(j=0;j<10;++j)for(k=0;k<3;++k) {
   int v=j*3+k;double after=fn[(size_t)b.nodes[(size_t)p*10+j]*4+k+1];
   double local=after-b.before[(size_t)p*30+v];
   compare(r,FORCE,local,b.force[(size_t)p*30+v]);if(!isfinite(after))r->bad=1;
   if(fabs(after)>r->ambient)r->ambient=fabs(after);
   if(p<b.ncapture){b.capture[p].after[v]=after;b.capture[p].cpu[72+v]=local;}
  }
  r->force_valid=1;
 }
 r->consumed=1;
}
static void capture_write(HANDLE file,const void *data,DWORD size) {
 DWORD written=0;if(!WriteFile(file,data,size,&written,NULL)||written!=size)fail("capture write failed");
}
static void write_captures(void) {
 wchar_t path[32768];int e;
 for(e=0;e<b.ncapture;++e) {
  HANDLE file;struct capture *c=&b.capture[e];struct record *r=&b.records[e];
  uint32_t h[8]={(uint32_t)call_count,(uint32_t)b.ids[e],(uint32_t)b.nlgeom[e],
   (uint32_t)b.status[e],(uint32_t)r->ipmask,(uint32_t)r->cauchymask,(uint32_t)r->force_valid,(uint32_t)b.mode};
  swprintf(path,32768,L"%ls\\results_%06lu_element_%09d.bin",b.capture_dir,call_count,b.ids[e]);
  file=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
  if(file==INVALID_HANDLE_VALUE)fail("cannot exclusively create results capture");
  capture_write(file,"CCRSV001",8);capture_write(file,h,sizeof(h));
  capture_write(file,c->co,sizeof(c->co));capture_write(file,c->u,sizeof(c->u));
  capture_write(file,c->young,sizeof(c->young));capture_write(file,c->poisson,sizeof(c->poisson));
  capture_write(file,c->gpu,sizeof(c->gpu));capture_write(file,c->cpu,sizeof(c->cpu));
  capture_write(file,c->before,sizeof(c->before));capture_write(file,c->after,sizeof(c->after));
  if(!CloseHandle(file))fail("capture close failed");
 }
}
void ccx_results_complete(void) {
 int e,k,good=0,consumed=0,failed=0,missing=0,verified=0,force_direct_verified=0,force_roundoff_limited=0;
 double maxabs[NFIELDS]={0},maxrel[NFIELDS]={0},maxallow=0.;
 if(!b.active)return;
 for(e=0;e<b.count;++e) {
  struct record *r=&b.records[e];if(b.status[e])continue;++good;
  consumed+=r->consumed;missing+=!r->consumed;
  if(b.mode==1&&r->consumed) {
   ++verified;
   if(r->ipmask!=15||(b.a.calcul_cauchy==1&&r->cauchymask!=15)||
      (b.a.calcul_fn==1&&!r->force_valid))r->bad=1;
   for(k=0;k<NFIELDS;++k) {
    double allow=k==FORCE?64.*DBL_EPSILON*r->ambient:0.;
    double relative=r->peak[k]>0.?r->absolute[k]/r->peak[k]:(r->absolute[k]==0.?0.:HUGE_VAL);
    if(r->absolute[k]>tolerance*r->peak[k]+allow)r->bad=1;
    if(r->absolute[k]>maxabs[k])maxabs[k]=r->absolute[k];
    if(relative>maxrel[k])maxrel[k]=relative;
    if(allow>maxallow)maxallow=allow;
   }
   if(!r->bad&&b.a.calcul_fn==1&&r->force_valid) {
    if(r->absolute[FORCE]<=tolerance*r->peak[FORCE])++force_direct_verified;
    else if(r->absolute[FORCE]<=tolerance*r->peak[FORCE]+64.*DBL_EPSILON*r->ambient)++force_roundoff_limited;
   }
   if(r->bad&&failed<8) {
    fprintf(stderr,"[CCX-results-GPU] mismatch element=%d ipmask=%d cauchymask=%d ambient=%.17g",
     b.ids[e],r->ipmask,r->cauchymask,r->ambient);
    for(k=0;k<NFIELDS;++k)fprintf(stderr," %s_abs=%.17g %s_peak=%.17g",names[k],r->absolute[k],names[k],r->peak[k]);
    fprintf(stderr,"\n");
   }
   failed+=r->bad;
  }
 }
 write_captures();
 fprintf(stderr,"[CCX-results-GPU] call=%lu mode=%s bulk=%d eligible=%d packed=%d "
  "gpu_ok=%d fallback_input=%d fallback_kernel=%d consumed=%d verified=%d "
  "failed=%d missing=%d iout=%d fn=%d cauchy=%d qa=%d tolerance=%.3g "
  "force_roundoff_allowance_max=%.17g prepare_seconds=%.6f gpu_seconds=%.6f capture=%d download_mask=%d",
  call_count,b.mode==1?"verify":"on",b.bulk,b.eligible,b.count,good,b.invalid,
  b.count-good,consumed,verified,failed,missing,b.a.iout,b.a.calcul_fn,b.a.calcul_cauchy,
  b.a.calcul_qa,tolerance,maxallow,b.prepare_seconds,b.gpu_seconds,b.ncapture,b.download_mask);
 for(k=0;k<NFIELDS;++k)fprintf(stderr," %s_max_abs=%.17g %s_max_abs_over_peak=%.17g",
  names[k],maxabs[k],names[k],maxrel[k]);
 fprintf(stderr," force_direct_verified=%d force_roundoff_limited=%d\n",force_direct_verified,force_roundoff_limited);
 fflush(stderr);release();
 if(failed||missing)fail("results field/force verification or coverage failed");
}
