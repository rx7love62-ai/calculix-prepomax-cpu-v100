#ifndef CCX_CONTACT_CAPACITY_HOST_POLICY_H
#define CCX_CONTACT_CAPACITY_HOST_POLICY_H
#include <cstdint>
#include <cstddef>
#include <climits>
#include <initializer_list>

// Conservative admission only. No allocations, CUDA calls or numerical changes.
struct CcxContactHostBudget {
 uint64_t neq,lower,upper,used,tiles,compact,workers,active,chunk,queue,item_bytes;
 uint64_t available,reserve,workspace;
};
struct CcxContactHostNeed {
 uint64_t worker_shadow=0,private_output=0,saved_packets=0,queued_packets=0;
 uint64_t structure=0,pinned_workspace=0,pinned_cache=64ULL<<20,total=0;
};
static inline bool ccx_contact_add(uint64_t a,uint64_t b,uint64_t&out){
 if(a>UINT64_MAX-b)return false;out=a+b;return out<=SIZE_MAX;
}
static inline bool ccx_contact_mul(uint64_t a,uint64_t b,uint64_t&out){
 if(b&&a>UINT64_MAX/b)return false;out=a*b;return out<=SIZE_MAX;
}
static inline bool ccx_contact_host_admissible(const CcxContactHostBudget&a,CcxContactHostNeed&n){
 n=CcxContactHostNeed{};
 if(!a.neq||a.neq>INT32_MAX||!a.lower||a.lower>INT32_MAX||a.upper<a.lower||a.upper>INT32_MAX||a.used>a.lower||a.used>INT32_MAX||a.workers<1||a.workers>32||!a.compact||a.compact>a.tiles||a.compact>INT32_MAX||a.chunk<1||a.chunk>16384||a.queue<1||a.queue>32||!a.item_bytes||a.reserve<(6ULL<<30)||!a.workspace)return false;
 uint64_t slots=0,t=0,p=0;
 if(!ccx_contact_add(a.neq,a.lower,slots)||!ccx_contact_add(slots,a.upper,slots)||slots>UINT32_MAX)return false;
 if(!ccx_contact_mul(slots,a.workers,t)||!ccx_contact_mul(t,8,n.worker_shadow))return false;
 if(!ccx_contact_mul(a.compact,256,t)||!ccx_contact_mul(t,a.workers,t)||!ccx_contact_mul(t,8,n.private_output))return false;
 // The original per-worker packet history plus a worst-case joined replay copy.
 if(!ccx_contact_mul(a.active,a.item_bytes,t)||!ccx_contact_mul(t,2,n.saved_packets))return false;
 // Full queue, one waiting producer copy per worker and one consumer copy.
 if(!ccx_contact_add(a.queue,a.workers,t)||!ccx_contact_add(t,1,t)||!ccx_contact_mul(t,a.chunk,t)||!ccx_contact_mul(t,a.item_bytes,n.queued_packets))return false;
 // Original CSC/tile arrays and the DLL's private structural snapshot.
 if(!ccx_contact_add(a.neq,1,t)||!ccx_contact_add(t,a.used,t)||!ccx_contact_add(t,a.tiles,t)||!ccx_contact_mul(t,8,n.structure))return false;
 // Both resident and sparse pinned staging are bounded by the DLL's GPU arena.
 n.pinned_workspace=a.workspace<(6ULL<<30)?a.workspace:(6ULL<<30);
 for(uint64_t x:{n.worker_shadow,n.private_output,n.saved_packets,n.queued_packets,n.structure,n.pinned_workspace,n.pinned_cache}){if(!ccx_contact_add(p,x,p))return false;}
 n.total=p;return a.available>=a.reserve&&n.total<=a.available-a.reserve;
}
#endif
