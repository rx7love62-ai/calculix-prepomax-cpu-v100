#include "contact_scatter.hpp"
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
static_assert(sizeof(int)==4,"CalculiX INTEGER ABI");
int ccx_contact_scatter_apply(int ndof,const int* dofs,int neq,int nz,
 const int* jq,const int* irow,const double* s,double* ad,double* au) noexcept {
 if(ndof<1||ndof>60||neq<1||nz<0||nz>INT_MAX/2||!dofs||!jq||!irow||!s||!ad||!au)return 0;
 int unique[60],indices[60],slots[3600],count=0;
 for(int i=0;i<ndof;i++){
  // Odd negative codes denote MPCs; all of their expansion stays original.
  if(dofs[i]<0&&(dofs[i]%2)!=0)return 0;
  if(dofs[i]>neq)return 0;
  if(dofs[i]>0)unique[count++]=dofs[i];
 }
 std::sort(unique,unique+count);count=int(std::unique(unique,unique+count)-unique);
 for(int i=0;i<ndof;i++)indices[i]=dofs[i]<=0?-1:int(std::lower_bound(unique,unique+count,dofs[i])-unique);
 // Read-only validation/build phase. No matrix writes until every pair exists.
 for(int c=0;c<count;c++){
  slots[c*60+c]=-unique[c];
  if(c+1==count)continue;
  const int column=unique[c];int start=jq[column-1]-1,end=jq[column]-1;
  if(start<0||end<start||end>nz)return 0;
  const int*cursor=irow+start;const int*limit=irow+end;
  for(int r=c+1;r<count;r++){
   cursor=std::lower_bound(cursor,limit,unique[r]);
   if(cursor==limit||*cursor!=unique[r])return 0;
   const int pos=int(cursor-irow)+1;
   slots[r*60+c]=pos;slots[c*60+r]=pos+nz;
  }
 }
 // Preserve original local row/column order and diagonal multiplicity.
 for(int jj=0;jj<ndof;jj++){
  int row=indices[jj];if(row<0)continue;
  for(int ll=0;ll<ndof;ll++){
   int col=indices[ll];if(col<0)continue;
   const int slot=slots[row*60+col];const double value=s[jj+60*ll];
   if(slot<0){if(jj==ll)ad[-slot-1]=ad[-slot-1]+value;else ad[-slot-1]=ad[-slot-1]+2.0*value;}
   else au[slot-1]=au[slot-1]+value;
  }
 }
 return 1;
}
extern "C" void ccx_contact_scatter_(const double*s,double*ad,double*au,const int*jq,
 const int*irow,const int*nz,const int*dofs,const int*ndof,const int*neq,int*done){
 static const bool enabled=[](){const char*p=std::getenv("CCX_CONTACT_SCATTER");return p&&std::strcmp(p,"1")==0;}();
 *done=0;if(!enabled)return;
 *done=ccx_contact_scatter_apply(*ndof,dofs,*neq,*nz,jq,irow,s,ad,au);
 if(*done){static std::once_flag shown;std::call_once(shown,[](){std::fprintf(stderr,"[CCX-CONTACT-SCATTER] current_structure_slots enabled original_accumulation_order MPC_fallback\n");});}
}
