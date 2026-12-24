/* Called only on the full possible face-pair mesh AFTER totalcontact and
   cascade. Never keep live caller pointers. mastruct for static mechanics
   without MPCs uses the numbered DOFs, support nodes and element topology.
   Keep vector reinitialization and all load/history work in remastruct. */
typedef struct {
  unsigned char *key;
  size_t bytes;
  ITG *out;
  int dim,nz;
} LocalGraph;
static LocalGraph lg;
static void discard_graph(void){
  free(lg.key);free(lg.out);memset(&lg,0,sizeof(lg));
}
static int graph_check(int nk,int ne,int initial,int nkon,int nip,int nb,
  const ITG *offset,const ITG *conn,const char *type,const ITG *act,const ITG *bc,const ITG *dir,const char *btype,
  ITG *neq,ITG *nz,ITG *col,ITG *ptr,ITG **out,int first,int order,int perturb,int large,int matlayout){
  const char *lim=getenv("CCX_STRUCTURE_CACHE_BYTES");
  if(!lim||sizeof(ITG)!=4||nk<=0||nk>=INT_MAX/4||nb<0||initial<1||ne<initial||
     nip<0||nkon<1||ne-initial>nip||neq[1]<=0||neq[0]!=neq[1]||neq[2]!=neq[1]||
     neq[1]>3*nk||!act||!offset||!conn||!type||!ptr||!col||
     (nb&&(!bc||!dir||!btype)))return 0;
  const size_t cap=strtoull(lim,NULL,10);
  if(!cap||cap>1073741824ULL)return 0;
  /* Padding after the final spring is excluded. Its first word is its
     node count, followed by those nodes and three contact labels. */
  const size_t end=(size_t)nkon+22ULL*nip;
  size_t length=nkon;
  for(int j=0;j<ne;j++){
    const char *t=type+8ULL*j;
    if(j<initial){
      if(memcmp(t,"C3D4    ",8)&&memcmp(t,"C3D6    ",8)&&memcmp(t,"C3D8    ",8)&&
         memcmp(t,"C3D10   ",8)&&memcmp(t,"C3D15   ",8)&&memcmp(t,"C3D20   ",8))return 0;
    } else {
      if(memcmp(t,"ESPRNGC",7)||offset[j]<1||(size_t)offset[j]!=length+1||length>=end)return 0;
      int nodes=conn[length];
      if(nodes<2||nodes>18||length+4+nodes>end)return 0;
      length+=4+nodes;
    }
  }
  int info[]={nk,ne,initial,nkon,nip,nb,neq[1],first,order,perturb,large,matlayout};
  const void *part[]={info,offset,conn,type,act,bc,dir,btype};
  size_t sizes[]={sizeof(info),4ULL*ne,4ULL*length,8ULL*ne,16ULL*nk,4ULL*nb,4ULL*nb,(size_t)nb};
  size_t size=0;
  for(int i=0;i<8;i++)size+=sizes[i];
  if(size>=cap/2)return 0;
  int equal=lg.key&&lg.out&&lg.bytes==size&&lg.dim==neq[1];
  size_t at=0;
  for(int i=0;i<8&&equal;i++){
    if(sizes[i]&&memcmp(lg.key+at,part[i],sizes[i]))equal=0;
    at+=sizes[i];
  }
  if(equal){
    ITG *row=*out;
    RENEW(row,ITG,lg.nz);
    *out=row;
    memcpy(col,lg.out,4ULL*lg.dim);
    memcpy(ptr,lg.out+lg.dim,4ULL*(lg.dim+1));
    memcpy(row,lg.out+2ULL*lg.dim+1,4ULL*lg.nz);
    nz[0]=nz[1]=nz[2]=lg.nz;
    fprintf(stderr,"[CCX-LOCAL-GRAPH] restored=1 n=%d nz=%d candidate_contacts=%d key_bytes=%llu\n",
            lg.dim,lg.nz,ne-initial,(unsigned long long)size);
    return 1;
  }
  discard_graph();lg.key=malloc(size);
  if(!lg.key)return 0;
  at=0;
  for(int i=0;i<8;i++){if(sizes[i])memcpy(lg.key+at,part[i],sizes[i]);at+=sizes[i];}
  lg.bytes=size;lg.dim=neq[1];
  return -1;
}
static void graph_save(ITG *neq,ITG *nz,const ITG *col,const ITG *ptr,const ITG *row){
  const int n=lg.dim,z=nz[1];
  const size_t bytes=(2ULL*n+1+(size_t)z)*4;
  if(n<1||n!=neq[1]||neq[0]!=n||neq[2]!=n||!row||z<=0||nz[0]!=z||nz[2]!=z||
     ptr[0]!=1||ptr[n]!=z+1||bytes+lg.bytes>strtoull(getenv("CCX_STRUCTURE_CACHE_BYTES"),NULL,10)){
    discard_graph();return;
  }
  lg.out=malloc(bytes);if(!lg.out){discard_graph();return;}
  lg.nz=z;
  memcpy(lg.out,col,4ULL*n);
  memcpy(lg.out+n,ptr,4ULL*(n+1));
  memcpy(lg.out+2ULL*n+1,row,4ULL*z);
  fprintf(stderr,"[CCX-LOCAL-GRAPH] restored=0 n=%d nz=%d snapshot_bytes=%llu\n",n,z,(unsigned long long)(lg.bytes+bytes));
}
