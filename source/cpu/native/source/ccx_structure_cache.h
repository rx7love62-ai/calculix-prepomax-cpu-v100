#ifndef CCX_STRUCTURE_CACHE_H
#define CCX_STRUCTURE_CACHE_H
/* Exact, opt-in mastruct output cache. Include after CalculiX.h and the phase
 * profiler. Only the main thread calls this cache. It never owns solver arrays:
 * retained snapshots and each returned solver allocation are independent. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef CCX_SC_MALLOC
#define CCX_SC_MALLOC malloc
#endif
#ifndef CCX_SC_FREE
#define CCX_SC_FREE free
#endif

enum ccx_sc_key_index {
  SC_NK, SC_NE, SC_NKON, SC_NBOUN, SC_MT, SC_MI0, SC_MI1, SC_MI2,
  SC_NMETHOD, SC_IPERTURB0, SC_IPERTURB1, SC_ITHERMAL0, SC_ITHERMAL1,
  SC_NMPC, SC_ICASCADE, SC_IIT, SC_NETWORK, SC_MCS, SC_MORTAR,
  SC_NTIE, SC_NSLAVS, SC_IFACECOUNT, SC_ICONTACT, SC_NTRANS,
  SC_NE1D, SC_NE2D, SC_NFLOW, SC_NEF, SC_IPLAS, SC_NSTATE, SC_NUEL,
  SC_IREFINE, SC_REFINEMENT_REQUESTED, SC_RESTART0, SC_RESTART1,
  SC_NPROP, SC_ISENS, SC_NOBJECT, SC_IPRESTR, SC_ISOLVER, SC_IEXPL,
  SC_KEY_COUNT
};
enum { SC_PART_COUNT=8 };
struct ccx_sc_input {
  ITG key[SC_KEY_COUNT];
  const ITG *ipkon, *kon, *nodeboun, *ndirboun, *ikboun, *ilboun;
  const char *lakon, *typeboun;
};
struct ccx_sc_part { const void *data; size_t bytes; };
struct ccx_structure_cache {
  int configured, enabled, want_store;
  size_t limit, input_bytes, output_bytes, part_bytes[SC_PART_COUNT];
  size_t output_count[4];
  ITG key[SC_KEY_COUNT], neq[3], nzs[3];
  unsigned char *inputs;
  ITG *outputs;
  unsigned long hits, misses;
};

static double ccx_sc_now(void) {
  struct timespec ts;
  if(clock_gettime(CLOCK_MONOTONIC,&ts)) return 0.0;
  return (double)ts.tv_sec+1.e-9*(double)ts.tv_nsec;
}
static void ccx_sc_clear(struct ccx_structure_cache *c) {
  CCX_SC_FREE(c->inputs); CCX_SC_FREE(c->outputs);
  c->inputs=NULL; c->outputs=NULL;
  c->input_bytes=0; c->output_bytes=0;
  memset(c->part_bytes,0,sizeof(c->part_bytes));
  memset(c->output_count,0,sizeof(c->output_count));
}
static void ccx_sc_destroy(struct ccx_structure_cache *c) {
  ccx_sc_clear(c);
  memset(c,0,sizeof(*c));
}
static int ccx_sc_product(size_t a,size_t b,size_t *out) {
  if(b && a>SIZE_MAX/b) return 0;
  *out=a*b; return 1;
}
static int ccx_sc_add(size_t a,size_t b,size_t *out) {
  if(a>SIZE_MAX-b) return 0;
  *out=a+b; return 1;
}
static void ccx_sc_log(const struct ccx_structure_cache *c,
    const struct ccx_sc_input *a, ITG step, const char *event,
    const char *reason, double seconds, double compare_s, double restore_s) {
  fprintf(stderr,"[CCX-STRUCTURE] event=%s reason=%s step=%" ITGFORMAT
    " nk=%" ITGFORMAT " ne=%" ITGFORMAT
    " snapshot_bytes=%llu seconds=%.9f compare_s=%.9f restore_s=%.9f"
    " hits=%lu misses=%lu\n",event,reason,step,a->key[SC_NK],a->key[SC_NE],
    (unsigned long long)(c->input_bytes+c->output_bytes),seconds,
    compare_s,restore_s,c->hits,c->misses);
  fflush(stderr);
}
static void ccx_sc_configure(struct ccx_structure_cache *c) {
  const char *value; char *end; unsigned long long limit;
  if(c->configured) return;
  c->configured=1;
  c->limit=(size_t)1073741824; /* retained input + output, 1 GiB by default */
  value=getenv("CCX_STRUCTURE_REUSE");
  c->enabled=value && (!strcmp(value,"1") || !strcmp(value,"on") ||
    !strcmp(value,"ON") || !strcmp(value,"true") || !strcmp(value,"TRUE"));
  value=getenv("CCX_STRUCTURE_CACHE_BYTES");
  if(value && *value) {
    errno=0; end=NULL;
    limit=strtoull(value,&end,10);
    if(*value=='-' || errno || !end || *end || limit>SIZE_MAX) {
      c->enabled=0;
      fprintf(stderr,"[CCX-STRUCTURE] event=guard reason=invalid_cache_bytes\n");
    } else c->limit=(size_t)limit;
  }
}
/* All graph-affecting branches are excluded except ordinary linear C3D10.
 * The key includes the guard scalars as well, so later changes cannot hit. */
static const char *ccx_sc_scalar_guard(const struct ccx_sc_input *a) {
  const ITG *k=a->key;
  if(k[SC_NMETHOD]!=1 || k[SC_IPERTURB0]!=0 || k[SC_IPERTURB1]!=0 || k[SC_IEXPL]>1)
    return "not_linear_static";
  if(k[SC_ITHERMAL0]!=0 || k[SC_ITHERMAL1]!=0) return "thermal";
  if(k[SC_NMPC]!=0 || k[SC_ICASCADE]!=0 || k[SC_IIT]>=0) return "mpc_or_iteration";
  if(k[SC_NTIE]!=0 || k[SC_NSLAVS]!=0 || k[SC_IFACECOUNT]!=0 ||
     k[SC_ICONTACT]!=0 || k[SC_MORTAR]!=-2) return "contact_or_tie";
  if(k[SC_MCS]!=0 || k[SC_NTRANS]!=0) return "cyclic_or_transform";
  if(k[SC_NETWORK]!=0 || k[SC_NFLOW]!=0 || k[SC_NEF]!=0 ||
     k[SC_NE1D]!=0 || k[SC_NE2D]!=0 || k[SC_NUEL]!=0 || k[SC_NPROP]!=0)
    return "special_model";
  if(k[SC_IPLAS]!=0 || k[SC_NSTATE]!=0 || k[SC_IPRESTR]!=0)
    return "material_state";
  if(k[SC_IREFINE]!=0 || k[SC_REFINEMENT_REQUESTED]!=0 ||
     k[SC_RESTART0]!=0 || k[SC_RESTART1]!=0 || k[SC_ISENS]!=0 ||
     k[SC_NOBJECT]!=0) return "refinement_restart_or_design";
  if(k[SC_MT]!=4 || k[SC_MI1]!=3 || k[SC_MI0]!=4 || k[SC_MI2]!=1)
    return "dof_or_element_layout";
  if(k[SC_NK]<=0 || k[SC_NE]<=0 || k[SC_NKON]<=0 || k[SC_NBOUN]<0)
    return "empty_or_invalid_dimensions";
  return NULL;
}
static int ccx_sc_parts(const struct ccx_sc_input *a,
    struct ccx_sc_part p[SC_PART_COUNT],size_t *total) {
  size_t ne=(size_t)a->key[SC_NE],nk=(size_t)a->key[SC_NKON],
    nb=(size_t)a->key[SC_NBOUN],ie,ik,ib,cl,i;
  if(!ccx_sc_product(ne,sizeof(ITG),&ie) ||
     !ccx_sc_product(nk,sizeof(ITG),&ik) ||
     !ccx_sc_product(nb,sizeof(ITG),&ib) ||
     !ccx_sc_product(ne,8,&cl)) return 0;
  p[0]=(struct ccx_sc_part){a->ipkon,ie};
  p[1]=(struct ccx_sc_part){a->kon,ik};
  p[2]=(struct ccx_sc_part){a->lakon,cl};
  p[3]=(struct ccx_sc_part){a->nodeboun,ib};
  p[4]=(struct ccx_sc_part){a->ndirboun,ib};
  p[5]=(struct ccx_sc_part){a->typeboun,nb};
  p[6]=(struct ccx_sc_part){a->ikboun,ib};
  p[7]=(struct ccx_sc_part){a->ilboun,ib};
  *total=0;
  for(i=0;i<SC_PART_COUNT;i++)
    if((p[i].bytes && !p[i].data) || !ccx_sc_add(*total,p[i].bytes,total)) return 0;
  return 1;
}
static const char *ccx_sc_topology_guard(const struct ccx_sc_input *a) {
  ITG e,j,nb=a->key[SC_NBOUN];
  for(e=0;e<a->key[SC_NE];e++) {
    if(memcmp(a->lakon+(size_t)e*8,"C3D10   ",8)) return "not_plain_c3d10";
    if(a->ipkon[e]<0 || (size_t)a->ipkon[e]+10>(size_t)a->key[SC_NKON])
      return "inactive_or_invalid_element";
    for(j=0;j<10;j++) {
      ITG node=a->kon[(size_t)a->ipkon[e]+j];
      if(node<1 || node>a->key[SC_NK]) return "invalid_connectivity";
    }
  }
  for(j=0;j<nb;j++) {
    if(a->nodeboun[j]<1 || a->nodeboun[j]>a->key[SC_NK] ||
       a->ndirboun[j]<1 || a->ndirboun[j]>3 || a->typeboun[j]=='F')
      return "unsupported_spc";
  }
  return NULL;
}
static int ccx_sc_restore(struct ccx_structure_cache *c,ITG **nactdof,
    ITG **icol,ITG **jq,ITG **irow,ITG neq[3],ITG nzs[3]) {
  CCX_PROFILE_SCOPE("structure_cache_restore");
  ITG *v[4]={NULL,NULL,NULL,NULL}; size_t i,offset=0;
  /* Do not overwrite caller pointers until all allocations succeed. They may
   * still contain freed addresses from the preceding normal step cleanup. */
  for(i=0;i<4;i++) {
    size_t bytes=c->output_count[i]*sizeof(ITG);
    if(bytes) {
      v[i]=(ITG *)CCX_SC_MALLOC(bytes);
      if(!v[i]) {size_t j;for(j=0;j<4;j++)CCX_SC_FREE(v[j]);return 0;}
      memcpy(v[i],c->outputs+offset,bytes);
    }
    offset+=c->output_count[i];
  }
  *nactdof=v[0];*icol=v[1];*jq=v[2];*irow=v[3];
  memcpy(neq,c->neq,sizeof(c->neq));memcpy(nzs,c->nzs,sizeof(c->nzs));
  return 1;
}
static int ccx_sc_try(struct ccx_structure_cache *c,const struct ccx_sc_input *a,
    ITG step,ITG **nactdof,ITG **icol,ITG **jq,ITG **irow,ITG neq[3],ITG nzs[3]) {
  CCX_PROFILE_SCOPE("structure_cache_lookup");
  struct ccx_sc_part p[SC_PART_COUNT];size_t total=0,i,offset=0;
  double start=ccx_sc_now(),compared,restored;
  const char *reason=NULL;int same=0;
  ccx_sc_configure(c);c->want_store=0;
  if(!c->enabled) {ccx_sc_clear(c);ccx_sc_log(c,a,step,"guard","disabled",ccx_sc_now()-start,0,0);return 0;}
  reason=ccx_sc_scalar_guard(a);
  if(!reason && !ccx_sc_parts(a,p,&total)) reason="invalid_input_size";
  if(reason) {ccx_sc_clear(c);ccx_sc_log(c,a,step,"guard",reason,ccx_sc_now()-start,0,0);return 0;}
  same=c->inputs && c->outputs && total==c->input_bytes &&
    !memcmp(c->key,a->key,sizeof(c->key));
  if(same) for(i=0;i<SC_PART_COUNT;i++) {
    if(p[i].bytes!=c->part_bytes[i] ||
       (p[i].bytes && memcmp(c->inputs+offset,p[i].data,p[i].bytes))) {same=0;break;}
    offset+=p[i].bytes;
  }
  compared=ccx_sc_now();
  if(same) {
    if(ccx_sc_restore(c,nactdof,icol,jq,irow,neq,nzs)) {
      restored=ccx_sc_now();++c->hits;
      ccx_sc_log(c,a,step,"hit","exact_snapshot",restored-start,compared-start,restored-compared);
      printf(" Reusing the exact structure of the matrix:\n");
      printf(" number of equations\n %" ITGFORMAT "\n",neq[1]);
      printf(" number of nonzero lower triangular matrix elements\n %" ITGFORMAT "\n\n",nzs[1]);
      return 1;
    }
    ccx_sc_clear(c);
    ccx_sc_log(c,a,step,"guard","restore_allocation_failed",ccx_sc_now()-start,compared-start,ccx_sc_now()-compared);
    return 0;
  }
  reason=c->inputs ? "input_changed" : "empty";
  ccx_sc_clear(c);
  {const char *guard=ccx_sc_topology_guard(a);
   if(guard) {ccx_sc_log(c,a,step,"guard",guard,ccx_sc_now()-start,compared-start,0);return 0;}}
  c->want_store=1;++c->misses;
  ccx_sc_log(c,a,step,"miss",reason,ccx_sc_now()-start,compared-start,0);
  return 0;
}
static void ccx_sc_store(struct ccx_structure_cache *c,const struct ccx_sc_input *a,
    ITG step,const ITG *nactdof,const ITG *icol,const ITG *jq,const ITG *irow,
    const ITG neq[3],const ITG nzs[3]) {
  CCX_PROFILE_SCOPE("structure_cache_store");
  struct ccx_sc_part p[SC_PART_COUNT];
  const ITG *out[4]={nactdof,icol,jq,irow};
  size_t input_bytes=0,words=0,bytes=0,total=0,counts[4],i,offset=0;
  unsigned char *input_copy=NULL;ITG *output_copy=NULL;
  const char *failure=NULL;double start=ccx_sc_now();
  if(!c->want_store) return;
  c->want_store=0;
  if(!ccx_sc_parts(a,p,&input_bytes) ||
     !ccx_sc_product((size_t)a->key[SC_MT],(size_t)a->key[SC_NK],&counts[0]))
    failure="snapshot_overflow";
  if(!failure) {
    counts[1]=counts[0];
    if(!ccx_sc_add(counts[0],1,&counts[2]) || nzs[2]<0) failure="snapshot_overflow";
    counts[3]=(size_t)nzs[2];
  }
  if(!failure && (neq[0]<=0 || neq[0]!=neq[1] || neq[1]!=neq[2] ||
     (size_t)neq[1]>counts[0] || nzs[0]!=nzs[1] || nzs[1]!=nzs[2]))
    failure="unexpected_mastruct_output";
  if(!failure) for(i=0;i<4;i++) {
    if((counts[i] && !out[i]) || !ccx_sc_add(words,counts[i],&words)) {
      failure="invalid_output_size";break;
    }
  }
  if(!failure && (!ccx_sc_product(words,sizeof(ITG),&bytes) ||
     !ccx_sc_add(input_bytes,bytes,&total))) failure="snapshot_overflow";
  if(!failure && total>c->limit) failure="snapshot_capacity";
  if(!failure) {
    input_copy=(unsigned char *)CCX_SC_MALLOC(input_bytes);
    output_copy=(ITG *)CCX_SC_MALLOC(bytes);
    if(!input_copy || !output_copy) failure="snapshot_allocation_failed";
  }
  if(failure) {
    CCX_SC_FREE(input_copy);CCX_SC_FREE(output_copy);ccx_sc_clear(c);
    ccx_sc_log(c,a,step,"guard",failure,ccx_sc_now()-start,0,0);return;
  }
  for(i=0;i<SC_PART_COUNT;i++) {
    if(p[i].bytes) memcpy(input_copy+offset,p[i].data,p[i].bytes);
    offset+=p[i].bytes;c->part_bytes[i]=p[i].bytes;
  }
  offset=0;
  for(i=0;i<4;i++) {
    if(counts[i]) memcpy(output_copy+offset,out[i],counts[i]*sizeof(ITG));
    offset+=counts[i];c->output_count[i]=counts[i];
  }
  c->inputs=input_copy;c->outputs=output_copy;
  c->input_bytes=input_bytes;c->output_bytes=bytes;
  memcpy(c->key,a->key,sizeof(c->key));memcpy(c->neq,neq,sizeof(c->neq));memcpy(c->nzs,nzs,sizeof(c->nzs));
  ccx_sc_log(c,a,step,"stored","exact_snapshot",ccx_sc_now()-start,0,0);
}
#endif
