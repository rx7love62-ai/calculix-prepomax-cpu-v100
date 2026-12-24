double dot(const VD&a,const VD&b){double sum=0.;
 #pragma omp parallel for reduction(+:sum) schedule(static)
 for(int i=0;i<int(a.size());i++)sum+=a[i]*b[i];return sum;
}
void axpy(VD&a,double s,const VD&b){
 #pragma omp parallel for schedule(static)
 for(int i=0;i<int(a.size());i++)a[i]+=s*b[i];
}
void scale(VD&a,double s){
 #pragma omp parallel for schedule(static)
 for(int i=0;i<int(a.size());i++)a[i]*=s;
}
struct Stats {int it=0;double r=1,e=1,back=1,spmv=0,orth=0;};
template<class PC> Stats solve(Frame&f,PC&m,VD&x,int limit){
 Stats st;int n=f.n;double bn=mx(f.b);if(!(bn>0))throw runtime_error("zero rhs");VD r=f.b,w(n),b(n),z(n),best=x;double bestR=1;
 // Regenerate a small recycle space against *this* A and scaling.
 vector<VD> U,C;
 auto remove=[&](VD& q,VD& v,bool initial){
  for(size_t h=0;h<C.size();h++){
   double p=dot(q,C[h]);axpy(q,-p,C[h]);axpy(v,initial?p:-p,U[h]);
  }
 };
 const double setup=now();
 if(!m.reused && m.lastSteps>=9){
  for(VD& u:m.directions){
   if(now()>m.deadline)throw runtime_error("time_budget");
   VD c(n);
   for(int pass=0;pass<2;pass++){
    f.product(u,c,nullptr,pass?&m.d:nullptr);
    if(!pass){m.coarse(c,w,false);axpy(u,-1.,w);}
   }
   double init=sqrt(dot(c,c));
   remove(c,u,false);remove(c,u,false);
   double len=sqrt(dot(c,c));
   if(!isfinite(len)||len<=max(1e-290,init*1e-8))continue;
   scale(c,1./len);scale(u,1./len);U.push_back(move(u));C.push_back(move(c));
  }
 }
 m.directions.clear();
 if(!U.empty())fprintf(stderr,"[CCX-GLOBAL] directions=%zu setup_s=%.3f\n",U.size(),now()-setup);
 for(int cycle=0;cycle<4&&st.it<limit;cycle++){
  int L=limit-st.it;
  VD H((L+1)*L),cs(L),sn(L),rhs(L+1),co(L);
  vector<VD> V,Z;V.reserve(L+1);Z.reserve(L);
  m.coarse(r,b,false);
  for(int k=0;k<n;k++)x[k]+=b[k];
  f.residual(x,r);
  for(int k=0;k<n;k++)r[k]*=m.d[k];
  remove(r,x,true);
  double beta=sqrt(dot(r,r));if(!isfinite(beta)||beta<1e-290)break;
  rhs[0]=beta;V.push_back(r);scale(V.back(),1./beta);
  auto h=[&](int i,int j)->double&{return H[(L+1)*j+i];};
  for(int j=0;j<L;j++){
   for(int k=0;k<n;k++)b[k]=V.back()[k]/m.d[k];
   m.apply(f,b,z);
   double t=now();
   f.product(z,w,nullptr,&m.d);
   remove(w,z,false);Z.push_back(z);
   st.spmv+=now()-t;t=now();
   double init=sqrt(dot(w,w));
   for(int k=0;k<=j;k++){h(k,j)=dot(w,V[k]);axpy(w,-h(k,j),V[k]);}
   double d=sqrt(dot(w,w));
   if(d<.5*init){
    for(int k=0;k<=j;k++){double a=dot(w,V[k]);h(k,j)+=a;axpy(w,-a,V[k]);}
    d=sqrt(dot(w,w));
   }
   h(j+1,j)=d;
   for(int k=0;k<j;k++){
    double a=h(k,j),b1=h(k+1,j);h(k,j)=cs[k]*a+sn[k]*b1;h(k+1,j)=-sn[k]*a+cs[k]*b1;
   }
   double q=hypot(h(j,j),d);if(!(q>1e-290)||!isfinite(q))throw runtime_error("Arnoldi");
   cs[j]=h(j,j)/q;sn[j]=d/q;h(j,j)=q;rhs[j+1]=-sn[j]*rhs[j];rhs[j]*=cs[j];st.it++;
   double est=abs(rhs[j+1])/beta;
   st.orth+=now()-t;
   if(!isfinite(est))throw runtime_error("residual");
   if(st.it==6&&est>.85)throw runtime_error("stagnation");
   if(j+1==L||d<1e-290||est<2.e-8){
    for(int k=j;k>=0;k--){double a=rhs[k];for(int i=k+1;i<=j;i++)a-=h(k,i)*co[i];co[k]=a/h(k,k);}
    VD trial=x,check(n);
    for(int l=0;l<=j;l++)axpy(trial,co[l],Z[l]);
    if(j+1<L && d>=1e-290){
     f.residual(trial,check);double a=mx(check);
     if(!(a/bn<4e-11 && a/(bn+mx(trial)*f.norm)<=8e-15)){
      scale(w,1/d);V.push_back(w);continue;
     }
    }
    if(st.it>=9 && Z.size()>=4)
     for(int k=0;k<4;k++)m.directions.push_back(move(Z[k]));
    x.swap(trial);
    break;
   }
   scale(w,1/d);V.push_back(w);
  }
  f.residual(x,r);st.r=mx(r)/bn;
  if(st.r<bestR){bestR=st.r;best=x;}else if(st.r>2*bestR)break;
  st.back=st.r*bn/(bn+mx(x)*f.norm);
  if(st.r<4.0e-11&&st.back<=8e-15)break;
 }
 x.swap(best);f.residual(x,r);st.r=mx(r)/bn;st.back=mx(r)/(bn+mx(x)*f.norm);
 return st;
}
