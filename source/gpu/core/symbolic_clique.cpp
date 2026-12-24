#include "symbolic_clique.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstring>
#include <new>
#include <vector>
namespace {
struct SourceClique {
    int count=0;
    std::array<int,20> nodes{};
    bool operator<(const SourceClique &b)const{return count<b.count||(count==b.count&&nodes<b.nodes);}
    bool operator==(const SourceClique &b)const{return count==b.count&&nodes==b.nodes;}
};
using PackedClique=std::array<int,10>;
static_assert(sizeof(int)==4,"32-bit CalculiX integer ABI required");
int nodes_in_element(const ccx_symbolic_clique_input &in,int e,int &count) {
    const int offset=in.ipkon[e];
    const char *type=in.lakon+size_t(e)*8;
    if(!std::memcmp(type,"C3D4    ",8))count=4;
    else if(!std::memcmp(type,"C3D6    ",8))count=6;
    else if(!std::memcmp(type,"C3D8    ",8)||!std::memcmp(type,"C3D8R   ",8))count=8;
    else if(!std::memcmp(type,"C3D10   ",8))count=10;
    else if(!std::memcmp(type,"C3D15   ",8))count=15;
    else if(!std::memcmp(type,"C3D20   ",8)||!std::memcmp(type,"C3D20R  ",8))count=20;
    else if(!std::memcmp(type,"ESPRNGC",7)) {
        if(in.mortar!=1)return CCX_CLIQUE_UNSUPPORTED;
        if(offset<=0||offset>in.nkon)return CCX_CLIQUE_INVALID;
        count=in.kon[size_t(offset)-1];
        if(count<1||count>20)return CCX_CLIQUE_UNSUPPORTED;
    }else return CCX_CLIQUE_UNSUPPORTED;
    if(offset<0||offset>in.nkon-count)return CCX_CLIQUE_INVALID;
    for(int j=0;j<count;++j)if(in.kon[size_t(offset)+j]<1||in.kon[size_t(offset)+j]>in.nk)return CCX_CLIQUE_INVALID;
    return CCX_CLIQUE_OK;
}
uint64_t covers(int count){if(count<=10)return 1;const uint64_t groups=(count+4)/5;return groups*(groups-1)/2;}
struct ExportOwner {
    const ccx_symbolic_clique_input &in;
    ccx_symbolic_clique_output out{};
    explicit ExportOwner(const ccx_symbolic_clique_input &i):in(i){}
    ~ExportOwner(){if(out.ipkon)in.release(in.allocator_context,out.ipkon);if(out.kon)in.release(in.allocator_context,out.kon);if(out.lakon)in.release(in.allocator_context,out.lakon);}
    void detach(){out={};}
};
}
extern "C" int CCX_CLIQUE_CALL ccx_symbolic_clique_build(const ccx_symbolic_clique_input *input,ccx_symbolic_clique_output *output) {
    if(!input||!output)return CCX_CLIQUE_INVALID;
    const auto &in=*input;
    if(in.nk<=0||in.nk>INT_MAX/4||in.ne<=0||in.nkon<=0||!in.ipkon||!in.kon||!in.lakon||!in.alloc||!in.release)return CCX_CLIQUE_INVALID;
    if(!in.host_cap_bytes)return CCX_CLIQUE_CAPACITY;
    try {
        uint64_t active=0;
        for(int e=0;e<in.ne;++e)if(in.ipkon[e]>=0){int count=0;int status=nodes_in_element(in,e,count);if(status)return status;++active;}
        if(!active)return CCX_CLIQUE_EMPTY;
        const uint64_t source_bytes=active*sizeof(SourceClique);
        if(source_bytes>in.host_cap_bytes||source_bytes>SIZE_MAX)return CCX_CLIQUE_CAPACITY;
        std::vector<SourceClique> source;source.reserve(size_t(active));
        for(int e=0;e<in.ne;++e)if(in.ipkon[e]>=0){
            SourceClique c;int status=nodes_in_element(in,e,c.count);if(status)return status;
            std::copy_n(in.kon+in.ipkon[e],c.count,c.nodes.begin());
            std::sort(c.nodes.begin(),c.nodes.begin()+c.count);
            c.count=int(std::unique(c.nodes.begin(),c.nodes.begin()+c.count)-c.nodes.begin());
            std::fill(c.nodes.begin()+c.count,c.nodes.end(),0);
            // Repeated quadrature points often have identical adjacent topology.
            if(source.empty()||!(source.back()==c))source.push_back(c);
        }
        std::sort(source.begin(),source.end());source.erase(std::unique(source.begin(),source.end()),source.end());
        const uint64_t unique_source=source.size();uint64_t generated=0;
        for(const auto &c:source)generated+=covers(c.count);
        const uint64_t packed_bytes=generated*sizeof(PackedClique);
        const uint64_t actual_source_bytes=source.capacity()*sizeof(SourceClique);
        if(packed_bytes>SIZE_MAX||actual_source_bytes>in.host_cap_bytes||packed_bytes>in.host_cap_bytes-actual_source_bytes)return CCX_CLIQUE_CAPACITY;
        std::vector<PackedClique> packed;packed.reserve(size_t(generated));
        for(const auto &c:source){
            if(c.count<=10){PackedClique p{};std::copy_n(c.nodes.begin(),c.count,p.begin());std::fill(p.begin()+c.count,p.end(),p[c.count-1]);packed.push_back(p);}
            else {
                const int groups=(c.count+4)/5;
                for(int a=0;a<groups;++a)for(int b=a+1;b<groups;++b){
                    PackedClique p{};int n=0;
                    for(int j=a*5;j<std::min((a+1)*5,c.count);++j)p[n++]=c.nodes[j];
                    for(int j=b*5;j<std::min((b+1)*5,c.count);++j)p[n++]=c.nodes[j];
                    std::fill(p.begin()+n,p.end(),p[n-1]);packed.push_back(p);
                }
            }
        }
        uint64_t peak=actual_source_bytes+packed.capacity()*sizeof(PackedClique);
        std::vector<SourceClique>().swap(source);
        std::sort(packed.begin(),packed.end());packed.erase(std::unique(packed.begin(),packed.end()),packed.end());
        const uint64_t unique=packed.size();
        // Match the unchanged GPU ABI's active*100 signed item-count guard.
        if(!unique||unique>uint64_t(INT_MAX/100))return CCX_CLIQUE_CAPACITY;
        const uint64_t host_bytes=unique*(sizeof(int)*11+8);
        const uint64_t held_bytes=packed.capacity()*sizeof(PackedClique);
        if(host_bytes>SIZE_MAX||held_bytes>in.host_cap_bytes||host_bytes>in.host_cap_bytes-held_bytes)return CCX_CLIQUE_CAPACITY;
        peak=std::max(peak,held_bytes+host_bytes);
        ExportOwner result(in);auto &out=result.out;
        out.ne=int(unique);out.nkon=int(unique*10);
        out.ipkon=static_cast<int*>(in.alloc(in.allocator_context,size_t(unique)*sizeof(int)));
        out.kon=static_cast<int*>(in.alloc(in.allocator_context,size_t(unique)*10*sizeof(int)));
        out.lakon=static_cast<char*>(in.alloc(in.allocator_context,size_t(unique)*8));
        if(!out.ipkon||!out.kon||!out.lakon)return CCX_CLIQUE_ALLOCATION;
        for(int e=0;e<out.ne;++e){out.ipkon[e]=e*10;std::copy(packed[e].begin(),packed[e].end(),out.kon+size_t(e)*10);std::memcpy(out.lakon+size_t(e)*8,"C3D10   ",8);}
        out.active_source_elements=active;out.unique_source_cliques=unique_source;
        out.generated_cliques=generated;out.unique_cliques=unique;out.workspace_peak_bound=peak;out.host_bytes=host_bytes;
        *output=out;result.detach();return CCX_CLIQUE_OK;
    }catch(const std::bad_alloc&){return CCX_CLIQUE_ALLOCATION;}
    catch(...){return CCX_CLIQUE_EXCEPTION;}
}
extern "C" void CCX_CLIQUE_CALL ccx_symbolic_clique_release(const ccx_symbolic_clique_input *input,ccx_symbolic_clique_output *out){
    if(!input||!out||!input->release)return;
    if(out->ipkon)input->release(input->allocator_context,out->ipkon);
    if(out->kon)input->release(input->allocator_context,out->kon);
    if(out->lakon)input->release(input->allocator_context,out->lakon);
    *out={};
}
extern "C" const char *CCX_CLIQUE_CALL ccx_symbolic_clique_status_name(int status){
    switch(status){case CCX_CLIQUE_OK:return "ok";case CCX_CLIQUE_UNSUPPORTED:return "element_scope";case CCX_CLIQUE_INVALID:return "invalid_connectivity";case CCX_CLIQUE_CAPACITY:return "capacity";case CCX_CLIQUE_ALLOCATION:return "allocation";case CCX_CLIQUE_EMPTY:return "empty";default:return "exception";}
}
