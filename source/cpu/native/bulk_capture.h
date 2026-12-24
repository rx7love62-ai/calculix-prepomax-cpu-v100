#ifndef CCX_BULK_CAPTURE_H
#define CCX_BULK_CAPTURE_H
/* Private opt-in replay capture. All arrays use their runtime binary values;
 * source inputs are never rewritten. CREATE_NEW prevents accidental overwrite.
 * Capture implies old GPU-Ke -> CPU-scatter path for this one analysis. */
static void ccx_bulk_capture_write(HANDLE file,const void *ptr,size_t bytes){
 const unsigned char *p=ptr;
 while(bytes){DWORD part=bytes>UINT32_C(67108864)?UINT32_C(67108864):(DWORD)bytes,written=0;
  if(!WriteFile(file,p,part,&written,NULL)||written!=part)fail("bulk capture write failed");p+=part;bytes-=part;}
}
static void ccx_bulk_capture(const struct ccx_element_inputs *a,const double *co,
 const double *u,const double *stress,const double *young,const double *poisson){
 static int done=0;wchar_t path[32768];DWORD len;HANDLE file;const struct ccx_assembly_inputs *g=a->assembly;
 uint32_t h[32]={0};size_t nkon=0;int e;
 if(done)return;
 len=GetEnvironmentVariableW(L"CCX_BULK_ASSEMBLY_CAPTURE",path,32768);if(!len)return;
 if(len>=32700||!absolute_path(path))fail("CCX_BULK_ASSEMBLY_CAPTURE must be a short absolute path");
 if(!g||g->nasym!=1)return; /* Wait for the first asymmetric contact pass. */
 if(!ccx_bulk_contact_scope(a,g,1)||b.invalid||b.count!=b.eligible||!b.values||b.global_ready)
  fail("bulk capture requires valid mechanical contact bulk and original scatter path");
 for(e=0;e<b.bulk;++e)if(a->ipkon[e]>=0){size_t end=(size_t)a->ipkon[e]+10;if(end>nkon)nkon=end;}
 if(nkon>INT_MAX||g->nz<0||g->neq<1||g->threads<1||!g->jq||
    g->jq[g->neq]<1||g->jq[g->neq]-1>g->nz)fail("bulk capture index limit");
 for(e=0;e<b.count;++e)if(b.status[e])fail("bulk capture invalid GPU Ke");
 h[0]=1;h[1]=a->ne;h[2]=a->ne0;h[3]=a->nk;h[4]=b.count;h[5]=g->neq;h[6]=g->nz;h[7]=g->threads;
 h[8]=(uint32_t)nkon;h[9]=g->jq[g->neq]-1;h[10]=g->nasym;h[11]=g->element_limit;
 h[12]=a->iperturb0;h[13]=a->iperturb1;h[14]=a->mi0;h[15]=a->mi1;h[16]=a->mi2;
 file=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
 if(file==INVALID_HANDLE_VALUE)fail("bulk capture CREATE_NEW failed");
 ccx_bulk_capture_write(file,"CCXBULK1",8);ccx_bulk_capture_write(file,h,sizeof h);
 ccx_bulk_capture_write(file,b.ids,(size_t)b.count*4);
 ccx_bulk_capture_write(file,a->ipkon,(size_t)a->ne*4);
 ccx_bulk_capture_write(file,a->lakon,(size_t)a->ne*8);
 ccx_bulk_capture_write(file,a->kon,nkon*4);
 ccx_bulk_capture_write(file,g->nactdof,(size_t)a->nk*16);
 ccx_bulk_capture_write(file,g->jq,((size_t)g->neq+1)*4);
 ccx_bulk_capture_write(file,g->irow,(size_t)h[9]*4);
 ccx_bulk_capture_write(file,g->nea,(size_t)g->threads*4);ccx_bulk_capture_write(file,g->neb,(size_t)g->threads*4);
 ccx_bulk_capture_write(file,co,(size_t)b.count*30*8);ccx_bulk_capture_write(file,u,(size_t)b.count*30*8);
 ccx_bulk_capture_write(file,stress,(size_t)b.count*24*8);ccx_bulk_capture_write(file,young,(size_t)b.count*4*8);
 ccx_bulk_capture_write(file,poisson,(size_t)b.count*4*8);ccx_bulk_capture_write(file,b.nlgeom,(size_t)b.count*4);
 ccx_bulk_capture_write(file,b.values,(size_t)b.count*465*8);
 if(!CloseHandle(file))fail("bulk capture close failed");done=1;
 fprintf(stderr,"[CCX-bulk-capture] complete=1 elements=%d total_elements=%d nodes=%d neq=%d nz=%d used=%u threads=%d scope=packed_and_original_scatter_ke\n",b.count,a->ne,a->nk,g->neq,g->nz,h[9],g->threads);
}
#endif
