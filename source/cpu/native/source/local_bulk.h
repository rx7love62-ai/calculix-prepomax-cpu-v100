/* Immutable symmetric solid contribution only. Geometry, integration-point
   tangents, numbered DOFs, constraint layout, graph and connectivity are
   compared byte for byte. No pointer, hash or norm is an identity test.
   The guard is limited to small-strain, isotropic, mechanical solids with
   no mass, MPC or distributed force assembly. All contact terms are fresh. */
typedef struct { unsigned char *data; size_t key,total; int ready; } BulkCopy;
static BulkCopy bulk_copy;
static int local_solid(int nk,int ne,int n,int z,const int *mi,const int *off,
 const int *kon,const char *type,const int *act,const double *co,const int *mat,
 const int *nel,const double *tangent,const int *col,const int *ptr,const int *row,
 double *diag,double *lower,int asym,int perturb,int rule,int workers,int step){
 const char *limit=getenv("CCX_STRUCTURE_CACHE_BYTES");
 if(!limit||sizeof(ITG)!=4||nk<=0||nk>=INT_MAX/4||ne<=0||ne>INT_MAX/32||
    mi[0]<1||mi[0]>27||mi[1]!=3||mi[2]!=1||n<=0||n>3*nk||z<=0||z>=INT_MAX||
    !tangent||!co||!off||!type||!mat||!nel||!row||!col||!ptr||!diag||!lower||
    !kon||!act||ptr[0]!=1||ptr[n]!=z+1||fegetround()!=FE_TONEAREST)return 0;
 size_t cap=strtoull(limit,NULL,10)/2;
 if(cap>320ULL*1048576)cap=320ULL*1048576;
 size_t clen=0;
 for(int j=0;j<ne;j++){
   const char *s=type+8ULL*j;
   int nodes=!memcmp(s,"C3D20   ",8)?20:!memcmp(s,"C3D10   ",8)?10:
      !memcmp(s,"C3D8    ",8)?8:!memcmp(s,"C3D4    ",8)?4:
      !memcmp(s,"C3D6    ",8)?6:!memcmp(s,"C3D15   ",8)?15:0;
   if(!nodes||mat[j]<1||nel[2ULL*(mat[j]-1)]!=2||off[j]<0||(size_t)off[j]!=clen)return 0;
   clen+=nodes;
 }
 int info[]={nk,ne,n,z,mi[0],asym,perturb,rule,workers,step};
 const void *parts[]={info,off,kon,type,act,co,mat,tangent,col,ptr,row};
 const size_t sizes[]={sizeof(info),4ULL*ne,4*clen,8ULL*ne,16ULL*nk,24ULL*nk,4ULL*ne,216ULL*mi[0]*ne,4ULL*n,4ULL*(n+1),4ULL*z};
 size_t key=0;
 for(int j=0;j<11;j++)key+=sizes[j];
 size_t total=key+8ULL*n+8ULL*z;
 if(total>cap)return 0;
 int match=bulk_copy.ready&&bulk_copy.total==total&&bulk_copy.key==key;
 size_t at=0;
 for(int j=0;j<11&&match;j++){
   if(memcmp(bulk_copy.data+at,parts[j],sizes[j]))match=0;
   at+=sizes[j];
 }
 if(match){
   memcpy(diag,bulk_copy.data+key,8ULL*n);
   memcpy(lower,bulk_copy.data+key+8ULL*n,8ULL*z);
   return 1;
 }
 bulk_copy.ready=0;
 if(bulk_copy.total!=total){
   free(bulk_copy.data);bulk_copy.data=malloc(total);
   bulk_copy.total=bulk_copy.data?total:0;
   if(!bulk_copy.data)return 0;
 }
 bulk_copy.key=key;at=0;
 for(int j=0;j<11;j++){memcpy(bulk_copy.data+at,parts[j],sizes[j]);at+=sizes[j];}
 return -1;
}
static void save_solid(double *diag,double *lower,int n,int z){
 memcpy(bulk_copy.data+bulk_copy.key,diag,8ULL*n);
 memcpy(bulk_copy.data+bulk_copy.key+8ULL*n,lower,8ULL*z);
 bulk_copy.ready=1;
}
