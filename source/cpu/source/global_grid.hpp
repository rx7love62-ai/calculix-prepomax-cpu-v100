struct Map { int a,b,mid; };
struct Edge {int j; double w;};
struct Grid {
 VI parts;vector<float> quality;
 vector<Map> v;VI ci,first;
 vector<Edge> from;
 int N,nc,nf;
 double assembly=0,s11=0,s22=0,s33=0,smooth=0,proj=0,extra=0;
 unique_ptr<Native> g;
 VD d,work,candidate;
 bool reused=false;
 double change=0.;
 vector<VD> directions;
 int lastSteps=0;

 void build(Frame& f,Provider provider,vector<Map> nodes){
  if(f.n%3||nodes.size()!=f.n/3)throw runtime_error("invalid map");
  N=f.n/3;v=move(nodes);ci.assign(N,-1);
  nc=0;nf=0;
  const double threshold=.15;
  VI depth(N,100);
  constexpr int rings=2;
  constexpr int inactiveDepth=1;
  for(int i=0;i<N;i++){
   int s=f.row[3*i]-1,e=f.row[3*i+1]-1,D=e-s;
   if(D<=0||D%3||f.row[3*i+2]!=s+2LL*D+1||f.row[3*i+3]!=s+3LL*D+1||!equal(f.col.begin()+s,f.col.begin()+s+2*D,f.col.begin()+s+D))throw runtime_error("structure");
   if(!binary_search(f.col.begin()+s,f.col.begin()+e,3*i+1))throw runtime_error("missing diagonal");
   for(int j:{v[i].a,v[i].b})if(j>=0&&!binary_search(f.col.begin()+s,f.col.begin()+e,3*j+1))throw runtime_error("edge mismatch");
   for(int p=s;p<e;p+=3){
    if(f.col[p]<1||f.col[p]>f.n-2)throw runtime_error("coarse_column");
    int j=(f.col[p]-1)/3;
    if(f.col[p]!=3*j+1||f.col[p+1]!=3*j+2||f.col[p+2]!=3*j+3)throw runtime_error("unaligned");
    if(parts[i]==parts[j])continue;
    // Mark both ends on either directed nonzero block. Never average Aij and Aji.
    depth[i]=min(depth[i],inactiveDepth);depth[j]=min(depth[j],inactiveDepth);
    if(!depth[i]&&!depth[j])continue;
    for(int z=0;z<3;z++){
     int t=p+z*D;
     if(f.a[t]!=0.||f.a[t+1]!=0.||f.a[t+2]!=0.){
      depth[i]=depth[j]=0;break;
     }
    }
   }
  }
  const int activeNodes=int(count(depth.begin(),depth.end(),0));
  const int idleNodes=int(count(depth.begin(),depth.end(),inactiveDepth));
  // With no numerical interpart coupling, preserve the original two rings.
  if(!activeNodes)for(int& h:depth)if(h==inactiveDepth)h=0;
  for(int k=1;k<=rings;k++)for(int i=0;i<N;i++)if(depth[i]>k)
   for(int p=f.row[3*i]-1;p<f.row[3*i+1]-1;p+=3)
    if(depth[(f.col[p]-1)/3]==k-1){depth[i]=k;break;}
  fprintf(stderr,"[CCX-GLOBAL] active_nodes=%d idle_nodes=%d idle_depth=%d\n",activeNodes,idleNodes,inactiveDepth);
  for(int i=0;i<N;i++){
   if(depth[i]<=rings||quality[i]<threshold) v[i]={i,i,0};
   if(v[i].mid) nf++;else ci[i]=nc++;
  }
  if(!nc||!nf)throw runtime_error("empty partition");
  if(double(nc)>.78*N)throw runtime_error("poor_reduction");
  work.resize(f.n);d.resize(f.n);
  first.assign(nc+1,0);
  for(auto& q:v){
   for(int x:{q.a,q.b})if(x>=0){if(x>=N||ci[x]<0)throw runtime_error("bad endpoint");first[ci[x]+1]++;}
  }
  partial_sum(first.begin(),first.end(),first.begin());VI cursor=first;from.resize(first.back());
  for(int i=0;i<N;i++)for(int j:{v[i].a,v[i].b})if(j>=0)from[cursor[ci[j]]++]={i,.5};
  // The interpolation of retained nodes is the sum of two weights 1/2.
  // Form the nodal graph once.
  vector<VI> adj(nc);
  {
   vector<VI> tags(omp_get_max_threads(),VI(nc,-1));
   int allocation_failed=0;
   #pragma omp parallel for schedule(dynamic,64) reduction(|:allocation_failed)
   for(int i=0;i<nc;i++){
    VI& seen=tags[omp_get_thread_num()];
    try{
    auto& a=adj[i];a.reserve(60);
    for(int l=first[i];l<first[i+1];l++){
     int t=3*from[l].j;
     for(int p=f.row[t]-1;p<f.row[t+1]-1;p+=3){
      auto q=v[(f.col[p]-1)/3];
      for(int u:{q.a,q.b})if(u>=0){int k=ci[u];if(seen[k]!=i){a.push_back(k);seen[k]=i;}}
     }
    }
    sort(a.begin(),a.end());
    }catch(...){allocation_failed|=1;}
   }
   if(allocation_failed)throw runtime_error("coarse_graph_allocation");
  }
  g.reset(new Native(provider,3*nc));
  g->ip[7]=0;
  auto& r=g->row;auto& c=g->col;
  r.resize(3*nc+1);r[0]=1;
  for(int i=0;i<nc;i++)for(int k=0;k<3;k++){
   size_t end=r[3*i+k]+adj[i].size()*3;
   if(end>INT_MAX || end>2*f.col.n)throw runtime_error("coarse_size");
   r[3*i+k+1]=(int)end;
  }
  c.resize(r.back()-1);g->v.resize(c.size());
  #pragma omp parallel for schedule(static)
  for(int i=0;i<nc;i++)for(int k=0;k<3;k++){
   int p=r[3*i+k]-1;for(int u:adj[i])for(int z=0;z<3;z++)c[p++]=3*u+z+1;
  }
 }
 void assemble(Frame& f,bool fresh){
  auto& r=g->row;auto& c=g->col;// Do not alter the operator belonging to live coarse factors.
  bool compare=!fresh && lastSteps>0 && lastSteps<=5;
  if(compare)candidate.resize(g->v.size());
  auto& a=compare?candidate:g->v;

  vector<VI> slots(omp_get_max_threads(),VI(nc));
  #pragma omp parallel
  {
   VI& slot=slots[omp_get_thread_num()];
   #pragma omp for schedule(dynamic,64)
   for(int i=0;i<nc;i++){
    int s=r[3*i]-1,w=r[3*i+1]-1-s;
    fill_n(&a[s],3*w,0.);
    for(int t=s;t<s+w;t+=3)slot[(c[t]-1)/3]=t;
    for(int l=first[i];l<first[i+1];l++){
     int x=3*from[l].j,ds=f.row[x+1]-f.row[x];
     double weight=.25;
     if(l+1<first[i+1]&&from[l+1].j==from[l].j){l++;weight=.5;}
     for(int p=f.row[x]-1;p<f.row[x+1]-1;p+=3){
      auto q=v[(f.col[p]-1)/3];
      double b=q.a==q.b?2*weight:weight;
      for(int u:{q.a,q.b})if(u>=0){
       int t=slot[ci[u]];
       for(int k=0;k<3;k++){
        for(int k2=0;k2<3;k2++)a[t+k*w+k2]+=b*f.a[p+ds*k+k2];
       }
       if(q.a==q.b)break;
      }
     }
    }
   }
  }
  #pragma omp parallel for schedule(static)
  for(int i=0;i<N;i++){
   int x=i*3,s=f.row[x]-1,w=f.row[x+1]-1-s;
   int p=int(lower_bound(f.col.begin()+s,f.col.begin()+s+w,x+1)-f.col.begin());
   for(int k=0;k<3;k++)d[x+k]=1/sqrt(abs(f.a[p+w*k+k]));
  }
  int invalid=0;
  #pragma omp parallel for schedule(static) reduction(|:invalid)
  for(int q=0;q<f.n;q++)invalid|=!isfinite(d[q])||!(d[q]>0.);
  if(invalid)throw runtime_error("diagonal");
  reused=false; change=-1.;
  #pragma omp parallel for schedule(static) reduction(|:invalid)
  for(int q=0;q<int(a.size());q++)invalid|=!isfinite(a[q]);
  if(invalid)throw runtime_error("coarse_nonfinite");
  if(compare){
   change=0.;
   for(int i=0;i<g->n && change<=1.e-3;i++){
    double peak=0.,diff=0.;
    for(int k=r[i]-1;k<r[i+1]-1;k++){
     peak=max(peak,abs(g->v[k]));diff=max(diff,abs(g->v[k]-a[k]));
    }
    change=max(change,peak>0.?diff/peak:1.);
   }
   if(change<=1.e-3){reused=true;return;}
   copy(a.begin(),a.end(),g->v.begin());
  }
  if(fresh){g->call(11);s11+=g->elapsed[11];}
  auto old=g->elapsed[22];g->call(22);s22+=g->elapsed[22]-old;
 }
 void coarse(const VD& b,VD& x,bool plus){
  double t=now();
  #pragma omp parallel for schedule(static)
  for(int j=0;j<nc;j++){
   double h[3]={};
   for(int k=first[j];k<first[j+1];k++){int u=3*from[k].j;for(int l=0;l<3;l++)h[l]+=.5*b[u+l];}
   for(int k=0;k<3;k++)g->b[3*j+k]=h[k];
  }
  double t1=now();g->call(33);double t2=now();s33+=t2-t1;
  #pragma omp parallel for schedule(static)
  for(int i=0;i<N;i++){
   auto p=v[i];double u[3]={};
   for(int k:{p.a,p.b})if(k>=0){int j=3*ci[k];for(int l=0;l<3;l++)u[l]+=.5*g->x[j+l];}
   for(int l=0;l<3;l++)x[3*i+l]=(plus?x[3*i+l]:0.)+u[l];
  }
  proj+=now()-t-(t2-t1);
 }
};
