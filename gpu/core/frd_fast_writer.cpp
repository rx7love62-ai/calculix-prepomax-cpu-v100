/* Bounded exact-format ASCII FRD output for ordinary complete nodal fields.
 * GPL-2.0-or-later, matching the surrounding CalculiX interface.
 * std::to_chars uses the existing GCC libstdc++ Ryu printf implementation.
 * All values retain the original (double)(float) conversion and precision.
 */
#include "frd_fast_writer.h"
#include <cfenv>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

namespace {
constexpr size_t block_bytes = 1024 * 1024;

bool selected(ccx_frd_int value,ccx_frd_int all,ccx_frd_int select) {
    if(!all) {
        if(select==1)return value>0;
        if(select==-1)return value<0;
        return value!=0;
    }
    if(select==1)return value>=0;
    if(select==-1)return value<=0;
    return true;
}

[[noreturn]] void write_failure() {
    std::fprintf(stderr,"[CCX-FRD] fatal: ASCII frame write or format failed\n");
    std::fflush(stderr);
    std::exit(222);
}

void flush_block(FILE *stream,const char *data,size_t bytes) {
    if(bytes&&std::fwrite(data,1,bytes,stream)!=bytes)write_failure();
}

/* This helper is also exercised directly by the standalone regression test.
 * Precision 5 means five digits after the decimal point in scientific form,
 * as in printf("%12.5E", (double)(float)value), not shortest conversion.
 */
bool format_value(double value,char *out) {
    char text[64];
    const double promoted=static_cast<double>(static_cast<float>(value));
    const auto result=std::to_chars(text,text+sizeof(text),promoted,
        std::chars_format::scientific,5);
    if(result.ec!=std::errc())return false;
    const size_t length=static_cast<size_t>(result.ptr-text);
    if(length>12)return false;
    const size_t padding=12-length;
    std::memset(out,' ',padding);
    for(size_t j=0;j<length;++j)out[padding+j]=text[j]=='e'?'E':text[j];
    return true;
}
}

extern "C" int ccx_frd_fast_select(FILE *stream,ccx_frd_int nk,
    const ccx_frd_int *inum,const char *m1,const char *m3,
    ccx_frd_int ioutall,ccx_frd_int iselect,ccx_frd_int ncomp,
    const ccx_frd_int *ifield,const ccx_frd_int *icomp,
    const ccx_frd_int *nfield,const double *field1,const double *field2) {
    const char *enabled=std::getenv("CCX_FAST_FRD");
    if(!enabled||std::strcmp(enabled,"1")||!stream||nk<0||!inum||
       !m1||!m3||!ifield||!icomp||!nfield||ncomp<1||ncomp>6)return 0;
    if(std::fegetround()!=FE_TONEAREST)return 0;
    const lconv *locale=std::localeconv();
    if(!locale||!locale->decimal_point||
       std::strcmp(locale->decimal_point,"."))return 0;
    const size_t m1_length=std::strlen(m1),m3_length=std::strlen(m3);
    if(m1_length>3||m3_length>3||
       static_cast<unsigned long long>(nk)>9999999999ULL)return 0;
    const double *fields[6];size_t strides[6],offsets[6];
    for(ccx_frd_int j=0;j<ncomp;++j) {
        const int source=ifield[j]==1?0:1;
        if(nfield[source]<=0||icomp[j]<0||icomp[j]>=nfield[source])return 0;
        fields[j]=source?field2:field1;
        if(!fields[j])return 0;
        strides[j]=static_cast<size_t>(nfield[source]);
        offsets[j]=static_cast<size_t>(icomp[j]);
        if(static_cast<size_t>(nk)>
           std::numeric_limits<size_t>::max()/strides[j])return 0;
    }
    /* Decline the entire frame before any bytes are committed for special
     * values. This retains the platform's exact NaN/Inf spelling and flags.
     * The small extra sequential pass does not allocate a field-sized copy.
     */
    for(ccx_frd_int i=0;i<nk;++i) {
        if(!selected(inum[i],ioutall,iselect))continue;
        for(ccx_frd_int j=0;j<ncomp;++j)
            if(!std::isfinite(static_cast<float>(fields[j][
                static_cast<size_t>(i)*strides[j]+offsets[j]])))return 0;
    }
    std::unique_ptr<char[]> block(new(std::nothrow) char[block_bytes]);
    if(!block)return 0;
    size_t used=0,rows=0,total_bytes=0;
    const size_t row_bytes=14+12*static_cast<size_t>(ncomp);
    for(ccx_frd_int i=0;i<nk;++i) {
        if(!selected(inum[i],ioutall,iselect))continue;
        if(block_bytes-used<row_bytes) {
            flush_block(stream,block.get(),used);total_bytes+=used;used=0;
        }
        char *row=block.get()+used;
        std::memset(row,' ',13);
        std::memcpy(row+3-m1_length,m1,m1_length);
        char identifier[32];
        const auto id=std::to_chars(identifier,identifier+sizeof(identifier),i+1);
        const size_t id_length=static_cast<size_t>(id.ptr-identifier);
        if(id.ec!=std::errc()||id_length>10)write_failure();
        std::memcpy(row+13-id_length,identifier,id_length);
        for(ccx_frd_int j=0;j<ncomp;++j)
            if(!format_value(fields[j][static_cast<size_t>(i)*strides[j]+offsets[j]],
                             row+13+12*static_cast<size_t>(j)))write_failure();
        row[row_bytes-1]='\n';used+=row_bytes;++rows;
    }
    if(block_bytes-used<4) {
        flush_block(stream,block.get(),used);total_bytes+=used;used=0;
    }
    char *ending=block.get()+used;
    std::memset(ending,' ',3);
    std::memcpy(ending+3-m3_length,m3,m3_length);ending[3]='\n';used+=4;
    flush_block(stream,block.get(),used);total_bytes+=used;
    std::fprintf(stderr,"[CCX-FRD] mode=ryu_ascii nodes=%llu components=%d bytes=%llu block_bytes=%llu\n",
        static_cast<unsigned long long>(rows),static_cast<int>(ncomp),
        static_cast<unsigned long long>(total_bytes),
        static_cast<unsigned long long>(block_bytes));
    return 1;
}

extern "C" int ccx_frd_fast_tet_topology(FILE *stream,ccx_frd_int ne,
    ccx_frd_int mat_stride,const ccx_frd_int *ipkon,const ccx_frd_int *kon,
    const ccx_frd_int *ielmat,const char *lakon) {
    const char *enabled=std::getenv("CCX_FAST_FRD");
    if(!enabled||std::strcmp(enabled,"1")||!stream||ne<0||mat_stride<1||
       !ipkon||!kon||!ielmat||!lakon)return 0;
    if(static_cast<unsigned long long>(ne)>9999999999ULL)return 0;
    for(ccx_frd_int i=0;i<ne;++i) {
        if(std::memcmp(lakon+8*static_cast<size_t>(i),"C3D10   ",8)||ipkon[i]<0||
           ielmat[static_cast<size_t>(i)*mat_stride]<0||
           ielmat[static_cast<size_t>(i)*mat_stride]>99999)return 0;
        for(int j=0;j<10;++j)if(kon[static_cast<size_t>(ipkon[i])+j]<=0)return 0;
    }
    std::unique_ptr<char[]> block(new(std::nothrow) char[block_bytes]);
    if(!block)return 0;
    size_t used=0;
    auto integer=[](char *out,size_t width,ccx_frd_int value) {
        char tmp[32];auto r=std::to_chars(tmp,tmp+sizeof(tmp),value);
        size_t len=static_cast<size_t>(r.ptr-tmp);
        if(r.ec!=std::errc()||len>width)write_failure();
        std::memset(out,' ',width-len);std::memcpy(out+width-len,tmp,len);
    };
    for(ccx_frd_int i=0;i<ne;++i) {
        constexpr size_t record_bytes=133;
        if(block_bytes-used<record_bytes){flush_block(stream,block.get(),used);used=0;}
        char *r=block.get()+used;
        std::memcpy(r," -1",3);integer(r+3,10,i+1);
        std::memcpy(r+13,"    6    0",10);
        integer(r+23,5,ielmat[static_cast<size_t>(i)*mat_stride]);r[28]='\n';
        std::memcpy(r+29," -2",3);
        for(int j=0;j<10;++j)integer(r+32+10*j,10,kon[static_cast<size_t>(ipkon[i])+j]);
        r[132]='\n';used+=record_bytes;
    }
    flush_block(stream,block.get(),used);
    std::fprintf(stderr,"[CCX-FRD] mode=ryu_tet_topology elements=%d\n",static_cast<int>(ne));
    return 1;
}
