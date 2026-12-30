#ifndef CCX_BULK_MAP_KEY_H
#define CCX_BULK_MAP_KEY_H
#include "assembly_map.h"
#include "exact_snapshot.h"
/* Exact identity of the inputs consumed by ccx_am_build/GPU map, plus the
 * already-validated bulk element tags. Scope, material and numeric state are
 * revalidated before using this key. Contact-tail counts/tags are deliberately
 * absent: they do not participate in this symmetric pass's scatter map.
 * Current FULL CSC, FULL DOF array and original worker ranges remain exact.
 * This permits reuse of the integer map only, never stiffness/history values. */
enum { CCX_BULK_MAP_KEY_PARTS=10 };
struct ccx_bulk_map_key {
 uint64_t dims[7];
 struct ccx_snapshot_part part[CCX_BULK_MAP_KEY_PARTS];
};
static inline void ccx_bulk_map_key_init(struct ccx_bulk_map_key *k,
 const struct ccx_am_input *a,const char *lakon){
 k->dims[0]=a->ne;k->dims[1]=a->nk;k->dims[2]=a->count;k->dims[3]=a->neq;
 k->dims[4]=a->nz;k->dims[5]=a->nthreads;k->dims[6]=a->nkon;
 k->part[0]=(struct ccx_snapshot_part){k->dims,sizeof(k->dims)};
 k->part[1]=(struct ccx_snapshot_part){a->ids,(size_t)a->count*sizeof(int)};
 k->part[2]=(struct ccx_snapshot_part){a->ipkon,(size_t)a->ne*sizeof(int)};
 k->part[3]=(struct ccx_snapshot_part){a->kon,a->nkon*sizeof(int)};
 k->part[4]=(struct ccx_snapshot_part){a->nactdof,(size_t)a->nk*4*sizeof(int)};
 k->part[5]=(struct ccx_snapshot_part){a->jq,((size_t)a->neq+1)*sizeof(int)};
 k->part[6]=(struct ccx_snapshot_part){a->irow,((size_t)a->jq[a->neq]-1)*sizeof(int)};
 k->part[7]=(struct ccx_snapshot_part){a->neapar,(size_t)a->nthreads*sizeof(int)};
 k->part[8]=(struct ccx_snapshot_part){a->nebpar,(size_t)a->nthreads*sizeof(int)};
 k->part[9]=(struct ccx_snapshot_part){lakon,(size_t)a->ne*8};
}
#endif
