#include "contact_parallel.h"
#include "contact_parallel.hpp"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <omp.h>
using ccxcontact::I;
extern "C" {
void dsort_(double*,I*,I*,I*);
void slavintpoints_(I*,I*,I*,I*,char*,double*,I*,I*,double*,double*,
 double*,double*,double*,double*,double*,double*,I*,I*,I*,I*,I*,I*,I*,I*,I*,double*,I*,I*,I*,size_t);
void slavintpointsws_(I*,I*,I*,I*,char*,double*,I*,I*,double*,double*,
 double*,double*,double*,double*,double*,double*,I*,I*,I*,I*,I*,I*,I*,I*,I*,double*,I*,I*,I*,I*,I*,size_t);
}
namespace ccxcontact {
static void need(bool b,const char *s){if(!b)throw std::runtime_error(s);}
static double now(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
struct Group {I tie,ntri;std::vector<I> faces,nx,ny,nz;std::vector<double> xo,yo,zo,x,y,z;};
Output integrate(View s,I cap,I requested,uint64_t budget){
 need(s.ntie>0&&s.ncont>0&&s.mi[1]>=3&&requested>=1&&requested<=32,"invalid_dimensions");
 Output out;double begin=now();std::vector<Group> groups;I maxtri=0;
 for(I i=0;i<s.ntie;i++)if(s.tieset[243LL*i+80]=='C'){
  Group g;g.tie=i+1;g.ntri=s.itietri[2*i+1]-s.itietri[2*i]+1;I offset=s.itietri[2*i]-1;
  need(g.ntri>0&&offset>=0&&offset+g.ntri<=s.ncont,"triangle_bounds");maxtri=std::max(maxtri,g.ntri);
  g.xo.resize(g.ntri);g.yo.resize(g.ntri);g.zo.resize(g.ntri);g.nx.resize(g.ntri);g.ny.resize(g.ntri);g.nz.resize(g.ntri);
  for(I k=0;k<g.ntri;k++){g.xo[k]=s.cg[3LL*(offset+k)];g.yo[k]=s.cg[3LL*(offset+k)+1];g.zo[k]=s.cg[3LL*(offset+k)+2];g.nx[k]=g.ny[k]=g.nz[k]=k+1;}
  g.x=g.xo;g.y=g.yo;g.z=g.zo;I flag=2;dsort_(g.x.data(),g.nx.data(),&g.ntri,&flag);dsort_(g.y.data(),g.ny.data(),&g.ntri,&flag);dsort_(g.z.data(),g.nz.data(),&g.ntri,&flag);
  I first=s.itiefac[2*i],count=s.itiefac[2*i+1]-first+1;need(first>=1&&count>=0,"face_bounds");I take=(cap>0?std::min(cap,count):count);
  for(I j=0;j<take;j++){
   I face=first+(take==1?0:(I)((int64_t)j*(count-1)/(take-1)));
   I element=s.islavsurf[2LL*(face-1)]/10;
   // The legacy early return does not write the trailing surface offset.
   // Decline instead of silently changing that exceptional side effect.
   need(element>=1&&s.ipkon[element-1]>=0,"inactive_slave_face");
   g.faces.push_back(face);
  }
  groups.push_back(std::move(g));
 }
 need(maxtri>0,"no_active_ties");out.sort_seconds=now()-begin;
 uint64_t capacity=198ULL*maxtri,bytes_per_worker=capacity*8+36ULL*s.ncont;
 need(bytes_per_worker<=budget&&capacity<=SIZE_MAX/8,"scratch_budget");
 I threads=(I)std::min<uint64_t>(requested,budget/bytes_per_worker);need(threads>=1,"thread_budget");
 const char *setting=std::getenv("CCX_CPU_FACE_WORK");
 bool recycle=!setting||std::strcmp(setting,"0");
 need(s.ncont<=INT_MAX/3 && s.ntie<INT_MAX,"worker_bounds");
 std::vector<double*> scratch(threads,nullptr);
 // One slab per team, partitioned into distinct edge and visited tables.
 // These are stack-like arrays: only prefixes below the per-face counters
 // are read, and the Fortran routine resets both counters on every call.
 struct Tables{I*data=nullptr; ~Tables(){std::free(data);}} temp;
 if(recycle)temp.data=(I*)std::malloc((size_t)threads*9*s.ncont*sizeof(I));
 recycle=temp.data!=nullptr;
 fprintf(stderr,"[CCX-CPU-faces] reuse=%d workers=%d table_bytes=%llu faces_covered_by_team=1\n",int(recycle),threads,(unsigned long long)(36ULL*threads*s.ncont));
 for(I i=0;i<threads;i++){scratch[i]=(double*)std::malloc(capacity*8);if(!scratch[i]){for(auto p:scratch)std::free(p);throw std::runtime_error("scratch_allocation");}}
 out.actual_threads=threads;out.scratch_reserved=threads*bytes_per_worker;
 try {
  for(auto &g:groups){
   size_t base=out.faces.size();out.faces.resize(base+g.faces.size());int failed=0;
   #pragma omp parallel for num_threads(threads) schedule(dynamic,1) reduction(|:failed)
   for(size_t j=0;j<g.faces.size();j++){
    try {
     I face=g.faces[j],local[4]={s.islavsurf[2LL*(face-1)],0,0,0},l=1,count=0;
     I private_tie=g.tie,private_ntri=g.ntri,private_ntie=s.ntie,private_ncont=s.ncont;
     I private_mi[3]={s.mi[0],s.mi[1],s.mi[2]};
     double *p=scratch[omp_get_thread_num()];
     if(recycle) {
       I *base=temp.data+(size_t)omp_get_thread_num()*9*s.ncont;
     slavintpointsws_(&private_ntie,s.itietri,s.ipkon,s.kon,s.lakon,s.straight,&count,s.koncont,s.co,s.vold,g.xo.data(),g.yo.data(),g.zo.data(),g.x.data(),g.y.data(),g.z.data(),g.nx.data(),g.ny.data(),g.nz.data(),local,s.imastop,private_mi,&private_ncont,s.ipe,s.ime,p,&private_tie,&l,&private_ntri,base,base+6ULL*s.ncont,8);
     }else      slavintpoints_(&private_ntie,s.itietri,s.ipkon,s.kon,s.lakon,s.straight,&count,s.koncont,s.co,s.vold,g.xo.data(),g.yo.data(),g.zo.data(),g.x.data(),g.y.data(),g.z.data(),g.nx.data(),g.ny.data(),g.nz.data(),local,s.imastop,private_mi,&private_ncont,s.ipe,s.ime,p,&private_tie,&l,&private_ntri,8);
     if(count<0||3ULL*count>capacity||local[1]!=0||local[3]!=count){failed=1;continue;}
     auto &f=out.faces[base+j];f.tie=g.tie;f.face=face;f.count=count;f.points.assign(p,p+3LL*count);
    }catch(...){failed=1;}
   }
   need(!failed,"parallel_face_failed");
  }
 }catch(...){for(auto p:scratch)std::free(p);throw;}
 for(auto p:scratch)std::free(p);
 uint64_t total=0;for(auto &face:out.faces){
  I ntri=s.itietri[2LL*(face.tie-1)+1]-s.itietri[2LL*(face.tie-1)]+1;
  out.final_legacy_capacity=3ULL*(total+66ULL*ntri);total+=face.count;
 }
 need(total<=INT32_MAX&&3*total<=out.final_legacy_capacity,"final_count_bound");
 // Each face writes once into the final contiguous storage after all workers join.
 out.seconds=now()-begin;return out;
}
}
extern "C" void ccx_note_contact_storage(double *p,size_t bytes);
extern "C" void *u_free(void *ptr,const char *file,int line,const char *name);
extern "C" int ccx_contact_parallel_integrate(I ntie,I ncont,I *mi,char *tieset,
 I *itietri,I *itiefac,I *ipkon,I *kon,char *lakon,I *koncont,double *co,
 double *vold,double *cg,double *straight,I *islavsurf,I *imastop,I *ipe,
 I *ime,I *nintpoint,double **pslavsurf){
 const char *mode=std::getenv("CCX_CONTACT_PARALLEL");if(!mode||strcmp(mode,"1"))return 0;
 if(*nintpoint!=0||omp_in_parallel())return 0;
 // In 2.24 inactive ties propagate slave offsets. Use the sequential
 // implementation in this case, keeping its offset writes in tie order.
 for(I i=0;i<ntie;++i)if(tieset[243LL*i+80]=='-')return 0;
 try {
  auto started=std::chrono::steady_clock::now();int threads=omp_get_max_threads();
  if(const char *e=std::getenv("CCX_CONTACT_THREADS"))threads=std::stoi(e);
  uint64_t budget=8ULL*1024*1024*1024;
  if(const char *e=std::getenv("CCX_CONTACT_MAX_BYTES"))budget=std::stoull(e);
  if(budget>8ULL*1024*1024*1024)budget=8ULL*1024*1024*1024;
  ccxcontact::View view{ntie,ncont,mi,tieset,itietri,itiefac,ipkon,kon,lakon,koncont,co,vold,cg,straight,islavsurf,imastop,ipe,ime};
  auto result=ccxcontact::integrate(view,0,threads,budget);
  double *storage=(double*)std::malloc(result.final_legacy_capacity*8);
  if(!storage)throw std::runtime_error("final_allocation");
  size_t cursor=0;
  for(const auto &f:result.faces){
    if(!f.points.empty())std::memcpy(storage+cursor,f.points.data(),f.points.size()*sizeof(double));
    cursor+=f.points.size();
  }
  // Commit only after every face succeeded; all prior writes were private.
  I total=0;islavsurf[1]=0;
  for(auto &f:result.faces){islavsurf[2LL*(f.face-1)+1]=total;total+=f.count;islavsurf[2LL*f.face+1]=total;}
  ccx_note_contact_storage(storage,result.final_legacy_capacity*8);
  u_free(*pslavsurf,__FILE__,__LINE__,"pslavsurf");*pslavsurf=storage;*nintpoint=total;
  double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
  fprintf(stderr,"[CCX-contact-parallel] committed=1 faces=%llu points=%d threads=%d scratch_bound_bytes=%llu seconds=%.9f\n",(unsigned long long)result.faces.size(),total,result.actual_threads,(unsigned long long)result.scratch_reserved,seconds);fflush(stderr);return 1;
 }catch(const std::exception &e){fprintf(stderr,"[CCX-contact-parallel] fallback=%s\n",e.what());fflush(stderr);return 0;}
}
