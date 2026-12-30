#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace near_replay {
constexpr std::size_t capacity = 4096;
constexpr std::size_t max_k = 64;
struct Query {
    std::uint64_t ordinal = 0;
    std::int32_t k_in = 0, k_out = 0;
    std::array<double,3> p{};
    std::vector<std::int32_t> neighbors;
};
struct Group {
    std::uint64_t ordinal = 0, seen = 0, unmatched = 0, unsupported = 0;
    std::int32_t tie = 0, n = 0, stage = 0; // 1=precontact, 2=gencontelem_f2f
    std::array<std::vector<double>,6> coords; // xo,yo,zo,x,y,z
    std::array<std::vector<std::int32_t>,3> ids;
    std::vector<Query> queries;
};
template<class T> inline void put(std::ostream &o,const T &v) {
    o.write(reinterpret_cast<const char*>(&v),sizeof(v));
    if(!o) throw std::runtime_error("capture write failed");
}
template<class T> inline T get(std::istream &i) {
    T v{}; i.read(reinterpret_cast<char*>(&v),sizeof(v));
    if(!i) throw std::runtime_error("truncated capture"); return v;
}
template<class T> inline void putv(std::ostream &o,const std::vector<T> &v) {
    if(!v.empty()) o.write(reinterpret_cast<const char*>(v.data()),v.size()*sizeof(T));
    if(!o) throw std::runtime_error("capture array write failed");
}
template<class T> inline void getv(std::istream &i,std::vector<T> &v,std::size_t n) {
    v.resize(n);
    if(n) i.read(reinterpret_cast<char*>(v.data()),n*sizeof(T));
    if(!i) throw std::runtime_error("truncated capture array");
}
inline void write_group(std::ostream &o,const Group &g) {
    static_assert(sizeof(int)==4 && sizeof(double)==8,"LP64 solver ABI required");
    o.write("CCXNRP01",8);
    put(o,std::uint32_t(0x01020304)); put(o,std::uint32_t(1));
    put(o,g.ordinal); put(o,g.tie); put(o,g.n); put(o,g.stage);
    put(o,g.seen); put(o,g.unmatched); put(o,g.unsupported);
    put(o,std::uint64_t(g.queries.size()));
    for(const auto &v:g.coords) putv(o,v);
    for(const auto &v:g.ids) putv(o,v);
    for(const auto &q:g.queries) {
        put(o,q.ordinal); put(o,q.k_in); put(o,q.k_out);
        for(double p:q.p) put(o,p);
        put(o,std::uint32_t(q.neighbors.size())); putv(o,q.neighbors);
    }
}
inline Group read_group(const std::string &path) {
    std::ifstream i(path,std::ios::binary);
    if(!i) throw std::runtime_error("cannot open capture: "+path);
    i.seekg(0,std::ios::end); const auto bytes=i.tellg(); i.seekg(0);
    char magic[8]; i.read(magic,8);
    if(!i || std::memcmp(magic,"CCXNRP01",8)!=0) throw std::runtime_error("bad capture magic");
    if(get<std::uint32_t>(i)!=0x01020304 || get<std::uint32_t>(i)!=1)
        throw std::runtime_error("unsupported capture endian/version");
    Group g; g.ordinal=get<std::uint64_t>(i); g.tie=get<std::int32_t>(i);
    g.n=get<std::int32_t>(i); g.stage=get<std::int32_t>(i);
    g.seen=get<std::uint64_t>(i); g.unmatched=get<std::uint64_t>(i);
    g.unsupported=get<std::uint64_t>(i);
    const auto count=get<std::uint64_t>(i);
    if(g.n<=0 || count>capacity || count>g.seen ||
       std::uint64_t(bytes)<std::uint64_t(g.n)*60)
        throw std::runtime_error("invalid capture dimensions");
    for(auto &v:g.coords) getv(i,v,g.n);
    for(auto &v:g.ids) getv(i,v,g.n);
    g.queries.resize(count);
    for(auto &q:g.queries) {
        q.ordinal=get<std::uint64_t>(i); q.k_in=get<std::int32_t>(i);
        q.k_out=get<std::int32_t>(i); for(auto &p:q.p) p=get<double>(i);
        auto nk=get<std::uint32_t>(i);
        if(nk>max_k || q.k_out<1 || nk!=std::uint32_t(q.k_out) ||
           q.ordinal<1 || q.ordinal>g.seen) throw std::runtime_error("bad query record");
        getv(i,q.neighbors,nk);
    }
    if(i.peek()!=std::char_traits<char>::eof()) throw std::runtime_error("capture trailing bytes");
    return g;
}
} // namespace near_replay
