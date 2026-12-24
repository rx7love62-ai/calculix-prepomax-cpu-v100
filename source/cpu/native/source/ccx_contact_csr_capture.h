#ifndef CCX_CONTACT_CSR_CAPTURE_H
#define CCX_CONTACT_CSR_CAPTURE_H
/* Capture the native two-triangle matrix after the original contact addition,
 * for CPU-only CSR refresh replay. Never triggers a factorization. */
static void ccx_contact_csr_capture(const double *ad,const double *au,int n,
    const int *icol,const int *irow,const int *jq,int nz,int stride) {
    static int done=0;const char *path=getenv("CCX_CONTACT_CSR_CAPTURE");
    if(done||!path||!*path)return;done=1;
    int fd=_open(path,_O_WRONLY|_O_CREAT|_O_EXCL|_O_BINARY,_S_IREAD|_S_IWRITE);
    if(fd<0)exit(86);FILE *f=_fdopen(fd,"wb");if(!f)exit(86);
    int32_t dims[3]={n,nz,stride};
    #define CCX_CR_WRITE(p,k,s) do {if(fwrite((p),(s),(k),f)!=(size_t)(k))exit(86);}while(0)
    CCX_CR_WRITE("CCXCSR12",8,1);CCX_CR_WRITE(dims,3,4);
    CCX_CR_WRITE(icol,n,4);CCX_CR_WRITE(irow,nz,4);CCX_CR_WRITE(jq,(size_t)n+1,4);
    CCX_CR_WRITE(ad,n,8);CCX_CR_WRITE(au,(size_t)stride+nz,8);
    #undef CCX_CR_WRITE
    if(fclose(f))exit(86);
    fprintf(stderr,"[CCX-contact-csr-capture] complete=1 n=%d nz=%d stride=%d\n",n,nz,stride);
}
#endif
