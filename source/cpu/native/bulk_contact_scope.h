#ifndef CCX_BULK_CONTACT_SCOPE_H
#define CCX_BULK_CONTACT_SCOPE_H
/* Scope-only decision. No numerical or output mutations. The existing
 * symmetric bulk pass is followed by unchanged CPU upper-copy and contact
 * asymmetric addition. Optional extension requires complete bulk coverage. */
static int ccx_bulk_contact_scope(const struct ccx_element_inputs *a,
 const struct ccx_assembly_inputs *g,int enabled){
 int e,n,d;
 if(!a||!g)return 0;
 if(g->nasym==0)return g->element_limit==a->ne;
 if(!enabled||g->nasym!=1||a->ne0<=0||a->ne<a->ne0||
    g->element_limit!=a->ne0||a->nk<=0||a->mi1!=3||a->ithermal!=0||
    !a->ipkon||!a->lakon||!g->nactdof)return 0;
 /* The symmetric worker partition stops at ne0; all active trailing entries
  * must be contact springs handled only by mafillsmas. Inactive tail entries
  * can be skipped exactly as in the original CPU path. */
 for(e=a->ne0;e<a->ne;++e)
  if(a->ipkon[e]>=0&&memcmp(a->lakon+(size_t)e*8,"ESPRNGC",7))return 0;
 /* Conservative whole-node MPC guard, including contact-only nodes. Existing
  * map builder also independently rejects odd negative DOFs in the bulk. */
 for(n=0;n<a->nk;++n)for(d=1;d<=3;++d){int v=g->nactdof[(size_t)n*4+d];
  if(v<0&&v%2)return 0;
 }
 return 1;
}
#endif
