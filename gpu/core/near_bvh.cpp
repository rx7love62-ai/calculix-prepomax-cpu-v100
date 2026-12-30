#include "near_bvh.hpp"
#include "near_fast.hpp"
#include <cfenv>
#include <cmath>
#include <numeric>
namespace near_replay {
namespace {
constexpr std::uint32_t leaf_size=16;
double squared_distance(double x,double y,double z) {return x*x+y*y+z*z;}
int original_ident(const std::vector<double>&x,double p) {
    int id=0,n2=int(x.size())+1;
    do {int m=(n2+id)/2;if(p>=x[m-1])id=m;else n2=m;}while(n2-id!=1);
    return id;
}
}
BvhIndex::BvhIndex(const Group &g):group_(&g) {
    if(!validate_index(g))throw std::runtime_error("BVH requires a finite, exact legacy index");
    ids_.resize(g.n);std::iota(ids_.begin(),ids_.end(),0);
    for(int axis=0;axis<3;++axis) {
        inverse_[axis].resize(g.n);
        for(int rank=0;rank<g.n;++rank) inverse_[axis][g.ids[axis][rank]-1]=rank+1;
    }
    nodes_.reserve(2ULL*(std::uint64_t(g.n)/leaf_size+1));
    build(0,std::uint32_t(g.n));
}
int BvhIndex::build(std::uint32_t first,std::uint32_t count) {
    const auto &g=*group_;
    Node n;n.first=first;n.count=count;
    for(int a=0;a<3;++a)n.lo[a]=n.hi[a]=g.coords[a][ids_[first]];
    for(std::uint32_t i=first+1;i<first+count;++i)for(int a=0;a<3;++a) {
        double v=g.coords[a][ids_[i]];
        if(v<n.lo[a])n.lo[a]=v;if(v>n.hi[a])n.hi[a]=v;
    }
    const int index=int(nodes_.size());nodes_.push_back(n);
    if(count>leaf_size) {
        int axis=0;
        for(int a=1;a<3;++a)if(n.hi[a]-n.lo[a]>n.hi[axis]-n.lo[axis])axis=a;
        const auto middle=first+count/2;
        std::nth_element(ids_.begin()+first,ids_.begin()+middle,ids_.begin()+first+count,
            [&](int a,int b){const double x=g.coords[axis][a],y=g.coords[axis][b];return x<y||(x==y&&a<b);});
        const int left=build(first,count/2),right=build(middle,count-count/2);
        nodes_[index].left=left;nodes_[index].right=right;nodes_[index].count=0;
    }
    return index;
}
std::uint64_t BvhIndex::memory_bytes() const {
    std::uint64_t bytes=nodes_.capacity()*sizeof(Node)+ids_.capacity()*sizeof(int);
    for(const auto &v:inverse_)bytes+=v.capacity()*sizeof(int);
    return bytes;
}
double BvhIndex::lower_bound(const Node &n,const std::array<double,3>&p) const {
    double d[3]{};
    for(int a=0;a<3;++a) {
        if(p[a]<n.lo[a])d[a]=n.lo[a]-p[a];
        else if(p[a]>n.hi[a])d[a]=n.hi[a]-p[a];
    }
    // Same squared-distance addition order. Nonnegative terms are monotone.
    return squared_distance(d[0],d[1],d[2]);
}
bool BvhIndex::legacy_visit_certificate(int node,double r,const std::array<double,3>&p) const {
    if(node==0)return true; // Original node 1 is the initial candidate, before any sweep.
    const auto &g=*group_;int idx[3],visit=g.n;
    for(int a=0;a<3;++a) {
        idx[a]=original_ident(g.coords[a+3],p[a]);
        const int rank=inverse_[a][node];
        const int step=rank<=idx[a]?idx[a]+1-rank:rank-idx[a];
        visit=std::min(visit,step);
    }
    if(visit<=1)return true;
    const int sweep=visit-1;
    double face[6];
    for(int a=0;a<3;++a) {
        const std::int64_t low=std::int64_t(idx[a])+1-sweep,high=std::int64_t(idx[a])+sweep;
        face[2*a]=low>0?g.coords[a][g.ids[a][std::size_t(low-1)]-1]-p[a]:1.e30;
        face[2*a+1]=high<=g.n?g.coords[a][g.ids[a][std::size_t(high-1)]-1]-p[a]:1.e30;
    }
    const double xw=face[0],xe=face[1],ys=face[2],yn=face[3],zb=face[4],zt=face[5];
    const double c[8]={xe*xe+yn*yn+zb*zb,xw*xw+yn*yn+zb*zb,
        xw*xw+ys*ys+zb*zb,xe*xe+ys*ys+zb*zb,
        xe*xe+yn*yn+zt*zt,xw*xw+yn*yn+zt*zt,
        xw*xw+ys*ys+zt*zt,xe*xe+ys*ys+zt*zt};
    double cmin=c[0];for(double v:c)if(v<cmin)cmin=v;
    // At all earlier sweeps cmin < global r <= legacy current best, so no early exit.
    // Equality is conservatively rejected. The exact original routine handles it.
    return cmin<r;
}
bool BvhIndex::query(const std::array<double,3>&p,int k_in,int &neighbor,int &k_out,BvhStats &stats) const {
    if(k_in!=1 || std::fegetround()!=FE_TONEAREST){++stats.unsupported_fallbacks;return false;}
    const auto &g=*group_;
    for(int a=0;a<3;++a) {
        // Guarantees original boundary magnitudes grow monotonically up to its 1e30 sentinel.
        const double lo=nodes_[0].lo[a]-p[a],hi=nodes_[0].hi[a]-p[a];
        if(!std::isfinite(p[a])||!std::isfinite(lo)||!std::isfinite(hi)||
           std::abs(lo)>=1.e30||std::abs(hi)>=1.e30){++stats.unsupported_fallbacks;return false;}
    }
    int best_id=0;
    double best=squared_distance(g.coords[0][0]-p[0],g.coords[1][0]-p[1],g.coords[2][0]-p[2]);
    ++stats.distance_evaluations;bool tie=false;
    struct Pending{int node;double bound;};std::array<Pending,128> stack{};int top=0;
    stack[top++]={0,lower_bound(nodes_[0],p)};
    while(top) {
        Pending current=stack[--top];
        if(current.bound>best)continue; // Equality must be explored to detect distinct tied IDs.
        const Node &node=nodes_[current.node];++stats.nodes_visited;
        if(node.count) {
            ++stats.leaves_visited;
            for(std::uint32_t j=node.first;j<node.first+node.count;++j) {
                const int id=ids_[j];
                const double dd=squared_distance(g.coords[0][id]-p[0],g.coords[1][id]-p[1],g.coords[2][id]-p[2]);
                ++stats.distance_evaluations;
                if(dd<best){best=dd;best_id=id;tie=false;}
                else if(dd==best&&id!=best_id)tie=true;
            }
        } else {
            const double left=lower_bound(nodes_[node.left],p),right=lower_bound(nodes_[node.right],p);
            if(top+2>int(stack.size())){++stats.unsupported_fallbacks;return false;}
            if(left<right) {
                if(right<=best)stack[top++]={node.right,right};
                if(left<=best)stack[top++]={node.left,left};
            }else{
                if(left<=best)stack[top++]={node.left,left};
                if(right<=best)stack[top++]={node.right,right};
            }
        }
    }
    if(tie){++stats.tie_fallbacks;return false;}
    if(!legacy_visit_certificate(best_id,best,p)){++stats.certificate_fallbacks;return false;}
    neighbor=best_id+1;k_out=1;++stats.fast_queries;return true;
}
}
