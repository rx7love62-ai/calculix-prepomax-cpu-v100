/* Modified for the Windows V100 solver, 2026-12-20. See CHANGES.md. */
/* Derived from CalculiX 2.22, Copyright (C) 1998-2024 Guido Dhondt.
 * GNU GPL version 2; no warranty. Compile --fmad=false, no fast math.
 * Athermal C3D10, isotropic elasticity, iprestr=0. Tensor shear.
 * Local force grouping differs from global CPU accumulation; validate it. */
#ifndef CCX_GPU_ELEMENT_RESULTS_CUH
#define CCX_GPU_ELEMENT_RESULTS_CUH
#include "element_stiffness.cuh"
enum {
 CCX_C3D10_RESULTS_OK=0,CCX_C3D10_RESULTS_BAD_INPUT=101,
 CCX_C3D10_RESULTS_BAD_MATERIAL=102,CCX_C3D10_RESULTS_BAD_DEFORMATION=103,
 CCX_C3D10_RESULTS_NONFINITE=104
};
__device__ __forceinline__ int ccx_c3d10_results_point(
 const double *co,const double *u,int gp,double young,double nu,
 int nlgeom,double *grad,double *det,double *h,double *s,
 double *ee,double *ss,double *cc) {
 if(nlgeom!=0 && nlgeom!=1)return CCX_C3D10_RESULTS_BAD_INPUT;
 for(int k=0;k<30;++k)
  if(!isfinite(co[k])||!isfinite(u[k]))return CCX_C3D10_RESULTS_BAD_INPUT;
 if(!isfinite(young)||!isfinite(nu)||!(young>0.0)||!(nu>-1.0&&nu<0.5))
  return CCX_C3D10_RESULTS_BAD_MATERIAL;
 const int shape_status=ccx_c3d10_shape(co,gp,grad,det);
 if(shape_status)return shape_status;
 for(int a=0;a<3;++a)for(int b=0;b<3;++b)h[3*a+b]=0.0;
 for(int node=0;node<10;++node)
  for(int a=0;a<3;++a)for(int b=0;b<3;++b)
   h[3*a+b]=h[3*a+b]+grad[3*node+b]*u[3*node+a];
#define H(a,b) h[3*(a)+(b)]
 double en[6];
 en[0]=H(0,0);en[1]=H(1,1);en[2]=H(2,2);
 en[3]=H(0,1)+H(1,0);en[4]=H(0,2)+H(2,0);en[5]=H(1,2)+H(2,1);
 if(nlgeom) {
  en[0]=en[0]+(H(0,0)*H(0,0)+H(1,0)*H(1,0)+H(2,0)*H(2,0))/2.0;
  en[1]=en[1]+(H(0,1)*H(0,1)+H(1,1)*H(1,1)+H(2,1)*H(2,1))/2.0;
  en[2]=en[2]+(H(0,2)*H(0,2)+H(1,2)*H(1,2)+H(2,2)*H(2,2))/2.0;
  en[3]=en[3]+H(0,0)*H(0,1)+H(1,0)*H(1,1)+H(2,0)*H(2,1);
  en[4]=en[4]+H(0,0)*H(0,2)+H(1,0)*H(1,2)+H(2,0)*H(2,2);
  en[5]=en[5]+H(0,1)*H(0,2)+H(1,1)*H(1,2)+H(2,1)*H(2,2);
 }
 double strain[6];
 strain[0]=en[0];strain[1]=en[1];strain[2]=en[2];
 strain[3]=en[3]/2.0;strain[4]=en[4]/2.0;strain[5]=en[5]/2.0;
 const double fxx=strain[0],fyy=strain[1],fzz=strain[2];
 const double fxy=2.0*strain[3],fxz=2.0*strain[4],fyz=2.0*strain[5];
 const double um2=young/(1.0+nu),al=nu*um2/(1.0-2.0*nu);
 const double um=um2/2.0,am1=al+um2;
 double stress[6];
 stress[0]=am1*fxx+al*(fyy+fzz)-0.0;
 stress[1]=am1*fyy+al*(fxx+fzz)-0.0;
 stress[2]=am1*fzz+al*(fxx+fyy)-0.0;
 stress[3]=um*fxy-0.0;stress[4]=um*fxz-0.0;stress[5]=um*fyz-0.0;
 s[0]=stress[0];s[4]=stress[1];s[8]=stress[2];
 s[3]=stress[3];s[6]=stress[4];s[7]=stress[5];
 s[1]=s[3];s[2]=s[6];s[5]=s[7];
 double spatial[6];
 if(nlgeom) {
  double f[9],c[9];
  f[0]=H(0,0)+1.0;f[4]=H(1,1)+1.0;f[8]=H(2,2)+1.0;
  f[1]=H(0,1);f[2]=H(0,2);f[5]=H(1,2);
  f[3]=H(1,0);f[6]=H(2,0);f[7]=H(2,1);
  const double jac=f[0]*(f[4]*f[8]-f[5]*f[7])
   -f[1]*(f[3]*f[8]-f[5]*f[6])+f[2]*(f[3]*f[7]-f[4]*f[6]);
  if(!isfinite(jac)||!(jac>0.0))return CCX_C3D10_RESULTS_BAD_DEFORMATION;
  for(int a=0;a<3;++a)for(int b=0;b<=a;++b) {
   c[3*a+b]=0.0;
   for(int m=0;m<3;++m)for(int n=0;n<3;++n)
    c[3*a+b]=c[3*a+b]+s[3*m+n]*f[3*a+m]*f[3*b+n];
   c[3*a+b]=c[3*a+b]/jac;
  }
  spatial[0]=c[0];spatial[1]=c[4];spatial[2]=c[8];
  spatial[3]=c[3];spatial[4]=c[6];spatial[5]=c[7];
 }else for(int k=0;k<6;++k)spatial[k]=stress[k];
 for(int k=0;k<6;++k)
  if(!isfinite(strain[k])||!isfinite(stress[k])||!isfinite(spatial[k]))
   return CCX_C3D10_RESULTS_NONFINITE;
 for(int k=0;k<6;++k){ee[k]=strain[k];ss[k]=stress[k];cc[k]=spatial[k];}
#undef H
 return CCX_C3D10_RESULTS_OK;
}
static __global__ void ccx_c3d10_results_kernel(
 const double *co,const double *u,const double *young,const double *nu,
 const int *nlgeom,double *totalstrain,double *pk2,double *cauchy,
 double *localforce,int *status,int ne) {
 const size_t e=(size_t)blockIdx.x;
 const int tid=(int)threadIdx.x;
 if(e>=(size_t)ne)return;
 if(blockDim.x<4){if(tid==0)status[e]=CCX_C3D10_RESULTS_BAD_INPUT;return;}
 __shared__ double grad[4][30],det[4],h[4][9],s[4][9];
 __shared__ int gp_status[4],force_status[30],element_status;
 if(tid<4)gp_status[tid]=ccx_c3d10_results_point(co+e*30,u+e*30,tid,
  young[e*4+tid],nu[e*4+tid],nlgeom[e],grad[tid],&det[tid],
  h[tid],s[tid],totalstrain+e*24+tid*6,pk2+e*24+tid*6,cauchy+e*24+tid*6);
 __syncthreads();
 if(tid==0){
  element_status=0;
  for(int gp=0;gp<4;++gp)if(gp_status[gp]&&element_status==0)element_status=gp_status[gp];
  status[e]=element_status;
 }
 __syncthreads();
 if(element_status)return;
 const double weight=0.041666666666667;
 for(int d=tid;d<30;d+=(int)blockDim.x) {
  const int node=d/3,a=d%3;double force=0.0;
  for(int gp=0;gp<4;++gp) {
   for(int b=0;b<3;++b)
    force=force+det[gp]*s[gp][3*a+b]*grad[gp][3*node+b]*weight;
   if(nlgeom[e])for(int b=0;b<3;++b)for(int c=0;c<3;++c)
    force=force+det[gp]*s[gp][3*c+b]*weight*
     (h[gp][3*a+c]*grad[gp][3*node+b]+h[gp][3*a+b]*grad[gp][3*node+c])/2.0;
  }
  localforce[e*30+d]=force;
  force_status[d]=isfinite(force)?0:CCX_C3D10_RESULTS_NONFINITE;
 }
 __syncthreads();
 if(tid==0)for(int d=0;d<30;++d)if(force_status[d]){status[e]=force_status[d];break;}
}
#endif
