#ifndef CCX_ELEMENT_HOST_H
#define CCX_ELEMENT_HOST_H
struct ccx_assembly_inputs {
 int element_limit,neq,nz,nload,nasym,threads;
 const int *nactdof,*jq,*irow,*nea,*neb;
 double *ad,*au;
};
struct ccx_element_inputs {
 int ne,ne0,nk,nmethod,stiffness,mass0,mass1,buckling,coriolis;
 int mortartrafo,ithermal,iprestr,norien,iexpl;
 int mi0,mi1,mi2,iperturb0,iperturb1;
 const int *kon,*ipkon,*ielmat,*ielorien,*nelcon;
 const char *lakon;
 const double *co,*vold,*sti,*xstiff;
 const struct ccx_assembly_inputs *assembly;
};
void ccx_element_prepare(const struct ccx_element_inputs *inputs);
void ccx_element_complete(void);
int ccx_element_ke_mode_(const int *element);
void ccx_element_ke_finish_(const int *element,double *s,const int *mode);
int ccx_element_global_active(void);
int ccx_element_global_mode_(void);
#endif
