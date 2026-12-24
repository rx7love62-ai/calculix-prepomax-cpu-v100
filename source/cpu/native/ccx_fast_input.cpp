// CalculiX input acceleration. Numerical semantics are scoped to I10/F20.0.
// Unsupported forms retain the original gfortran internal READ and IOSTAT.
// Opt-in CCX_FAST_INPUT=1. No numerical approximation or precision change.
#include <charconv>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <system_error>

extern "C" {
void ccx_original_i10_(const char*, int*, int*, size_t);
void ccx_original_f20_(const char*, double*, int*, size_t);
}
namespace {
struct Counts { uint64_t integer=0, integer_fallback=0, real=0,
    real_cache=0, real_fallback=0, split=0, split_fallback=0; } counts;
void report() {
    std::fprintf(stderr,"[CCX-fast-input] i10_fast=%llu i10_fallback=%llu "
        "f20_fast=%llu f20_cache=%llu f20_fallback=%llu split_fast=%llu "
        "split_fallback=%llu\n",(unsigned long long)counts.integer,
        (unsigned long long)counts.integer_fallback,(unsigned long long)counts.real,
        (unsigned long long)counts.real_cache,(unsigned long long)counts.real_fallback,
        (unsigned long long)counts.split,(unsigned long long)counts.split_fallback);
}
bool enabled() {
    static const bool active=[](){ const char* s=std::getenv("CCX_FAST_INPUT");
        bool a=s && (!std::strcmp(s,"1") || !std::strcmp(s,"on"));
        if(a) std::atexit(report);
        return a; }();
    return active;
}
bool i10(const char* s,int& v) {
    unsigned i=0; while(i<10 && s[i]==' ') ++i;
    bool negative=false;
    if(i<10 && (s[i]=='+' || s[i]=='-')) negative=s[i++]=='-';
    unsigned first=i; uint64_t magnitude=0;
    while(i<10 && s[i]>='0' && s[i]<='9') magnitude=magnitude*10u+unsigned(s[i++]-'0');
    if(i==first) return false;
    while(i<10 && s[i]==' ') ++i;
    if(i!=10 || magnitude>uint64_t(INT32_MAX)+(negative?1u:0u)) return false;
    v=negative ? int(-int64_t(magnitude)):int(magnitude); return true;
}
// Strict decimal grammar only. D exponents, implicit exponents, BN embedded
// blanks, NaN/Inf, overflow/underflow and alternate rounding use original READ.
bool f20(const char* s,double& v) {
    unsigned i=0; while(i<20 && s[i]==' ') ++i;
    unsigned begin=i;
    if(i<20 && (s[i]=='+' || s[i]=='-')) ++i;
    unsigned nd=0; while(i<20 && s[i]>='0' && s[i]<='9') { ++i; ++nd; }
    if(i<20 && s[i]=='.') { ++i;
        while(i<20 && s[i]>='0' && s[i]<='9') { ++i; ++nd; } }
    if(!nd) return false;
    if(i<20 && (s[i]=='E' || s[i]=='e')) {
        ++i; if(i<20 && (s[i]=='+' || s[i]=='-')) ++i;
        unsigned first=i; while(i<20 && s[i]>='0' && s[i]<='9') ++i;
        if(first==i) return false;
    }
    unsigned end=i; while(i<20 && s[i]==' ') ++i;
    if(i!=20) return false;
    if(s[begin]=='+') ++begin;
    auto r=std::from_chars(s+begin,s+end,v,std::chars_format::general);
    return r.ec==std::errc{} && r.ptr==s+end && std::isfinite(v);
}
struct Entry { uint64_t first=0,second=0; uint32_t last=0; bool valid=false; double value=0; };
// Fixed-size, bounded 2 MiB cache. Exact 20 bytes are checked on every hit.
// Parsing is sequential in CalculiX; thread-local storage also avoids races.
thread_local Entry real_cache[65536];
uint32_t key(const char* s,uint64_t& a,uint64_t& b,uint32_t& c) {
    std::memcpy(&a,s,8); std::memcpy(&b,s+8,8); std::memcpy(&c,s+16,4);
    uint64_t h=a^(b*0x9e3779b97f4a7c15ULL)^uint64_t(c);
    h^=h>>33; h*=0xff51afd7ed558ccdULL; h^=h>>33;
    return uint32_t(h)&65535u;
}
int split(const char* text,int len,char* parts,int* n) {
    // Preflight before committing output; legacy handles >16-field errors.
    if(len<0 || len>1320) return 0;
    int end=0,ncomma=0;
    for(;end<len && text[end]!=' ';++end)
        if(text[end]==',' && ++ncomma>15) return 0;
    std::memset(parts,' ',16*132);
    int begin=0,field=0;
    for(int p=0;p<=end;++p) if(p==end || text[p]==',') {
        int used=p-begin; if(used>132) used=132;
        if(used) std::memcpy(parts+field*132,text+begin,size_t(used));
        ++field; begin=p+1;
    }
    *n=field-((end==0 || text[end-1]==',')?1:0);
    return 1;
}
}
extern "C" void ccx_read_i10_(const char* s,int* value,int* status,size_t len) {
    int v;
    if(enabled() && len>=10 && i10(s,v)) {
        *value=v; *status=0; ++counts.integer; return;
    }
    if(enabled()) ++counts.integer_fallback;
    ccx_original_i10_(s,value,status,len);
}
extern "C" void ccx_read_f20_(const char* s,double* value,int* status,size_t len) {
    if(enabled() && len>=20 && std::fegetround()==FE_TONEAREST) {
        uint64_t a,b; uint32_t c; Entry& e=real_cache[key(s,a,b,c)];
        if(e.valid && e.first==a && e.second==b && e.last==c) {
            *value=e.value; *status=0; ++counts.real_cache; return;
        }
        double v;
        if(f20(s,v)) {
            *value=v; *status=0; ++counts.real;
            e={a,b,c,true,v}; return;
        }
        // Cache the exact fallback result only on successful finite parses.
        ccx_original_f20_(s,value,status,len); ++counts.real_fallback;
        if(*status==0 && std::isfinite(*value)) e={a,b,c,true,*value};
        return;
    }
    if(enabled()) ++counts.real_fallback;
    ccx_original_f20_(s,value,status,len);
}
extern "C" int ccx_split_record_(const char* s,const int* len,char* parts,int* n,
                                 size_t,size_t) {
    if(!enabled()) return 0;
    int result=split(s,*len,parts,n);
    if(result) ++counts.split; else ++counts.split_fallback;
    return result;
}
