/* Opt-in FP64 C3D10 volume Ke. All CUDA work precedes assembly workers. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "ccx_element_host.h"
#include "source/ccx_phase_profile.h"
typedef char require_int32[(sizeof(int)==4)?1:-1];
typedef char require_fp64[(sizeof(double)==8)?1:-1];
typedef int (__cdecl *ke_fn)(int,const double*,const double*,const double*,
 const double*,const double*,const int*,double*,int*);
enum { KE=465, CAP=4 };
static const double tolerance=1.e-11;
static HMODULE module;
static ke_fn bridge;
static unsigned long call_count,capture_batches;
struct record { double absolute,relative,peak; int consumed,bad; };
struct capture {
 int element,nlgeom,status,cpu_valid;
 double co[30],u[30],stress[24],young[4],poisson[4],gpu[KE],cpu[KE];
};
static struct {
 int mode,ne,count,bulk,active,eligible,invalid,global_ready;
 int *map,*ids,*status,*nlgeom;
 double *values;
 struct record *records;
 struct capture capture[CAP];
 int ncapture;
 wchar_t capture_dir[32768];
 double prepare_seconds,gpu_seconds;
} b;
static void fail(const char *message) {
 fprintf(stderr,"[CCX-elements] FATAL %s (Windows error %lu)\n",
  message,(unsigned long)GetLastError()); fflush(stderr); ExitProcess(222);
}
static double seconds(void) {
 LARGE_INTEGER t,f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
 return (double)t.QuadPart/(double)f.QuadPart;
}
static int absolute_path(const wchar_t *p) {
 return (p[0] && p[1]==L':' && (p[2]==L'\\' || p[2]==L'/')) ||
  (p[0]==L'\\' && p[1]==L'\\');
}
#include "host_scratch_pool.h"
#ifndef _OPENMP
#error OpenMP is required for parallel element packing
#endif
static void load_bridge(void) {
 wchar_t path[32768]; DWORD n;
 if(bridge) return;
 n=GetEnvironmentVariableW(L"CCX_ELEMENT_BRIDGE",path,32768);
 if(!n || n>=32768 || !absolute_path(path))
  fail("CCX_ELEMENT_BRIDGE must name an absolute existing DLL");
 module=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
 if(!module) fail("cannot load CCX_ELEMENT_BRIDGE");
 bridge=(ke_fn)GetProcAddress(module,"ccx_elements_ke_v1");
 if(!bridge) fail("DLL does not export ccx_elements_ke_v1");
 fprintf(stderr,"[CCX-elements] loaded FP64 C3D10 volume-Ke ABI v1\n");
 fflush(stderr);
}
static int read_mode(void) {
 const char *s=getenv("CCX_GPU_ELEMENTS");
 if(!s || !*s || !strcmp(s,"off")) return 0;
 if(!strcmp(s,"verify")) return 1;
 if(!strcmp(s,"on")) return 2;
 fail("CCX_GPU_ELEMENTS must be off, verify, or on"); return 0;
}
static void release(void) {
 memset(&b,0,sizeof(b));scratch_cursor=0;
}
static int global_guard(const struct ccx_element_inputs *a) {
 return a->nmethod==1 && a->stiffness==1 && a->mass0==0 && a->mass1==0 &&
  a->buckling==0 && a->coriolis==0 && a->mortartrafo==0 &&
  a->ithermal>=0 && a->ithermal<=1 && a->iprestr==0 && a->iexpl<=1 &&
  a->mi0>=4 && a->mi1==3 && a->mi2==1;
}
static int element_guard(const struct ccx_element_inputs *a,int e) {
 int m;
 if(a->ipkon[e]<0 || memcmp(a->lakon+(size_t)e*8,"C3D10   ",8)) return 0;
 m=a->ielmat[(size_t)e*a->mi2]-1;
 if(m<0 || a->nelcon[2*m]!=2) return 0;
 if(a->norien && (!a->ielorien || a->ielorien[(size_t)e*a->mi2])) return 0;
 return 1;
}
static int pack(const struct ccx_element_inputs *a,int e,int p,
 double *co,double *u,double *stress,double *young,double *poisson) {
 int j,k,node,nl=(a->iperturb0==1 || a->iperturb1==1);
 for(j=0;j<10;++j) {
  node=a->kon[a->ipkon[e]+j]-1;
  if(node<0 || node>=a->nk) return 0;
  for(k=0;k<3;++k) {
   double x=a->co[(size_t)node*3+k];
   double v=nl?a->vold[(size_t)node*(a->mi1+1)+k+1]:0.;
   if(!isfinite(x) || !isfinite(v)) return 0;
   co[(size_t)p*30+j*3+k]=x;u[(size_t)p*30+j*3+k]=v;
  }
 }
 for(j=0;j<4;++j) {
  size_t ip=(size_t)e*a->mi0+j;
  double E=a->xstiff[ip*27],nu=a->xstiff[ip*27+1];
  if(!isfinite(E) || !isfinite(nu) || E<=0. || nu<=-1. || nu>=.5) return 0;
  young[(size_t)p*4+j]=E;poisson[(size_t)p*4+j]=nu;
  for(k=0;k<6;++k) {
   double v=nl?a->sti[ip*6+k]:0.;
   if(!isfinite(v)) return 0;
   stress[(size_t)p*24+j*6+k]=v;
  }
 }
 b.nlgeom[p]=nl;return 1;
}
#include "global_assembly_host.h"
#include "bulk_capture.h"
int ccx_element_global_active(void){return b.active&&b.global_ready;}
int ccx_element_global_mode_(void){return ccx_element_global_active();}
void ccx_element_prepare(const struct ccx_element_inputs *a) {
 double *co,*u,*stress,*young,*poisson,start,gpu_start;
 int e,p,result,mode,*valid;DWORD n;
 if(b.active) fail("nested element assembly is unsupported");
 mode=read_mode();if(!mode)return;
 release();b.mode=mode;b.active=1;b.ne=a->ne;++call_count;start=seconds();
 if(!global_guard(a)) {
  fprintf(stderr,"[CCX-elements] assembly=%lu mode=%s fallback=global_guard "
   "nmethod=%d stiffness=%d mass=%d,%d buckling=%d coriolis=%d "
   "mortartrafo=%d thermal=%d iprestr=%d iexpl=%d mi=%d,%d,%d\n",
   call_count,mode==1?"verify":"on",a->nmethod,a->stiffness,a->mass0,a->mass1,
   a->buckling,a->coriolis,a->mortartrafo,a->ithermal,a->iprestr,a->iexpl,
   a->mi0,a->mi1,a->mi2);return;
 }
 b.bulk=a->ne0<a->ne?a->ne0:a->ne;
 if(b.bulk<0 || a->ne<0)fail("negative element count");
 b.map=alloc((size_t)a->ne,sizeof(int));
 for(e=0;e<a->ne;++e)b.map[e]=-1;
 for(e=0;e<b.bulk;++e)if(element_guard(a,e))++b.eligible;
 if(!b.eligible)return;
 load_bridge();
 b.ids=alloc(b.eligible,sizeof(int));b.status=alloc(b.eligible,sizeof(int));
 b.nlgeom=alloc(b.eligible,sizeof(int));
 b.records=alloc(b.eligible,sizeof(struct record));
 memset(b.records,0,(size_t)b.eligible*sizeof(struct record));
 co=alloc((size_t)b.eligible*30,sizeof(double));
 u=alloc((size_t)b.eligible*30,sizeof(double));
 stress=alloc((size_t)b.eligible*24,sizeof(double));
 young=alloc((size_t)b.eligible*4,sizeof(double));
 poisson=alloc((size_t)b.eligible*4,sizeof(double));
 /* Fix the original element order before independent slot writes. */
 valid=alloc(b.eligible,sizeof(int));
 p=0;
 for(e=0;e<b.bulk;++e)if(element_guard(a,e))b.ids[p++]=e+1;
 if(p!=b.eligible)fail("candidate count changed before packing");
 #pragma omp parallel for schedule(static) num_threads(8)
 for(p=0;p<b.eligible;++p)
  valid[p]=pack(a,b.ids[p]-1,p,co,u,stress,young,poisson);
 b.invalid=0;
 for(p=0;p<b.eligible;++p)b.invalid+=!valid[p];
 if(b.invalid) {
  p=0;
  for(e=0;e<b.eligible;++e)if(valid[e]) {
   if(p!=e) {
    b.ids[p]=b.ids[e];b.nlgeom[p]=b.nlgeom[e];
    memcpy(co+(size_t)p*30,co+(size_t)e*30,30*sizeof(double));
    memcpy(u+(size_t)p*30,u+(size_t)e*30,30*sizeof(double));
    memcpy(stress+(size_t)p*24,stress+(size_t)e*24,24*sizeof(double));
    memcpy(young+(size_t)p*4,young+(size_t)e*4,4*sizeof(double));
    memcpy(poisson+(size_t)p*4,poisson+(size_t)e*4,4*sizeof(double));
   }
   ++p;
  }
 }else p=b.eligible;
 for(e=0;e<p;++e){b.map[b.ids[e]-1]=e;b.status[e]=-999;}
 b.count=p;
 if(p) {
  gpu_start=seconds();
  b.global_ready=try_global_assembly(a,co,u,stress,young,poisson);
  if(!b.global_ready){
   b.values=alloc((size_t)b.eligible*KE,sizeof(double));
   {CCX_PROFILE_SCOPE("gpu_element_ke");
    result=bridge(p,co,u,stress,young,poisson,b.nlgeom,b.values,b.status);}
   if(result)fail("GPU batch failed; stop before using shared CUDA context");
  }
  b.gpu_seconds=seconds()-gpu_start;
  /* The GPU checks every output for finiteness before status zero is returned. */
 }
 ccx_bulk_capture(a,co,u,stress,young,poisson);
 n=GetEnvironmentVariableW(L"CCX_ELEMENT_CAPTURE_DIR",b.capture_dir,32768);
 if(n>=32700 || (n && !absolute_path(b.capture_dir)))
  fail("CCX_ELEMENT_CAPTURE_DIR must be a short absolute directory path");
 if(n && p && capture_batches<2) {
  ++capture_batches;b.ncapture=p<CAP?p:CAP;
  for(e=0;e<b.ncapture;++e) {
   struct capture *c=&b.capture[e];
   c->element=b.ids[e];c->nlgeom=b.nlgeom[e];c->status=b.status[e];
   memcpy(c->co,co+(size_t)e*30,sizeof(c->co));
   memcpy(c->u,u+(size_t)e*30,sizeof(c->u));
   memcpy(c->stress,stress+(size_t)e*24,sizeof(c->stress));
   memcpy(c->young,young+(size_t)e*4,sizeof(c->young));
   memcpy(c->poisson,poisson+(size_t)e*4,sizeof(c->poisson));
   memcpy(c->gpu,b.values+(size_t)e*KE,sizeof(c->gpu));
  }
 }
 b.prepare_seconds=seconds()-start;
}
int ccx_element_ke_mode_(const int *element) {
 int p;
 if(!b.active || !b.map || *element<=0 || *element>b.ne)return 0;
 p=b.map[*element-1];
 if(p<0 || p>=b.count || b.status[p])return 0;
 return b.mode;
}
void ccx_element_ke_finish_(const int *element,double *s,const int *mode) {
 int p,i,j,k=0;double absolute=0.,peak=0.;
 struct record *r;const double *gpu;
 if(!*mode)return;
 if(*mode!=ccx_element_ke_mode_(element))fail("stale element batch lookup");
 p=b.map[*element-1];r=&b.records[p];
 if(r->consumed)fail("element volume stiffness consumed twice");
 if(b.global_ready){r->consumed=1;return;}
 gpu=b.values+(size_t)p*KE;
 for(j=0;j<30;++j)for(i=0;i<=j;++i,++k) {
  size_t index=(size_t)j*60+i;
  if(*mode==1) {
   double cpu=s[index],difference=fabs(cpu-gpu[k]);
   if(!isfinite(cpu) || !isfinite(difference))r->bad=1;
   if(difference>absolute)absolute=difference;
   if(fabs(cpu)>peak)peak=fabs(cpu);
   if(p<b.ncapture)b.capture[p].cpu[k]=cpu;
  }else s[index]=gpu[k];
 }
 r->consumed=1;
 if(*mode==1) {
  r->absolute=absolute;r->peak=peak;
  r->relative=peak>0.?absolute/peak:(absolute==0.?0.:HUGE_VAL);
  if(r->relative>tolerance)r->bad=1;
  if(p<b.ncapture)b.capture[p].cpu_valid=1;
 }
}
static void capture_write(HANDLE file,const void *data,DWORD size) {
 DWORD written=0;
 if(!WriteFile(file,data,size,&written,NULL) || written!=size)
  fail("element capture write failed");
}
static void write_captures(void) {
 wchar_t path[32768];int e;
 for(e=0;e<b.ncapture;++e) {
  struct capture *c=&b.capture[e];HANDLE file;
  uint32_t header[5]={(uint32_t)call_count,(uint32_t)c->element,
   (uint32_t)c->nlgeom,(uint32_t)c->status,(uint32_t)c->cpu_valid};
  swprintf(path,32768,L"%ls\\ke_%06lu_element_%09d.bin",
   b.capture_dir,call_count,c->element);
  file=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
  if(file==INVALID_HANDLE_VALUE)fail("cannot exclusively create element capture");
  capture_write(file,"CCKEV001",8);capture_write(file,header,sizeof(header));
  capture_write(file,c->co,sizeof(c->co));capture_write(file,c->u,sizeof(c->u));
  capture_write(file,c->stress,sizeof(c->stress));
  capture_write(file,c->young,sizeof(c->young));
  capture_write(file,c->poisson,sizeof(c->poisson));
  capture_write(file,c->gpu,sizeof(c->gpu));capture_write(file,c->cpu,sizeof(c->cpu));
  if(!CloseHandle(file))fail("element capture close failed");
 }
}
void ccx_element_complete(void) {
 int e,good=0,consumed=0,failed=0,missing=0,worst=0;
 double absolute=0.,relative=0.;
 if(!b.active)return;
 for(e=0;e<b.count;++e) {
  struct record *r=&b.records[e];if(b.status[e])continue;
  ++good;consumed+=r->consumed;missing+=!r->consumed;failed+=r->bad;
  if(r->absolute>absolute)absolute=r->absolute;
  if(r->relative>relative){relative=r->relative;worst=b.ids[e];}
 }
 write_captures();
 fprintf(stderr,"[CCX-elements] assembly=%lu mode=%s bulk=%d eligible=%d "
  "packed=%d gpu_ok=%d fallback_input=%d fallback_kernel=%d "
  "consumed=%d verified=%d failed=%d missing=%d max_abs=%.17g "
  "max_abs_over_element_peak=%.17g tolerance=%.3g worst_element=%d "
  "prepare_seconds=%.6f gpu_seconds=%.6f capture=%d\n",
  call_count,b.mode==1?"verify":"on",b.bulk,b.eligible,b.count,good,b.invalid,
  b.count-good,consumed,b.mode==1?consumed:0,failed,missing,absolute,relative,
  tolerance,worst,b.prepare_seconds,b.gpu_seconds,b.ncapture);
 fflush(stderr);release_global_device_if_unused();release();
 if(failed || missing)fail("element stiffness verification or coverage failed");
}
