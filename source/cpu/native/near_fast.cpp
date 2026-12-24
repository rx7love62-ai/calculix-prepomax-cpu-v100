#include "near_fast.hpp"
#include <cmath>
#include <cstring>
extern "C" void dsort_(double*,int*,int*,int*);
namespace near_replay {
namespace {
int ident(const std::vector<double> &x,double p) {
    int id=0,n2=int(x.size())+1;
    do {
        const int m=(n2+id)/2;
        if(p>=x[m-1]) id=m; else n2=m;
    } while(n2-id!=1);
    return id;
}
double distance(double x,double y,double z) {return x*x+y*y+z*z;}
}
bool validate_index(const Group &g) {
    if(g.n<=0) return false;
    for(const auto &a:g.coords) {
        if(a.size()!=std::size_t(g.n)) return false;
        for(double v:a) if(!std::isfinite(v)) return false;
    }
    for(int axis=0;axis<3;++axis) {
        if(g.ids[axis].size()!=std::size_t(g.n)) return false;
        std::vector<unsigned char> seen(g.n,0);
        for(int i=0;i<g.n;++i) {
            const int node=g.ids[axis][i]-1;
            if(node<0 || node>=g.n || seen[node]++) return false;
            if(std::memcmp(&g.coords[axis][node],&g.coords[axis+3][i],sizeof(double))) return false;
            if(i && g.coords[axis+3][i]<g.coords[axis+3][i-1]) return false;
        }
    }
    return true;
}
bool fast_k1(const Group &g,const std::array<double,3> &p,int k_in,
             int &neighbor,int &k_out,FastStats &stats,bool axis_prune) {
    if(k_in!=1 || g.n<1) return false;
    for(double v:p) if(!std::isfinite(v)) return false;
    const auto &xo=g.coords[0],&yo=g.coords[1],&zo=g.coords[2];
    const int rank[3]={ident(g.coords[3],p[0]),ident(g.coords[4],p[1]),ident(g.coords[5],p[2])};
    double r[7]{};
    int ir[7]{};
    r[0]=distance(xo[0]-p[0],yo[0]-p[1],zo[0]-p[2]); ir[0]=1;
    ++stats.distances;
    if(!std::isfinite(r[0])) return false;
    // Original order: west,east,south,north,bottom,top.
    double face[6]={0,0,0,0,0,0};
    for(std::int64_t sweep=1;sweep<=std::int64_t(g.n)+2;++sweep) {
        ++stats.rounds;
        int nr=1;
        const double old_limit=r[0]; // Never tighten inside the six-direction sweep.
        for(int direction=0;direction<6;++direction) {
            const int axis=direction/2;
            const bool low=(direction%2)==0;
            const std::int64_t id=low?std::int64_t(rank[axis])+1-sweep:std::int64_t(rank[axis])+sweep;
            if((low && id>0)||(!low && id<=g.n)) {
                const int node=g.ids[axis][std::size_t(id-1)]-1;
                face[direction]=g.coords[axis][node]-p[axis];
                const double axis2=face[direction]*face[direction];
                if(!std::isfinite(axis2)) return false;
                // Positive squared terms cannot lower an already-too-large axis term.
                if(axis_prune && axis2>=old_limit) {++stats.axis_skipped;continue;}
                const double dd=distance(xo[node]-p[0],yo[node]-p[1],zo[node]-p[2]);
                ++stats.distances;
                if(!std::isfinite(dd)) return false;
                if(dd<old_limit) {r[nr]=dd;ir[nr]=node+1;++nr;}
            } else if((low && id==0)||(!low && id==std::int64_t(g.n)+1)) {
                face[direction]=1.e30;
            }
        }
        const double xw=face[0],xe=face[1],ys=face[2],yn=face[3],zb=face[4],zt=face[5];
        // Retain all original expressions and addition order. Only the sort is removed.
        const double c[8]={xe*xe+yn*yn+zb*zb,xw*xw+yn*yn+zb*zb,
            xw*xw+ys*ys+zb*zb,xe*xe+ys*ys+zb*zb,
            xe*xe+yn*yn+zt*zt,xw*xw+yn*yn+zt*zt,
            xw*xw+ys*ys+zt*zt,xe*xe+ys*ys+zt*zt};
        double cmin=c[0];
        for(double v:c) {if(!std::isfinite(v)) return false;if(v<cmin)cmin=v;}
        if(nr>1) {
            int best=0;
            for(int j=1;j<nr;++j) if(r[j]<r[best]) best=j;
            bool different_equal=false;
            for(int j=0;j<nr;++j)
                if(r[j]==r[best] && ir[j]!=ir[best]) different_equal=true;
            if(different_equal) {
                int kflag=2;
                dsort_(r,ir,&nr,&kflag); // Preserve legacy unstable-sort tie behavior exactly.
                ++stats.equal_minimum_sorts;
            } else {const double rb=r[best];const int ib=ir[best];r[0]=rb;ir[0]=ib;}
        }
        if(cmin>=r[0]) {neighbor=ir[0];k_out=1;++stats.fast_queries;return true;}
    }
    return false; // Extreme-coordinate sentinel behavior belongs to the legacy fallback.
}
} // namespace near_replay
