#ifndef CCX_GPU_ERROR_HOST_H
#define CCX_GPU_ERROR_HOST_H
/* Mechanical C3D10 diagnostic only. All other postprocessing keeps Fortran. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
static int ccx_gpu_error_try(int nk,int ne,const int *mi,const int *ipkon,
 const int *kon,const char *lakon,const double *yi,double *yn,char cflag){
 typedef int (__cdecl *error_fn)(int,int,int,const int*,const int*,const double*,double*);
 static HMODULE error_module;static error_fn error_bridge;
 const char *setting=getenv("CCX_GPU_ERROR");int e,j,active=0,result;
 if(!setting||!strcmp(setting,"off"))return 0;
 if(strcmp(setting,"on")){
  fprintf(stderr,"[CCX-error-GPU] FATAL CCX_GPU_ERROR must be off or on\n");
  ExitProcess(223);
 }
 if(nk<=0||ne<=0||mi[0]<4||cflag=='I')return 0;
 for(e=0;e<ne;++e){
  if(ipkon[e]<0)continue;
  if(ipkon[e]>INT_MAX-10||memcmp(lakon+(size_t)e*8,"C3D10   ",8))return 0;
  ++active;
  for(j=0;j<10;++j)if(kon[(size_t)ipkon[e]+j]<1||kon[(size_t)ipkon[e]+j]>nk)return 0;
 }
 if(!active)return 0;
 if(!error_bridge){
  wchar_t path[32768];DWORD len=GetEnvironmentVariableW(L"CCX_ELEMENT_BRIDGE",path,32768);
  if(!len||len>=32768||!((path[0]&&path[1]==L':'&&(path[2]==L'\\'||path[2]==L'/'))||
     (path[0]==L'\\'&&path[1]==L'\\')))return 0;
  error_module=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
  if(!error_module)return 0;
  error_bridge=(error_fn)GetProcAddress(error_module,"ccx_error_estimator_c3d10_v1");
  if(!error_bridge)return 0;
 }
 {CCX_PROFILE_SCOPE("gpu_error_estimator");
  result=error_bridge(nk,ne,mi[0],ipkon,kon,yi,yn);}
 if(result<0){fprintf(stderr,"[CCX-error-GPU] FATAL backend=%d\n",result);ExitProcess(223);}
 fprintf(stderr,"[CCX-error-GPU] elements=%d nodes=%d backend=%d path=%s\n",
  active,nk,result,result?"fortran_fallback":"gpu");
 return result==0;
}
#endif
