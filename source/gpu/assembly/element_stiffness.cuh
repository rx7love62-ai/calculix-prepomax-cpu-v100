/* Modified for the Windows V100 solver, 2026-12-20. See CHANGES.md. */
/* Derived from CalculiX 2.22, Copyright (C) 1998-2024 Guido Dhondt.
 * GNU GPL version 2; no warranty. Compile --fmad=false, no fast math. */
#ifndef CCX_GPU_ELEMENT_STIFFNESS_CUH
#define CCX_GPU_ELEMENT_STIFFNESS_CUH
#include <cuda_runtime.h>
#include <math.h>
#include <stddef.h>
enum { CCX_C3D10_OK=0, CCX_C3D10_BAD_GEOMETRY=1,
       CCX_C3D10_BAD_INPUT=2, CCX_C3D10_NONFINITE_STIFFNESS=3 };
__device__ __forceinline__ int ccx_c3d10_vindex(int a,int b,int c,int d) {
    return (a-1)+3*((b-1)+3*((c-1)+3*(d-1)));
}
__device__ __forceinline__ void ccx_c3d10_wcoef(
        double *v,const double *vo,double al,double um) {
#define U(i,j) vo[((i)-1)*3+(j)-1]
#define V(a,b,c,d) v[ccx_c3d10_vindex(a,b,c,d)]
    double a2u,au,p1,p2,p3;
    a2u=al+2.0*um;
    au=al+um;
    p1=U(1,1)+1.0;
    p2=U(2,2)+1.0;
    p3=U(3,3)+1.0;
    V(1,1,1,1)=a2u*p1*p1+um*((U(1,2)*U(1,2))+(U(1,3)*U(1,3)));
    V(2,1,1,1)=au*U(1,2)*p1;
    V(3,1,1,1)=au*U(1,3)*p1;
    V(1,2,1,1)=V(2,1,1,1);
    V(2,2,1,1)=a2u*(U(1,2)*U(1,2))+um*(p1*p1+(U(1,3)*U(1,3)));
    V(3,2,1,1)=au*U(1,2)*U(1,3);
    V(1,3,1,1)=V(3,1,1,1);
    V(2,3,1,1)=V(3,2,1,1);
    V(3,3,1,1)=a2u*(U(1,3)*U(1,3))+um*(p1*p1+(U(1,2)*U(1,2)));
    V(1,1,2,1)=al*U(2,1)*p1+um*(2.0*U(2,1)*p1+U(1,2)*p2+U(2,3)*U(1,3));
    V(2,1,2,1)=al*p1*p2+um*U(2,1)*U(1,2);
    V(3,1,2,1)=al*U(2,3)*p1+um*U(2,1)*U(1,3);
    V(1,2,2,1)=al*U(2,1)*U(1,2)+um*p1*p2;
    V(2,2,2,1)=al*U(1,2)*p2+um*(U(2,1)*p1+2.0*U(1,2)*p2+U(2,3)*U(1,3));
    V(3,2,2,1)=al*U(2,3)*U(1,2)+um*U(1,3)*p2;
    V(1,3,2,1)=al*U(2,1)*U(1,3)+um*U(2,3)*p1;
    V(2,3,2,1)=al*U(1,3)*p2+um*U(2,3)*U(1,2);
    V(3,3,2,1)=a2u*U(2,3)*U(1,3)+um*(U(2,1)*p1+U(1,2)*p2);
    V(1,1,3,1)=al*U(3,1)*p1+um*(U(1,3)*p3+2.0*U(3,1)*p1+U(3,2)*U(1,2));
    V(2,1,3,1)=al*U(3,2)*p1+um*U(3,1)*U(1,2);
    V(3,1,3,1)=al*p1*p3+um*U(3,1)*U(1,3);
    V(1,2,3,1)=al*U(3,1)*U(1,2)+um*U(3,2)*p1;
    V(2,2,3,1)=a2u*U(3,2)*U(1,2)+um*(U(1,3)*p3+U(3,1)*p1);
    V(3,2,3,1)=al*U(1,2)*p3+um*U(3,2)*U(1,3);
    V(1,3,3,1)=al*U(3,1)*U(1,3)+um*p1*p3;
    V(2,3,3,1)=al*U(3,2)*U(1,3)+um*U(1,2)*p3;
    V(3,3,3,1)=al*U(1,3)*p3+um*(2.0*U(1,3)*p3+U(3,1)*p1+U(3,2)*U(1,2));
    V(1,1,1,2)=al*U(2,1)*p1+um*(U(1,2)*p2+2.0*U(2,1)*p1+U(1,3)*U(2,3));
    V(2,1,1,2)=al*U(1,2)*U(2,1)+um*p1*p2;
    V(3,1,1,2)=al*U(1,3)*U(2,1)+um*U(2,3)*p1;
    V(1,2,1,2)=al*p1*p2+um*U(1,2)*U(2,1);
    V(2,2,1,2)=al*U(1,2)*p2+um*(2.0*U(1,2)*p2+U(2,1)*p1+U(1,3)*U(2,3));
    V(3,2,1,2)=al*U(1,3)*p2+um*U(1,2)*U(2,3);
    V(1,3,1,2)=al*U(2,3)*p1+um*U(1,3)*U(2,1);
    V(2,3,1,2)=al*U(1,2)*U(2,3)+um*U(1,3)*p2;
    V(3,3,1,2)=a2u*U(1,3)*U(2,3)+um*(U(1,2)*p2+U(2,1)*p1);
    V(1,1,2,2)=a2u*(U(2,1)*U(2,1))+um*(p2*p2+(U(2,3)*U(2,3)));
    V(2,1,2,2)=au*U(2,1)*p2;
    V(3,1,2,2)=au*U(2,3)*U(2,1);
    V(1,2,2,2)=V(2,1,2,2);
    V(2,2,2,2)=a2u*p2*p2+um*((U(2,1)*U(2,1))+(U(2,3)*U(2,3)));
    V(3,2,2,2)=au*U(2,3)*p2;
    V(1,3,2,2)=V(3,1,2,2);
    V(2,3,2,2)=V(3,2,2,2);
    V(3,3,2,2)=a2u*(U(2,3)*U(2,3))+um*(p2*p2+(U(2,1)*U(2,1)));
    V(1,1,3,2)=a2u*U(3,1)*U(2,1)+um*(U(3,2)*p2+U(2,3)*p3);
    V(2,1,3,2)=al*U(3,2)*U(2,1)+um*U(3,1)*p2;
    V(3,1,3,2)=al*U(2,1)*p3+um*U(3,1)*U(2,3);
    V(1,2,3,2)=al*U(3,1)*p2+um*U(3,2)*U(2,1);
    V(2,2,3,2)=al*U(3,2)*p2+um*(2.0*U(3,2)*p2+U(2,3)*p3+U(3,1)*U(2,1));
    V(3,2,3,2)=al*p2*p3+um*U(3,2)*U(2,3);
    V(1,3,3,2)=al*U(3,1)*U(2,3)+um*U(2,1)*p3;
    V(2,3,3,2)=al*U(3,2)*U(2,3)+um*p2*p3;
    V(3,3,3,2)=al*U(2,3)*p3+um*(U(3,2)*p2+2.0*U(2,3)*p3+U(3,1)*U(2,1));
    V(1,1,1,3)=al*U(3,1)*p1+um*(U(1,3)*p3+2.0*U(3,1)*p1+U(1,2)*U(3,2));
    V(2,1,1,3)=al*U(1,2)*U(3,1)+um*U(3,2)*p1;
    V(3,1,1,3)=al*U(1,3)*U(3,1)+um*p1*p3;
    V(1,2,1,3)=al*U(3,2)*p1+um*U(1,2)*U(3,1);
    V(2,2,1,3)=a2u*U(1,2)*U(3,2)+um*(U(1,3)*p3+U(3,1)*p1);
    V(3,2,1,3)=al*U(1,3)*U(3,2)+um*U(1,2)*p3;
    V(1,3,1,3)=al*p1*p3+um*U(1,3)*U(3,1);
    V(2,3,1,3)=al*U(1,2)*p3+um*U(1,3)*U(3,2);
    V(3,3,1,3)=al*U(1,3)*p3+um*(2.0*U(1,3)*p3+U(3,1)*p1+U(1,2)*U(3,2));
    V(1,1,2,3)=a2u*U(2,1)*U(3,1)+um*(U(2,3)*p3+U(3,2)*p2);
    V(2,1,2,3)=al*U(3,1)*p2+um*U(2,1)*U(3,2);
    V(3,1,2,3)=al*U(2,3)*U(3,1)+um*U(2,1)*p3;
    V(1,2,2,3)=al*U(2,1)*U(3,2)+um*U(3,1)*p2;
    V(2,2,2,3)=al*U(3,2)*p2+um*(U(2,3)*p3+2.0*U(3,2)*p2+U(2,1)*U(3,1));
    V(3,2,2,3)=al*U(2,3)*U(3,2)+um*p2*p3;
    V(1,3,2,3)=al*U(2,1)*p3+um*U(2,3)*U(3,1);
    V(2,3,2,3)=al*p2*p3+um*U(2,3)*U(3,2);
    V(3,3,2,3)=al*U(2,3)*p3+um*(2.0*U(2,3)*p3+U(3,2)*p2+U(2,1)*U(3,1));
    V(1,1,3,3)=a2u*(U(3,1)*U(3,1))+um*(p3*p3+(U(3,2)*U(3,2)));
    V(2,1,3,3)=au*U(3,2)*U(3,1);
    V(3,1,3,3)=au*U(3,1)*p3;
    V(1,2,3,3)=V(2,1,3,3);
    V(2,2,3,3)=a2u*(U(3,2)*U(3,2))+um*(p3*p3+(U(3,1)*U(3,1)));
    V(3,2,3,3)=au*U(3,2)*p3;
    V(1,3,3,3)=V(3,1,3,3);
    V(2,3,3,3)=V(3,2,3,3);
    V(3,3,3,3)=a2u*p3*p3+um*((U(3,1)*U(3,1))+(U(3,2)*U(3,2)));
#undef V
#undef U
}
/* co and grad: node*3+component; same order as shape10tet.f. */
__device__ __forceinline__ int ccx_c3d10_shape(
        const double *co,int gp,double *grad,double *det) {
    const double small=0.138196601125011,large=0.585410196624968;
    const double xi=gp==1?large:small,et=gp==2?large:small,ze=gp==3?large:small;
    const double a=1.0-xi-et-ze;
    double d[30]={
        1.0-4.0*a,1.0-4.0*a,1.0-4.0*a,
        4.0*xi-1.0,0.0,0.0,0.0,4.0*et-1.0,0.0,0.0,0.0,4.0*ze-1.0,
        4.0*(a-xi),-4.0*xi,-4.0*xi,
        4.0*et,4.0*xi,0.0,
        -4.0*et,4.0*(a-et),-4.0*et,
        -4.0*ze,-4.0*ze,4.0*(a-ze),
        4.0*ze,0.0,4.0*xi,0.0,4.0*ze,4.0*et
    };
    double x[9],inv[9];
    for(int i=0;i<3;++i) for(int j=0;j<3;++j) {
        double sum=0.0;
        for(int k=0;k<10;++k) sum=sum+co[k*3+i]*d[k*3+j];
        x[i*3+j]=sum;
    }
    *det=x[0]*(x[4]*x[8]-x[5]*x[7])-x[1]*(x[3]*x[8]-x[5]*x[6])
        +x[2]*(x[3]*x[7]-x[4]*x[6]);
    if(!isfinite(*det)||*det<1.0e-20) return CCX_C3D10_BAD_GEOMETRY;
    inv[0]=(x[4]*x[8]-x[7]*x[5])/(*det);
    inv[1]=(x[2]*x[7]-x[1]*x[8])/(*det);
    inv[2]=(x[1]*x[5]-x[4]*x[2])/(*det);
    inv[3]=(x[5]*x[6]-x[3]*x[8])/(*det);
    inv[4]=(x[0]*x[8]-x[6]*x[2])/(*det);
    inv[5]=(x[2]*x[3]-x[0]*x[5])/(*det);
    inv[6]=(x[3]*x[7]-x[6]*x[4])/(*det);
    inv[7]=(x[1]*x[6]-x[0]*x[7])/(*det);
    inv[8]=(x[0]*x[4]-x[3]*x[1])/(*det);
    for(int k=0;k<10;++k) for(int j=0;j<3;++j)
        grad[k*3+j]=d[k*3]*inv[j]+d[k*3+1]*inv[3+j]+d[k*3+2]*inv[6+j];
    return CCX_C3D10_OK;
}
/* Element-major arrays; packed index=column*(column+1)/2+row.
 * Nonzero status means the output must not be consumed. */
static __global__ void ccx_c3d10_stiffness_kernel(
        const double *co,const double *displacement,const double *stress,
        const double *young,const double *poisson,const int *nlgeom,
        double *out,int *status,size_t ne) {
    const size_t elem=(size_t)blockIdx.x;
    if(elem>=ne) return;
    if(blockDim.x<4) { if(threadIdx.x==0) status[elem]=CCX_C3D10_BAD_INPUT; return; }
    __shared__ double ghat[4][30],tensor[4][81],lambda[4],mu[4];
    __shared__ int errors[4],element_error;
    const double *x=co+elem*30,*u=displacement+elem*30;
    const int nonlinear=nlgeom[elem];
    if(threadIdx.x<4) {
        const int gp=(int)threadIdx.x;
        int error=CCX_C3D10_OK;
        const double e=young[elem*4+gp],nu=poisson[elem*4+gp];
        if((nonlinear!=0&&nonlinear!=1)||!isfinite(e)||!isfinite(nu)||
           e<=0.0||nu<=-1.0||nu>=0.5) error=CCX_C3D10_BAD_INPUT;
        for(int k=0;k<30;++k)
            if(!isfinite(x[k])||(nonlinear&&!isfinite(u[k]))) error=CCX_C3D10_BAD_INPUT;
        if(nonlinear) for(int k=0;k<6;++k)
            if(!isfinite(stress[elem*24+gp*6+k])) error=CCX_C3D10_BAD_INPUT;
        if(error==CCX_C3D10_OK) {
            double grad[30],det;
            error=ccx_c3d10_shape(x,gp,grad,&det);
            if(error==CCX_C3D10_OK) {
                double um=e/(1.0+nu);
                lambda[gp]=nu*um/(1.0-2.0*nu);
                um=um/2.0; mu[gp]=um;
                if(nonlinear) {
                    double vo[9];
                    for(int i=0;i<3;++i) for(int j=0;j<3;++j) {
                        double sum=0.0;
                        for(int k=0;k<10;++k) sum=sum+grad[k*3+j]*u[k*3+i];
                        vo[i*3+j]=sum;
                    }
                    ccx_c3d10_wcoef(tensor[gp],vo,lambda[gp],um);
                }
                const double root=sqrt(det);
                for(int k=0;k<30;++k) ghat[gp][k]=grad[k]*root;
            }
        }
        errors[gp]=error;
    }
    __syncthreads();
    if(threadIdx.x==0) {
        element_error=0;
        for(int gp=0;gp<4;++gp) if(errors[gp]>element_error) element_error=errors[gp];
        status[elem]=element_error;
    }
    __syncthreads();
    if(element_error) return;
    const double weight=0.041666666666667;
    for(int packed=(int)threadIdx.x;packed<465;packed+=(int)blockDim.x) {
        int column=0;
        while((column+1)*(column+2)/2<=packed) ++column;
        const int row=packed-column*(column+1)/2;
        const int ni=row/3,nj=column/3,ri=row%3,cj=column%3;
        double value=0.0;
        for(int gp=0;gp<4;++gp) {
            const double *gi=ghat[gp]+3*ni,*gj=ghat[gp]+3*nj;
            double w[9];
            for(int i=0;i<3;++i) for(int j=0;j<3;++j) w[i*3+j]=gi[i]*gj[j];
            if(nonlinear) {
                for(int m3=0;m3<3;++m3) for(int m4=0;m4<3;++m4)
                    value=value+tensor[gp][ccx_c3d10_vindex(m4+1,m3+1,ri+1,cj+1)]
                        *w[m4*3+m3]*weight;
                if(ri==cj) {
                    const double *s=stress+elem*24+gp*6;
                    const double energy=(s[0]*w[0]+s[3]*(w[1]+w[3])
                        +s[4]*(w[2]+w[6])+s[1]*w[4]
                        +s[5]*(w[5]+w[7])+s[2]*w[8])*weight;
                    value=value+energy;
                }
            } else if(ri==cj) {
                const int b=ri==0?1:0,c=ri==2?1:2;
                value=value+(lambda[gp]*w[ri*3+ri]+mu[gp]*
                    (2.0*w[ri*3+ri]+w[b*3+b]+w[c*3+c]))*weight;
            } else {
                value=value+(lambda[gp]*w[ri*3+cj]+mu[gp]*w[cj*3+ri])*weight;
            }
        }
        out[elem*465+packed]=value;
        if(!isfinite(value)) atomicMax(status+elem,CCX_C3D10_NONFINITE_STIFFNESS);
    }
}
#endif
