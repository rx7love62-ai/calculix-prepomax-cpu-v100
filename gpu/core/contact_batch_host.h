#ifndef CCX_CONTACT_BATCH_HOST_H
#define CCX_CONTACT_BATCH_HOST_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void ccx_contact_batch_prepare(int allowed,int nk,int ne,int ne0,const int *ipkon,
 const int *kon,const char *lakon,int neq,int lower,int offset,const int *jq,
 const int *irow,int workers,const int *first,const int *last,
 const unsigned char *diag_mask,size_t diag_blocks,const unsigned char *au_mask,
 size_t au_blocks,double *private_d,double *private_u);
void ccx_contact_batch_worker_begin(int worker);
void ccx_contact_batch_flush(void);
#ifdef __cplusplus
}
#endif
#endif
