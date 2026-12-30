#ifndef CCX_EXACT_SNAPSHOT_H
#define CCX_EXACT_SNAPSHOT_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { CCX_SNAPSHOT_PARTS=16 };
struct ccx_snapshot_part { const void *data; size_t bytes; };
struct ccx_snapshot { unsigned count; size_t bytes,sizes[CCX_SNAPSHOT_PARTS]; unsigned char *data; };
static inline void ccx_snapshot_clear(struct ccx_snapshot *s){free(s->data);memset(s,0,sizeof(*s));}
static inline int ccx_snapshot_equal(const struct ccx_snapshot *s,const struct ccx_snapshot_part *p,unsigned n){
 size_t offset=0;unsigned i;
 if(!s->data||n!=s->count||n>CCX_SNAPSHOT_PARTS)return 0;
 for(i=0;i<n;++i){
  if(p[i].bytes!=s->sizes[i]||(p[i].bytes&&!p[i].data))return 0;
  if(p[i].bytes&&memcmp(s->data+offset,p[i].data,p[i].bytes))return 0;
  offset+=p[i].bytes;
 }
 return offset==s->bytes;
}
static inline int ccx_snapshot_set(struct ccx_snapshot *s,const struct ccx_snapshot_part *p,unsigned n,size_t limit){
 struct ccx_snapshot next={0};size_t total=0,offset=0;unsigned i;
 if(!n||n>CCX_SNAPSHOT_PARTS)return 0;
 for(i=0;i<n;++i){
  if((p[i].bytes&&!p[i].data)||p[i].bytes>SIZE_MAX-total)return 0;
  total+=p[i].bytes;next.sizes[i]=p[i].bytes;
 }
 if(!total||total>limit)return 0;
 next.data=(unsigned char*)malloc(total);if(!next.data)return 0;
 for(i=0;i<n;++i){if(p[i].bytes)memcpy(next.data+offset,p[i].data,p[i].bytes);offset+=p[i].bytes;}
 next.count=n;next.bytes=total;ccx_snapshot_clear(s);*s=next;return 1;
}
#endif
