#include "contact_capture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

static int32_t dims[4];
static int captured;
static char capture_directory[4096];
static void fail(const char *why) {
    fprintf(stderr,"[CCX-contact-capture] error=%s\n",why); fflush(stderr); exit(86);
}
static FILE *create_file(const char *suffix) {
    char path[4352];
    if (snprintf(path,sizeof(path),"%s/%s",capture_directory,suffix)>=(int)sizeof(path)) fail("path_length");
    FILE *f=fopen(path,"wbx");
    if(!f) fail("create_exclusive_failed");
    return f;
}
static void put(FILE *f,const void *p,size_t width,uint64_t count) {
    if(count>SIZE_MAX/width || (count && !p)) fail("invalid_array");
    if(count && fwrite(p,width,(size_t)count,f)!=(size_t)count) fail("write_failed");
}
void ccx_contact_capture_dimensions(int32_t nk,int32_t ne,int32_t nkon,int32_t nf) {
    dims[0]=nk;dims[1]=ne;dims[2]=nkon;dims[3]=nf;
}
void ccx_contact_capture_input(int32_t ntie,int32_t ncont,
    const int32_t *mi,const char *tieset,const int32_t *itietri,
    const int32_t *itiefac,const int32_t *ipkon,const int32_t *kon,
    const char *lakon,const int32_t *koncont,const double *co,
    const double *vold,const double *cg,const double *straight,
    const int32_t *islavsurf,const int32_t *imastop,
    const int32_t *ipe,const int32_t *ime) {
    const char *directory=getenv("CCX_CONTACT_CAPTURE_DIR");
    if(!directory || !*directory || captured) return;
    if(sizeof(int32_t)!=4 || sizeof(double)!=8 || strlen(directory)>=sizeof(capture_directory)) fail("unsupported_abi_or_path");
    for(int k=0;k<4;k++) if(dims[k]<1) fail("dimensions_not_initialized");
    if(ntie<1 || ncont<1 || mi[0]<1 || mi[1]<3 || mi[2]<1) fail("invalid_dimensions");
    memcpy(capture_directory,directory,strlen(directory)+1);
    /* inicont shrinks ime to the actual linked edge count. Never read the
       original 12*ncont allocation after that shrink. */
    int32_t maxedge=0;
    for(int32_t node=0;node<dims[0];node++) {
        int32_t edge=ipe[node];int64_t visited=0;
        while(edge) {
            if(edge<1 || (int64_t)edge>3LL*ncont || ++visited>3LL*ncont) fail("invalid_edge_chain");
            if(edge>maxedge) maxedge=edge;
            edge=ime[4LL*(edge-1)+3];
        }
    }
    int64_t h[10]={dims[0],dims[1],dims[2],ntie,ncont,dims[3],maxedge,mi[0],mi[1],mi[2]};
    FILE *f=create_file("contact_input.bin");
    put(f,"CCXCTI01",1,8);put(f,h,8,10);
    put(f,tieset,1,243ULL*ntie);put(f,itietri,4,2ULL*ntie);put(f,itiefac,4,2ULL*ntie);
    put(f,ipkon,4,dims[1]);put(f,kon,4,dims[2]);put(f,lakon,1,8ULL*dims[1]);
    put(f,koncont,4,4ULL*ncont);put(f,co,8,3ULL*dims[0]);
    put(f,vold,8,(uint64_t)(mi[1]+1)*dims[0]);put(f,cg,8,3ULL*ncont);
    put(f,straight,8,16ULL*ncont);put(f,islavsurf,4,2ULL*(dims[3]+1));
    put(f,imastop,4,3ULL*ncont);put(f,ipe,4,dims[0]);put(f,ime,4,4ULL*maxedge);
    if(fclose(f)) fail("close_failed");
    captured=1;
    fprintf(stderr,"[CCX-contact-capture] input_saved=1 nodes=%d faces=%d triangles=%d edge_records=%d\n",dims[0],dims[3],ncont,maxedge);
    fflush(stderr);
    const char *mode=getenv("CCX_CONTACT_CAPTURE_MODE");
    if(mode && strcmp(mode,"input-only")==0) exit(85);
    if(mode && strcmp(mode,"continue")!=0) fail("invalid_capture_mode");
}
void ccx_contact_capture_expected(int32_t nintpoint,const int32_t *islavsurf,
                                  const double *pslavsurf) {
    if(captured!=1) return;
    if(nintpoint<0) fail("negative_output_count");
    FILE *f=create_file("contact_expected.bin");
    int64_t h[2]={dims[3],nintpoint};put(f,"CCXCTO01",1,8);put(f,h,8,2);
    put(f,islavsurf,4,2ULL*(dims[3]+1));put(f,pslavsurf,8,3ULL*nintpoint);
    if(fclose(f)) fail("expected_close_failed");
    captured=2;
    fprintf(stderr,"[CCX-contact-capture] expected_saved=1 points=%d\n",nintpoint);fflush(stderr);
}
