#ifndef CCX_GPU_SYMBOLIC_HOST_H
#define CCX_GPU_SYMBOLIC_HOST_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include "../gpu_symbolic_abi.h"
#include "../symbolic_clique.h"
static void *ccx_symbolic_host_alloc(void *context,size_t bytes){(void)context;return malloc(bytes);}
static void ccx_symbolic_host_free(void *context,void *p){(void)context;free(p);}
static ccx_symbolic_output ccx_symbolic_expected;
static int ccx_symbolic_expected_neq;
static int ccx_gpu_symbolic_finish(int *icol,int *jq,int **irow,int *neq,int *nzs,ccx_symbolic_output *out){
 const char *verify=getenv("CCX_SYMBOLIC_VERIFY");
 if(verify&&!strcmp(verify,"1")){
  if(ccx_symbolic_expected.jq){fprintf(stderr,"[CCX-symbolic-GPU] FATAL unconsumed verification\n");ExitProcess(224);}
  ccx_symbolic_expected=*out;ccx_symbolic_expected_neq=neq[1];return 0;
 }
 memcpy(jq,out->jq,((size_t)neq[1]+1)*sizeof(int));memcpy(icol,out->icol,(size_t)neq[1]*sizeof(int));
 free(out->jq);free(out->icol);free(*irow);*irow=out->irow;nzs[0]=nzs[1]=nzs[2]=out->nnz;
 printf(" Using V100 for the structure of the matrix.\n number of equations\n %d\n number of nonzero lower triangular matrix elements\n %d\n\n",neq[1],out->nnz);return 1;
}
static void ccx_gpu_symbolic_verify(const int *icol,const int *jq,const int *irow,const int *neq,const int *nzs){
 ccx_symbolic_output *e=&ccx_symbolic_expected;if(!e->jq)return;
 int n=ccx_symbolic_expected_neq;
 if(n!=neq[1]||e->nnz!=nzs[1]||memcmp(icol,e->icol,(size_t)n*4)||memcmp(jq,e->jq,((size_t)n+1)*4)||memcmp(irow,e->irow,(size_t)e->nnz*4)){
  fprintf(stderr,"[CCX-symbolic-GPU] FATAL original_structure_mismatch\n");ExitProcess(224);
 }
 free(e->jq);free(e->icol);free(e->irow);memset(e,0,sizeof(*e));
 fprintf(stderr,"[CCX-symbolic-GPU] verified_all_structure_bytes=1 neq=%d nnz=%d\n",n,nzs[1]);
}
static int ccx_gpu_symbolic_try(int nk,int ne,const int *ipkon,const int *kon,const char *lakon,const int *nactdof,
 int *icol,int *jq,int **irow,int *neq,int *nzs,int nmethod,const int *thermal,const int *perturb,int nmpc,int network,int mortar,const int *mi,int iexpl,int iit,int cascade){
 typedef int (__cdecl *symbolic_fn)(const ccx_symbolic_input*,ccx_symbolic_output*);
 static HMODULE module;static symbolic_fn bridge;
 const char *setting=getenv("CCX_GPU_SYMBOLIC"),*extended=getenv("CCX_SYMBOLIC_CLIQUES");int e,nkon=0,result;
 int use_cliques=extended&&!strcmp(extended,"1");
 ccx_symbolic_input input={0};ccx_symbolic_output output={0};
 ccx_symbolic_clique_input ci={0};ccx_symbolic_clique_output co={0};
 if(!setting||!strcmp(setting,"off"))return 0;
 if(strcmp(setting,"on")){fprintf(stderr,"[CCX-symbolic-GPU] FATAL CCX_GPU_SYMBOLIC must be off or on\n");ExitProcess(224);}
 if(sizeof(ITG)!=4||nk<=0||ne<=0||mi[1]!=3||nmethod!=1||thermal[0]!=0||thermal[1]!=0||
    nmpc||network||iexpl>1||cascade!=0||neq[0]!=neq[1]||neq[1]!=neq[2]||neq[1]<=0)return 0;
 if(use_cliques){
  if(mortar!=-2&&mortar!=1)return 0;
  /* Same complete 3-DOF element cliques as the original static mechanical
   * path. Geometry, material, force/history and all numeric Ke remain original.
   * No dynamic boundary block, MPC or thermal graph is admitted. */
  for(e=0;e<ne;++e){int count=0,offset=ipkon[e];const char *t=lakon+(size_t)e*8;if(offset<0)continue;
   if(!memcmp(t,"C3D4    ",8))count=4;
   else if(!memcmp(t,"C3D6    ",8))count=6;
   else if(!memcmp(t,"C3D8    ",8)||!memcmp(t,"C3D8R   ",8))count=8;
   else if(!memcmp(t,"C3D10   ",8))count=10;
   else if(!memcmp(t,"C3D15   ",8))count=15;
   else if(!memcmp(t,"C3D20   ",8)||!memcmp(t,"C3D20R  ",8))count=20;
   else if(mortar==1&&!memcmp(t,"ESPRNGC",7)&&offset>0)count=kon[offset-1];
   else return 0;
   if(count<1||count>20||offset>INT_MAX-count)return 0;
   if(offset+count>nkon)nkon=offset+count;
  }
 }else{
  if(mi[0]!=4||mi[2]!=1||perturb[0]!=0||perturb[1]!=0||mortar!=-2||iit>=0)return 0;
  for(e=0;e<ne;++e){if(ipkon[e]<0)continue;if(ipkon[e]>INT_MAX-10||memcmp(lakon+(size_t)e*8,"C3D10   ",8))return 0;if(ipkon[e]+10>nkon)nkon=ipkon[e]+10;}
 }
 if(!bridge){wchar_t path[32768];DWORD len=GetEnvironmentVariableW(L"CCX_ELEMENT_BRIDGE",path,32768);
  if(!len||len>=32768||!((path[0]&&path[1]==L':'&&(path[2]==L'\\'||path[2]==L'/'))||(path[0]==L'\\'&&path[1]==L'\\')))return 0;
  module=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);if(!module)return 0;
  bridge=(symbolic_fn)GetProcAddress(module,"ccx_symbolic_c3d10_v1");if(!bridge)return 0;
 }
 input.nk=nk;input.ne=ne;input.neq=neq[0];input.nkon=nkon;input.ipkon=ipkon;input.kon=kon;input.nactdof=nactdof;input.lakon=lakon;
 input.alloc=ccx_symbolic_host_alloc;input.release=ccx_symbolic_host_free;input.host_cap_bytes=UINT64_C(2)*1024*1024*1024;
 if(use_cliques){
  ci.nk=nk;ci.ne=ne;ci.nkon=nkon;ci.mortar=mortar;ci.ipkon=ipkon;ci.kon=kon;ci.lakon=lakon;
  ci.alloc=ccx_symbolic_host_alloc;ci.release=ccx_symbolic_host_free;ci.host_cap_bytes=UINT64_C(1024)*1024*1024;
  {CCX_PROFILE_SCOPE("symbolic_clique_prepare");result=ccx_symbolic_clique_build(&ci,&co);}
  if(result){fprintf(stderr,"[CCX-symbolic-cliques] fallback=%s\n",ccx_symbolic_clique_status_name(result));return 0;}
  input.ne=co.ne;input.nkon=co.nkon;input.ipkon=co.ipkon;input.kon=co.kon;input.lakon=co.lakon;
  fprintf(stderr,"[CCX-symbolic-cliques] source=%d unique_source=%llu cover=%d host_bytes=%llu\n",ne,(unsigned long long)co.unique_source_cliques,co.ne,(unsigned long long)co.host_bytes);
 }
 {CCX_PROFILE_SCOPE("gpu_symbolic_structure");result=bridge(&input,&output);}
 if(use_cliques)ccx_symbolic_clique_release(&ci,&co);
 if(result<0){fprintf(stderr,"[CCX-symbolic-GPU] FATAL backend=%d\n",result);ExitProcess(224);}
 if(result){fprintf(stderr,"[CCX-symbolic-GPU] backend=%d path=original\n",result);return 0;}
 return ccx_gpu_symbolic_finish(icol,jq,irow,neq,nzs,&output);
}
#endif
