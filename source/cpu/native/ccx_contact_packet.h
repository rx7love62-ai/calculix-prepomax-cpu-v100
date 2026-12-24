#ifndef CCX_CONTACT_PACKET_V1_H
#define CCX_CONTACT_PACKET_V1_H
#include <stdint.h>
#include <stddef.h>
#define CCX_CONTACT_PACKET_ABI_V1 1u
#define CCX_CONTACT_PACKET_SYMMETRIZE_UPPER 1u
/* nm/ns are face-node counts in {3,4,6,8}. core is Fortran column-major.
   Unused weight entries are zero. This payload owns values from one current
   springstiff invocation; geometry/history must never be regenerated from it. */
typedef struct CCXContactPacketV1 {
 uint32_t abi_version;
 int32_t nm;
 int32_t ns;
 uint32_t flags;
 double core[9];
 double wm[8];
 double ws[8];
} CCXContactPacketV1;
typedef CCXContactPacketV1 CCXContactPacket;
#ifdef __cplusplus
static_assert(sizeof(CCXContactPacketV1)==216,"contact packet ABI size");
static_assert(offsetof(CCXContactPacketV1,core)==16,"contact packet core offset");
static_assert(offsetof(CCXContactPacketV1,wm)==88,"contact packet master offset");
static_assert(offsetof(CCXContactPacketV1,ws)==152,"contact packet slave offset");
extern "C" {
#endif
/* Copy the original Fortran shp(7,9) row 4 and fpu(3,3). Reject unsupported
   dimensions/flags before changing out. No arithmetic or history updates. */
int ccx_contact_packet_make_v1(CCXContactPacketV1*out,int nm,int ns,
 const double*shpm,const double*shps,const double*core,uint32_t flags);
int ccx_contact_packet_valid_v1(const CCXContactPacketV1*p);
int ccx_contact_packet_finite_v1(const CCXContactPacketV1*p);
/* Writes only active 3*(nm+ns) square within the Fortran s(60,60) buffer.
   Outside entries remain unchanged. Integer metadata is validated before any
   write; CPU fallback intentionally preserves ordinary IEEE propagation. */
int ccx_contact_packet_expand_v1(const CCXContactPacketV1*p,double*s60);
/* Caller must first validate packet and active row/column bounds. */
double ccx_contact_packet_value_v1(const CCXContactPacketV1*p,int row,int col);
#ifdef __cplusplus
}
#endif
#endif
