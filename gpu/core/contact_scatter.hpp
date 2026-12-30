#pragma once
// All sparse slots are rebuilt from the current element and current structure.
// Returns 0 before any floating-point write if an original-path fallback is needed.
int ccx_contact_scatter_apply(int ndof,const int* dofs,int neq,int nz,
 const int* jq,const int* irow,const double* s,double* ad,double* au) noexcept;
extern "C" void ccx_contact_scatter_(const double*,double*,double*,const int*,
 const int*,const int*,const int*,const int*,const int*,int*);
