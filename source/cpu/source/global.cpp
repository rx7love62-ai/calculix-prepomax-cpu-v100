/* A private FP64 two-level complement for slowly moving contact systems.
   A0 and PARDISO pt remain owned by the repeated-equation guard. We only
   borrow the current CSR and call back for A0^{-1}. No saved solutions. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <stdexcept>
#include <memory>
#include <numeric>
#include <string>
#include <omp.h>
namespace {
using namespace std;
using VI=vector<int>;using VD=vector<double>;
using Provider=void (__cdecl *)(void**,const int*,const int*,const int*,const int*,const int*,const double*,const int*,const int*,int*,const int*,int*,const int*,double*,double*,int*);
using Previous=int (__cdecl *)(double*,double*);
double now(){return .001*GetTickCount64();}
static double mx(const VD& x){
 double m=0;for(double v:x){if(!isfinite(v))throw runtime_error("nonfinite");m=max(m,abs(v));}return m;
}
template<class T>struct Span{const T* p;size_t n;
 const T* begin()const{return p;}const T* end()const{return p+n;}
 const T& operator[](size_t j)const{return p[j];}
};
struct Frame{
 int n;Span<int> row,col;Span<double> a;VD b;double norm;
// The checked 3x3 layout shares one column index among three rows.
// Preserve scalar summation order in each row (including the initial b).
void product(const VD& x,VD& r,const VD* rhs,const VD* diagonal)const{
 #pragma omp parallel for schedule(static)
 for(int i=0;i<n;i+=3){
  const int s=row[i]-1, w=row[i+1]-row[i];
  const double* a0=a.begin()+s;const double* a1=a0+w;const double* a2=a1+w;
  const int* c=col.begin()+s;
  double u=(rhs?(*rhs)[i]:0),v=(rhs?(*rhs)[i+1]:0),z=(rhs?(*rhs)[i+2]:0);
  if(rhs){
   for(int j=0;j<w;j++){
    const double xi=x[c[j]-1];u-=a0[j]*xi;v-=a1[j]*xi;z-=a2[j]*xi;
   }
  }else{
   for(int j=0;j<w;j++){
    const double xi=x[c[j]-1];u+=a0[j]*xi;v+=a1[j]*xi;z+=a2[j]*xi;
   }
  }
  if(diagonal){u*=(*diagonal)[i];v*=(*diagonal)[i+1];z*=(*diagonal)[i+2];}
  r[i]=u;r[i+1]=v;r[i+2]=z;
 }
}
void residual(const VD& x,VD& r)const{product(x,r,&b,nullptr);}

};
struct Native{
 Provider p;int n,ip[64]={};void*pt[64]={};VI row,col,perm;VD v,b,x;bool open=false;
 double elapsed[50]={};
 Native(Provider provider,int size):p(provider),n(size),perm(n),b(n),x(n){
  ip[0]=1;ip[1]=3;ip[9]=13;ip[17]=ip[18]=-1;ip[20]=1;ip[23]=1;
 }
 int raw(int phase){
  int one=1,zero=0,err=INT_MAX,mt=1;
  p(pt,&one,&one,&mt,&phase,&n,v.data(),row.data(),col.data(),perm.data(),&one,ip,&zero,b.data(),x.data(),&err);
  return err;
 }
 void call(int phase){
  if(phase==11)open=true;
  double t=now();int e=raw(phase);elapsed[phase]+=now()-t;
  if(e||((phase==22||phase==33)&&ip[13]))throw runtime_error("coarse_provider_or_pivot");
  if(phase==11){
   MEMORYSTATUSEX m{};m.dwLength=sizeof(m);
   if(ip[16]<=0||ip[15]<=0||!GlobalMemoryStatusEx(&m)||
     (uint64_t(ip[16])+ip[15])*1024+4096ULL*1048576>min(m.ullAvailPhys,m.ullAvailPageFile))throw runtime_error("coarse_capacity");
  }
 }
 ~Native(){if(open)raw(-1);}
};
#include "global_grid.hpp"
#include "global_krylov.hpp"
struct AnchorFailure{};
struct Projector:Grid{
 Previous inverse=nullptr;
 double ixTime=0.;int counter=0;double deadline=0;
 void apply(Frame& f,const VD& b,VD& x){
  if(now()>deadline)throw runtime_error("time_budget");
  counter++;
  // b already lies in the projected space. Correct any leakage together
  // with the new residual, using only one coarse solve per Krylov step.
  double tInv=now();if(inverse(const_cast<double*>(b.data()),x.data()))throw AnchorFailure{};ixTime+=now()-tInv;
  f.product(x,work,&b,nullptr);
  coarse(work,x,true);
 }
};
struct Mesh{
 vector<Map> nodes;VI parts;vector<float> quality;
 bool operator==(const Mesh& a)const{
  if(parts!=a.parts||quality!=a.quality||nodes.size()!=a.nodes.size())return false;
  for(size_t j=0;j<nodes.size();j++)if(nodes[j].mid!=a.nodes[j].mid||nodes[j].a!=a.nodes[j].a||nodes[j].b!=a.nodes[j].b)return false;
  return true;
 }
};
Mesh mesh;
// The cache lives for one solver process. Normal reset/rejection calls
// Native::~Native and phase -1 while the provider is live. Never enter
// MKL from the CRT detach callback with the loader lock held.
struct ProcessCache {
 unique_ptr<Projector> value;
 ~ProcessCache() noexcept { if(value && value->g)value->g->open=false; }
};
ProcessCache owner;
auto& state=owner.value;
int root(VI& f,int i){
 while(f[i]!=i){f[i]=f[f[i]];i=f[i];}return i;
}
Mesh make_map(int nk,int ne,int n,const int*ip,const int*kon,const char*type,const int*act,const double*xyz){
 if(nk<1||ne<1||n<3||n%3||n>4000000||nk>1800000||ne>5000000||!ip||!kon||!type||!act||!xyz)
  throw runtime_error("layout");
 VI idx(nk,-1),parent(nk),location(n/3,-1),kind(nk,-1),left(nk,-1),right(nk,-1);
 iota(parent.begin(),parent.end(),0);vector<float> quality(nk,1);
 for(int i=0;i<nk;i++){
  const int *a=act+4ULL*i;
  if(a[1]<=0&&a[2]<=0&&a[3]<=0)continue;
  if(a[1]<1||a[1]>n-2||(a[1]-1)%3||a[2]!=a[1]+1||a[3]!=a[1]+2)throw runtime_error("partial_constraint");
  int j=idx[i]=(a[1]-1)/3;if(location[j]>=0)throw runtime_error("duplicate_dof");location[j]=i;
 }
 const int edges[6][2]={{0,1},{1,2},{2,0},{0,3},{1,3},{2,3}};
 for(int e=0;e<ne;e++){
  if(memcmp(type+8ULL*e,"C3D10   ",8)||ip[e]<0||ip[e]>INT_MAX-10)throw runtime_error("not_C3D10");
  int ids[10];for(int j=0;j<10;j++){
   int v=kon[ip[e]+j];if(v<1||v>nk)throw runtime_error("node");v--;ids[j]=v;
   if(kind[v]!=-1&&kind[v]!=int(j>=4))throw runtime_error("node_role");
   kind[v]=int(j>=4);
   for(int h=0;h<j;h++)if(ids[h]==v)throw runtime_error("repeat_node");
   if(j)parent[root(parent,v)]=root(parent,ids[0]);
  }
  double sum=0,a[3][3];
  for(int h=0;h<6;h++){
   int i=ids[edges[h][0]],j=ids[edges[h][1]],k=ids[4+h];
   if(i>j)swap(i,j);
   if(left[k]!=-1&&(left[k]!=i||right[k]!=j))throw runtime_error("edge");
   left[k]=i;right[k]=j;
   for(int l=0;l<3;l++){double r=xyz[3*i+l]-xyz[3*j+l];sum+=r*r;}
  }
  for(int i=0;i<3;i++)for(int j=0;j<3;j++)a[i][j]=xyz[3*ids[i+1]+j]-xyz[3*ids[0]+j];
  double det=0;for(int j=0;j<3;j++)det+=a[0][j]*(a[1][(j+1)%3]*a[2][(j+2)%3]-a[1][(j+2)%3]*a[2][(j+1)%3]);
  if(!(det>0&&sum>0&&isfinite(det)&&isfinite(sum)))throw runtime_error("geometry");
  float q=float(12*pow(det*.5,2./3.)/sum);
  for(int id:ids)quality[id]=min(quality[id],q);
 }
 Mesh a;a.parts.resize(n/3);a.nodes.resize(n/3);a.quality.resize(n/3);
 for(int j=0;j<n/3;j++){
  int i=location[j];if(i<0||kind[i]<0)throw runtime_error("unmapped_equation");
  a.parts[j]=root(parent,i);a.quality[j]=quality[i];
  a.nodes[j]=kind[i]?Map{idx[left[i]],idx[right[i]],1}:Map{j,j,0};
 }
 return a;
}
struct Threads{
 int old=omp_get_max_threads();
 explicit Threads(int count){omp_set_num_threads(count);}
 ~Threads(){omp_set_num_threads(old);}
};
}
extern "C" __declspec(dllexport) void __cdecl ccx_global_mesh(int nk,int ne,int n,const int *ip,const int *kon,const char *type,const int *act,const double *xyz){
 try{
  auto a=make_map(nk,ne,n,ip,kon,type,act,xyz);
  if(!(mesh==a)){state.reset();mesh=move(a);fprintf(stderr,"[CCX-GLOBAL] map n=%d solids=%d\n",n,ne);}
 }catch(...){state.reset();mesh=Mesh{};fprintf(stderr,"[CCX-GLOBAL] map_unavailable\n");}
}
extern "C" int global_mapped(int n){return n>0&&n%3==0&&mesh.nodes.size()==size_t(n/3);}
extern "C" int global_cached(){return state && state->g && state->g->open;}
extern "C" void global_release(){state.reset();}
extern "C" int global_solve(Provider p,Previous old,int n,const int *rows,const int *cols,const double *a,
 const double *b,double *x,double norm,int nt,double seconds,int *steps,int *coarse_size){
 try{
  if(!global_mapped(n)||rows[0]!=1||nt<1||nt>32||!isfinite(norm)||norm<=0)return 0;
  Threads threads(nt);
  size_t z=rows[n]-1;Frame f{n,{rows,size_t(n)+1},{cols,z},{a,z},VD(b,b+n),norm};
  const double start=now();bool fresh=!state;
  if(fresh){
   state=make_unique<Projector>();state->parts=mesh.parts;state->quality=mesh.quality;
   state->build(f,p,mesh.nodes);
  }
  auto& m=*state;m.counter=0;m.deadline=start+seconds;m.inverse=old;
  *coarse_size=m.g->n;
  double prior=m.g->elapsed[22];
  m.assemble(f,fresh);
  const double t=now();VD result(n);
  fprintf(stderr,"[CCX-GLOBAL] coarse_nnz=%zu symbolic_s=%.3f factor_s=%.3f\n",m.g->v.size(),fresh?m.s11:0,m.g->elapsed[22]-prior);
  m.ixTime=m.s33=m.proj=0.;
  auto s=solve(f,m,result,15);
  fprintf(stderr,"[CCX-GLOBAL] inverse_s=%.4f coarse_s=%.4f project_s=%.4f product_s=%.4f orth_s=%.4f\n",m.ixTime,m.s33,m.proj,s.spmv,s.orth);
  *steps=s.it;
  m.lastSteps=s.it;
  fprintf(stderr,"[CCX-GLOBAL] reuse_coarse=%d change_probe=%.10g retained_directions=%zu\n",
          (int)m.reused,m.change,m.directions.size());
  fprintf(stderr,"[CCX-GLOBAL] coarse=%d new_pattern=%d build_s=%.3f correct_s=%.3f it=%d residual=%.12g back=%.12g\n",
          *coarse_size,(int)fresh,t-start,now()-t,s.it,s.r,s.back);
  if(!isfinite(s.r)||!isfinite(s.back)||s.r>1e-10||s.back>8e-15)return 0;
  copy(result.begin(),result.end(),x);return 1;
 }catch(const AnchorFailure&){state.reset();return -1;}
 catch(const exception& e){fprintf(stderr,"[CCX-GLOBAL] discard=%s\n",e.what());state.reset();return 0;}
 catch(...){state.reset();return 0;}
}

// Each candidate uses the change in every equation sharing this unknown.
// This solves a small FP64 rounding problem, not a modified physical system.
// The caller always recomputes the complete compensated residual afterwards.
extern "C" int balanced_round(int n,int base,const int* row,const int* col,
       const double* a,double* x,double* r,double tol,int attempt) {
 using namespace std;
 if(!(tol>0.)||!isfinite(tol)||!isfinite(1./tol)||n<1||n>10000000)return 0;
 try {
  const double start=.001*GetTickCount64();
  const double band=attempt==0?.84:.72;
  vector<unsigned char> hot(n),nearby(n),used(n);
  int bad=0;
  for(int j=0;j<n;j++){
   if(!isfinite(x[j])||!isfinite(r[j]))return 0;
   hot[j]=abs(r[j])>band*tol;nearby[j]=hot[j];bad+=hot[j];
  }
  if(!bad||bad>n/32+64)return 0;
  vector<int> first(n+1);
  for(int i=0;i<n;i++){
   int l=row[i]-base,h=row[i+1]-base;
   if(l>=h||col[l]!=i+base||!(a[l]>0.))return 0;
   for(int p=l+1;p<h;p++){
    int j=col[p]-base;
    if(j<=i||j>=n)return 0;
    if(a[p]!=0.){
     if(hot[i])nearby[j]=1;
     if(hot[j])nearby[i]=1;
     first[j+1]++;
    }
   }
  }
  vector<int> ids;ids.reserve(bad*8);
  int count=0;
  for(int i=0;i<n;i++){
   if(nearby[i]){
    ids.push_back(i);count+=first[i+1];
    if(count>3000000||ids.size()>180000)return 0;
   }
   first[i+1]=count;
  }
  // Only store transposed incidences for touched columns.
  struct Link{int i,p;};
  vector<Link> extra(count);
  vector<int> cursor=first;
  for(int i=0;i<n;i++)for(int p=row[i]-base+1;p<row[i+1]-base;p++){
   int j=col[p]-base;
   if(nearby[j]&&a[p]!=0.)extra[cursor[j]++]={i,p};
  }
  if(attempt)reverse(ids.begin(),ids.end());
  auto visit=[&](int j,auto fn) {
   for(int p=row[j]-base;p<row[j+1]-base;p++)fn(col[p]-base,a[p]);
   for(int t=first[j];t<first[j+1];t++)fn(extra[t].i,a[extra[t].p]);
  };
  const double iq=1./tol;
  auto loss=[&](double v){
   const double d=max(0.,abs(v)*iq-band);
   double z=d*d;return z*(1.+40.*z);
  };
  int changes=0;
  for(int pass=0;pass<7;pass++){
   int before=changes;
   for(int j:ids){
    if(used[j]>=4)continue;
    double score=0.;
    visit(j,[&](int i,double){score+=loss(r[i]);});
    if(score<1.e-16||!isfinite(score))continue;
    double best=x[j];int taken=0;
    for(int dir:{-1,1}){
     double y=x[j];
     for(int q=1;q<=4-used[j];q++){
      y=nextafter(y,dir>0?INFINITY:-INFINITY);
      if(!isfinite(y))break;
      double dx=y-x[j],next=0.;
      const double diagAfter=r[j]-a[row[j]-base]*dx;
      if(loss(diagAfter)>=score && abs(diagAfter)>=abs(r[j]))break;
      visit(j,[&](int i,double v){next+=loss(r[i]-v*dx);});
      if(next+1.e-17<score){score=next;best=y;taken=q;}
     }
    }
    if(!taken)continue;
    double dx=best-x[j];
    visit(j,[&](int i,double v){r[i]-=v*dx;});
    x[j]=best;used[j]+=static_cast<unsigned char>(taken);changes++;
   }
   double peak=0.;for(int j=0;j<n;j++)peak=max(peak,abs(r[j]));
   if(peak<=tol||changes==before||.001*GetTickCount64()-start>.85)break;
   reverse(ids.begin(),ids.end());
  }
  fprintf(stderr,"[CCX-ROUND] initial=%d candidates=%zu links=%d changed=%d\n",bad,ids.size(),count,changes);
  return changes;
 }catch(...){return 0;}
}
