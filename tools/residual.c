/* SPDX-License-Identifier: GPL-2.0-only
   Link this observer only into a separate, untimed copy of the reference.
   LP64 one-based real symmetric triangle, one right-hand side. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#define DECL void *pt, int *maxfct, int *mnum, int *type, int *ph, int *n, double *a, int *ia, int *ja, int *perm, int *rhs, int *ip, int *msg, double *b, double *x, int *error
extern void __real_pardiso_(DECL);
static void check(int test) {
    if (!test) { fputs("Invalid PARDISO probe\n",stderr); exit(67); }
}
void __wrap_pardiso_(DECL) {
    double *copy=NULL;
    if (*ph==33) {
        check(*n>0 && (*type==-2 || *type==2) && *rhs==1 && ia[0]==1 && ip[5]==0 && ip[11]==0);
        copy=malloc((size_t)*n*sizeof(*b));
        check(copy!=NULL);
        memcpy(copy,b,(size_t)*n*sizeof(*b));
    }
    __real_pardiso_(pt,maxfct,mnum,type,ph,n,a,ia,ja,perm,rhs,ip,msg,b,x,error);
    check(*error==0);
    if (!copy) return;
    long double *s=calloc((size_t)*n,sizeof(*s)), *r=calloc((size_t)*n,sizeof(*r));
    check(s && r);
    long double na=0,nb=0,nx=0,nr=0;
    for (int i=0;i<*n;i++) {
        check(isfinite(copy[i]) && isfinite(x[i]) && ia[i]<=ia[i+1]);
        r[i]-=copy[i];
        nb=fmaxl(nb,fabsl(copy[i]));
        nx=fmaxl(nx,fabsl(x[i]));
        for (int k=ia[i]-1;k<ia[i+1]-1;k++) {
            int j=ja[k]-1;
            long double v=a[k];
            check(j>=i && j<*n && isfinite(v));
            s[i]+=fabsl(v);
            r[i]+=v*x[j];
            if (j!=i) {
                s[j]+=fabsl(v);
                r[j]+=v*x[i];
            }
        }
    }
    for (int i=0;i<*n;i++) {
        na=fmaxl(na,s[i]);
        nr=fmaxl(nr,fabsl(r[i]));
    }
    check(na*nx+nb>0);
    printf("REFERENCE_CHECK n=%d nnz=%d A=%.17g x=%.17g b=%.17g r=%.17g eta=%.17g\n",
      *n,ia[*n]-1,(double)na,(double)nx,(double)nb,(double)nr,(double)(nr/(na*nx+nb)));
    free(s); free(r); free(copy);
}

