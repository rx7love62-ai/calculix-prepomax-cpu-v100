#ifndef CCX_RESULTS_HOST_H
#define CCX_RESULTS_HOST_H
struct ccx_results_inputs {
 int ne,ne0,nk,nmethod,ithermal,iprestr,mortartrafo,icmd,nener,ikin;
 int mi0,mi1,mi2,iperturb0,iperturb1,iout,norien,ntmat,ncmat;
 int calcul_fn,calcul_cauchy,calcul_qa;
 const int *kon,*ipkon,*ielmat,*ielorien,*nelcon;
 const char *lakon;
 const double *co,*v,*elcon;
 double *stx,*eme,*eei,*xstiff;
};
void ccx_results_prepare(const struct ccx_results_inputs *inputs);
void ccx_results_complete(void);
int ccx_results_mode_(const int *element);
void ccx_results_begin_(const int *element,const double *fn);
void ccx_results_apply_(const int *element,double *fn);
void ccx_results_verify_ip_(const int *element,const int *ip,
 const double *strain,const double *pk2,const double *stiff);
void ccx_results_verify_cauchy_(const int *element,const int *ip,const double *cauchy);
void ccx_results_verify_force_(const int *element,const double *fn);
#endif
