#include "near_capture.h"
#include "near_format.hpp"
#include "near_bvh.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <sstream>

extern "C" void __real_near3d_(double*,double*,double*,double*,double*,double*,
    int*,int*,int*,double*,double*,double*,int*,int*,int*);
namespace {
using near_replay::Group;
struct Active {
    Group g;
    std::uint64_t eligible = 0;
    std::array<const double*,6> coords{};
    std::array<const int*,3> ids{};
};
thread_local std::unique_ptr<Active> active;
struct FastActive {
    Group g;
    std::array<const double*,6> coords{};
    std::array<const int*,3> ids{};
    std::unique_ptr<near_replay::BvhIndex> index;
    near_replay::BvhStats stats;
    std::uint64_t calls=0,unmatched=0;
    double build_seconds=0;
    std::chrono::steady_clock::time_point started;
};
thread_local std::unique_ptr<FastActive> fast_active;
std::atomic<std::uint64_t> group_sequence{0};
bool fast_enabled() {
    static const bool enabled=[](){const char *p=std::getenv("CCX_NEAR_FAST");return p&&std::strcmp(p,"1")==0;}();
    return enabled;
}
const std::string &directory() {
    static const std::string d=[](){const char *p=std::getenv("CCX_NEAR_CAPTURE_DIR");return p?std::string(p):std::string();}();
    return d;
}
void error(const char *where,const std::exception &e) {
    std::fprintf(stderr,"[CCX-near-capture] status=FAILED where=%s error=%s\n",where,e.what());
    std::fflush(stderr);
}
std::uint64_t mix(std::uint64_t x) {
    x+=0x9e3779b97f4a7c15ULL; x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
    x=(x^(x>>27))*0x94d049bb133111ebULL; return x^(x>>31);
}
void begin(int stage,int tie,int n,const std::array<const double*,6>& coords,
           const std::array<const int*,3>& ids) {
    const bool capture=!directory().empty();
    const bool accelerate=!capture&&stage==2&&fast_enabled();
    if(!capture&&!accelerate) return;
    try {
        if(active||fast_active) throw std::runtime_error("nested begin_group; previous group not ended");
        if(n<=0) throw std::runtime_error("nonpositive group size");
        if(accelerate) {
            // New group: own a fresh geometry snapshot and BVH; never reuse by address.
            auto a=std::make_unique<FastActive>();a->started=std::chrono::steady_clock::now();a->coords=coords;a->ids=ids;
            a->g.ordinal=++group_sequence;a->g.tie=tie;a->g.n=n;a->g.stage=stage;
            for(std::size_t j=0;j<6;++j)a->g.coords[j].assign(coords[j],coords[j]+n);
            for(std::size_t j=0;j<3;++j)a->g.ids[j].assign(ids[j],ids[j]+n);
            a->index=std::make_unique<near_replay::BvhIndex>(a->g);
            a->build_seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-a->started).count();
            fast_active=std::move(a);return;
        }
        auto a=std::make_unique<Active>(); a->coords=coords; a->ids=ids;
        a->g.ordinal=++group_sequence; a->g.tie=tie; a->g.n=n; a->g.stage=stage;
        for(std::size_t j=0;j<6;++j) a->g.coords[j].assign(coords[j],coords[j]+n);
        for(std::size_t j=0;j<3;++j) a->g.ids[j].assign(ids[j],ids[j]+n);
        a->g.queries.reserve(near_replay::capacity); active=std::move(a);
    } catch(const std::exception &e) {
        if(accelerate){std::fprintf(stderr,"[CCX-near-bvh] fallback=group_setup error=%s\n",e.what());std::fflush(stderr);}
        else error("begin",e);
        active.reset();fast_active.reset();
    }
}
}
extern "C" void ccx_near_capture_begin_group(int tie,int n,
 const double *xo,const double *yo,const double *zo,const double *x,const double *y,const double *z,
 const int *nx,const int *ny,const int *nz) {
    begin(1,tie,n,{xo,yo,zo,x,y,z},{nx,ny,nz});
}
extern "C" void ccx_near_capture_begin_group_(const int *tie,const int *n,
 const double *xo,const double *yo,const double *zo,const double *x,const double *y,const double *z,
 const int *nx,const int *ny,const int *nz) {
    begin(2,*tie,*n,{xo,yo,zo,x,y,z},{nx,ny,nz});
}
extern "C" void ccx_near_capture_end_group(void) {
    if(fast_active) {
        auto &a=*fast_active;auto &g=a.g;
        bool unchanged=true;
        for(std::size_t j=0;j<6;++j)unchanged=unchanged&&!std::memcmp(a.coords[j],g.coords[j].data(),g.n*sizeof(double));
        for(std::size_t j=0;j<3;++j)unchanged=unchanged&&!std::memcmp(a.ids[j],g.ids[j].data(),g.n*sizeof(int));
        // Source contract: group geometry is read-only. Fail closed on future violations.
        if(!unchanged){std::fprintf(stderr,"[CCX-near-bvh] status=FAILED reason=geometry_changed_inside_group\n");std::fflush(stderr);std::exit(87);}
        std::fprintf(stderr,"[CCX-near-bvh] status=ok stage=%d tie=%d n=%d calls=%llu accepted=%llu ties=%llu certificate_fallbacks=%llu unsupported=%llu unmatched=%llu fallback=%llu index_bytes=%llu build_seconds=%.9f group_seconds=%.9f geometry_unchanged=1\n",
            g.stage,g.tie,g.n,(unsigned long long)a.calls,(unsigned long long)a.stats.fast_queries,
            (unsigned long long)a.stats.tie_fallbacks,(unsigned long long)a.stats.certificate_fallbacks,
            (unsigned long long)a.stats.unsupported_fallbacks,(unsigned long long)a.unmatched,
            (unsigned long long)a.stats.legacy_fallbacks,(unsigned long long)a.index->memory_bytes(),a.build_seconds,
            std::chrono::duration<double>(std::chrono::steady_clock::now()-a.started).count());std::fflush(stderr);
        fast_active.reset();
    }
    if(!active) return;
    try {
        auto &a=*active; auto &g=a.g;
        for(std::size_t j=0;j<6;++j)
            if(std::memcmp(a.coords[j],g.coords[j].data(),g.n*sizeof(double)))
                throw std::runtime_error("master coordinates changed inside group");
        for(std::size_t j=0;j<3;++j)
            if(std::memcmp(a.ids[j],g.ids[j].data(),g.n*sizeof(int)))
                throw std::runtime_error("master permutation changed inside group");
        std::sort(g.queries.begin(),g.queries.end(),[](const auto&a,const auto&b){return a.ordinal<b.ordinal;});
        std::filesystem::create_directories(std::filesystem::u8path(directory()));
        std::ostringstream name; name<<"near_group_"<<g.ordinal<<"_stage"<<g.stage<<"_tie"<<g.tie<<".bin";
        auto path=std::filesystem::u8path(directory())/name.str();
        if(std::filesystem::exists(path)) throw std::runtime_error("refusing capture overwrite");
        auto tmp=path; tmp+=".tmp";
        std::ofstream o(tmp,std::ios::binary|std::ios::trunc);
        near_replay::write_group(o,g); o.close();
        if(!o) throw std::runtime_error("capture close failed");
        std::filesystem::rename(tmp,path);
        std::fprintf(stderr,"[CCX-near-capture] status=ok group=%llu stage=%d tie=%d n=%d seen=%llu kept=%llu unmatched=%llu unsupported=%llu\n",
            (unsigned long long)g.ordinal,g.stage,g.tie,g.n,(unsigned long long)g.seen,
            (unsigned long long)g.queries.size(),(unsigned long long)g.unmatched,(unsigned long long)g.unsupported);
        std::fflush(stderr);
    } catch(const std::exception &e) { error("end",e); }
    active.reset();
}
extern "C" void ccx_near_capture_end_group_(void) {ccx_near_capture_end_group();}
extern "C" void __wrap_near3d_(double *xo,double *yo,double *zo,double *x,double *y,double *z,
 int *nx,int *ny,int *nz,double *xp,double *yp,double *zp,int *n,int *neighbor,int *k) {
    const int k_in=*k; const std::array<double,3> p{*xp,*yp,*zp};
    if(fast_active) {
        try {
            auto &a=*fast_active;++a.calls;
            if(*n==a.g.n&&a.coords==std::array<const double*,6>{xo,yo,zo,x,y,z}&&a.ids==std::array<const int*,3>{nx,ny,nz}) {
                int answer=0,k_out=0;
                // query checks nearest rounding, finite range, uniqueness and original first visit.
                if(a.index->query(p,k_in,answer,k_out,a.stats)){neighbor[0]=answer;*k=k_out;return;}
            }else ++a.unmatched;
            ++a.stats.legacy_fallbacks;
        }catch(const std::exception &e){std::fprintf(stderr,"[CCX-near-bvh] fallback=query_exception error=%s\n",e.what());std::fflush(stderr);fast_active.reset();}
    }
    // Capture is always original. Precontact workers have no fast group context.
    __real_near3d_(xo,yo,zo,x,y,z,nx,ny,nz,xp,yp,zp,n,neighbor,k);
    if(!active) return;
    try {
        auto &a=*active; auto &g=a.g;
        if(*n!=g.n || a.coords!=std::array<const double*,6>{xo,yo,zo,x,y,z} ||
           a.ids!=std::array<const int*,3>{nx,ny,nz}) {++g.unmatched;return;}
        ++g.seen;
        if(k_in<1 || std::size_t(k_in)>near_replay::max_k || *k<1 ||
           std::size_t(*k)>near_replay::max_k) {++g.unsupported;return;}
        ++a.eligible;
        std::uint64_t slot=a.eligible-1;
        if(slot>=near_replay::capacity)
            slot=mix(g.seen^mix(g.ordinal)^mix(std::uint64_t(g.tie)))%a.eligible;
        if(slot>=near_replay::capacity) return;
        near_replay::Query q; q.ordinal=g.seen;q.k_in=k_in;q.k_out=*k;q.p=p;
        q.neighbors.assign(neighbor,neighbor+*k);
        if(slot==g.queries.size()) g.queries.push_back(std::move(q));
        else g.queries.at(slot)=std::move(q);
    } catch(const std::exception &e) {error("query",e);active.reset();}
}
