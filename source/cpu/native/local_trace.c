/* Diagnostics of actual element tangents. Never a numerical reuse key.
   Workers own nonoverlapping element ranges. The parent compares membership
   after pthread_join and reports the element numbers in input numbering. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
typedef struct { unsigned char *data; int count; unsigned char seen,change,contact; } Elem;
typedef struct {Elem *e; int n;unsigned frame;unsigned long long used; } Trace;
static Trace trace[2],*active;
static unsigned long long cap;
static int nonsym;
void ccx_local_begin(int which,int n,int stiff){
    active=NULL;
    const char *flag=getenv("CCX_LOCAL_ELEMENTS");
    if(n<=0||stiff!=1||!flag||strcmp(flag,"1"))return;
    MEMORYSTATUSEX m={0};m.dwLength=sizeof(m);
    if(!GlobalMemoryStatusEx(&m))return;
    unsigned long long avail=m.ullAvailPhys<m.ullAvailPageFile?m.ullAvailPhys:m.ullAvailPageFile;
    if(avail<4096ULL*1048576)return;
    cap=avail/24;
    if(cap>256ULL*1048576)cap=256ULL*1048576;
    Trace *t=&trace[which];
    if((size_t)n*sizeof(Elem)>cap/3)return;
    if(t->n<n){
        Elem *p=realloc(t->e,(size_t)n*sizeof(Elem));if(!p)return;
        memset(p+t->n,0,(size_t)(n-t->n)*sizeof(Elem));t->e=p;t->n=n;
    }
    for(int i=0;i<t->n;i++)t->e[i].seen=t->e[i].change=0;
    t->frame++;active=t;nonsym=which;
}
void ccx_local_tag_(int *id,int *nodes,int *ndof,double *s,int *kon,char *type,size_t len){
    Trace *t=active;
    if(!t||*id<=0||*id>t->n||*nodes<1||*nodes>20||*ndof!=3||len!=8)return;
    int n=3*(*nodes);
    Elem *e=t->e+(*id-1);
    e->seen=1;e->contact=(type[0]=='E' && type[6]=='C');
    const int head=8+(*nodes)*4;
    const int bytes=head+8*(nonsym?n*n:n*(n+1)/2);
    if(e->count!=bytes){
        const int previous=e->count;
        if(previous){free(e->data);e->count=0;e->data=NULL;__atomic_fetch_sub(&t->used,(unsigned)previous,__ATOMIC_RELAXED);}
        if(__atomic_fetch_add(&t->used,(unsigned)bytes,__ATOMIC_RELAXED)+(unsigned)bytes>cap ||
           !(e->data=malloc((size_t)bytes))){
           __atomic_fetch_sub(&t->used,(unsigned)bytes,__ATOMIC_RELAXED);e->change=3;return;
        }
        e->count=bytes;e->change=2;
    }
    unsigned char *p=e->data;
    if(e->change==2 || memcmp(p,type,8) || memcmp(p+8,kon,(size_t)(head-8))){
        if(!e->change)e->change=1;
        memcpy(p,type,8);memcpy(p+8,kon,(size_t)(head-8));
    }
    p+=head;
    for(int col=0;col<n;col++){
        size_t bytes_col=(size_t)(nonsym?n:col+1)*8;
        const void *from=s+60*col;
        if(e->change==2||memcmp(p,from,bytes_col)){
            if(!e->change)e->change=1;
            memcpy(p,from,bytes_col);
        }
        p+=bytes_col;
    }
}
void ccx_local_end(void){
    Trace *t=active;if(!t)return;active=NULL;
    int changed=0,contact=0,added=0,removed=0,miss=0,same=0,limit=0;
    char ids[320]={0};
    for(int i=0;i<t->n;i++){
        Elem *e=t->e+i;
        if(!e->seen){
            if(!e->count)continue;
            t->used-=e->count;free(e->data);e->data=NULL;e->count=0;removed++;
        }else if(e->change==3){miss++;continue;}
        else if(e->change==0){same++;continue;}
        else if(e->change==2)added++;else changed++;
        if(e->contact)contact++;
        if(limit<16) {size_t l=strlen(ids);snprintf(ids+l,sizeof(ids)-l,"%s%d",limit?",":"",i+1);limit++;}
    }
    fprintf(stderr,"[CCX-LOCAL-ELEMENTS] pass=%s frame=%u changed=%d same=%d new=%d gone=%d contact_events=%d untracked=%d bytes=%llu first_ids=%s\n",
        nonsym?"asymmetric":"symmetric",t->frame,changed,same,added,removed,contact,miss,t->used,ids[0]?ids:"-");
}

void ccx_local_unchanged(int n){
    if(!active)return;
    for(int i=0;i<n && i<active->n;++i){
        active->e[i].seen=1;
        if(!active->e[i].count)active->e[i].change=3;
    }
}
