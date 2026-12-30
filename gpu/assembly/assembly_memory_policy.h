#ifndef CCX_ASSEMBLY_MEMORY_POLICY_H
#define CCX_ASSEMBLY_MEMORY_POLICY_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
/* Large mode is explicit. Limits are also exported by the DLL so that a native
 * host can retain legacy behavior when paired with an older CUDA backend. */
struct ccx_assembly_memory_policy {
 uint64_t device_cap,device_reserve,host_map_cap;
 int phase_release;
};
static inline int ccx_assembly_memory_policy_read(struct ccx_assembly_memory_policy *p){
 const char *s=getenv("CCX_GPU_ASSEMBLY_LARGE");
 if(!p)return 0;
 if(s&&*s&&strcmp(s,"0")&&strcmp(s,"1"))return 0;
 p->phase_release=s&&!strcmp(s,"1");
 p->device_cap=UINT64_C(1024)*1024*1024*(p->phase_release?6:2);
 p->device_reserve=UINT64_C(1024)*1024*1024*(p->phase_release?1:3);
 p->host_map_cap=UINT64_C(1024)*1024*1024*(p->phase_release?2:1);
 return 1;
}
#endif
