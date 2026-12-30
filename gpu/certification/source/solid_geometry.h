#pragma once
#include "elastic_deck.h"
#include <thread>
#include <exception>

namespace ccx_cert::detail {
inline P3 sub(const P3& u,const P3& v) {return {u[0]-v[0],u[1]-v[1],u[2]-v[2]};}
inline P3 cross(const P3& u,const P3& v) {
    return {u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]};
}
inline double dot(const P3& a,const P3& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline double length_scale(const P3& v) {return std::max({std::abs(v[0]),std::abs(v[1]),std::abs(v[2])});}
inline bool near_edge(const P3& a,const P3& b,double scale) {return length_scale(sub(a,b))<=2e-12*scale;}
struct Union {
    std::vector<int> parent;
    explicit Union(int n):parent(n,-1){}
    int root(int n){int r=n;while(parent[r]>=0)r=parent[r];while(n!=r){int t=parent[n];parent[n]=r;n=t;}return r;}
    void join(int a,int b){a=root(a);b=root(b);if(a==b)return;if(parent[a]>parent[b])std::swap(a,b);parent[a]+=parent[b];parent[b]=a;}
};
struct Face {std::array<int,4> key;int elem;};
struct Lattice {
    GridHeader h{};
    std::vector<int> node_at;
    int cell(int x,int y,int z) const {return (z*h.full_nodes[1]+y)*h.full_nodes[0]+x;}
};
using Matrix24=std::array<std::array<double,24>,24>;
template<size_t R,size_t C> inline int rank(std::array<std::array<double,C>,R>& a,int nr,int nc) {
    // A common scale preserves near-zero strain rows. Individually scaling
    // them could turn rounding noise into an apparent constraint.
    double overall=0.;
    for(int i=0;i<nr;++i) {
        for(int j=0;j<nc;++j) {
            require(std::isfinite(a[i][j]),"rank_nonfinite");
            overall=std::max(overall,std::abs(a[i][j]));
        }
    }
    if(overall==0)return 0;
    for(int i=0;i<nr;++i)for(int j=0;j<nc;++j)a[i][j]/=overall;
    int r=0;
    while(r<nr&&r<nc) {
        int ir=r,jc=r;
        double peak=0;
        for(int i=r;i<nr;++i)for(int j=r;j<nc;++j)
            if(std::abs(a[i][j])>peak){peak=std::abs(a[i][j]);ir=i;jc=j;}
        if(!(peak>1e-8))break;
        std::swap(a[ir],a[r]);
        for(int i=0;i<nr;++i)std::swap(a[i][jc],a[i][r]);
        for(int i=r+1;i<nr;++i) {
            double mul=a[i][r]/a[r][r];
            for(int j=r+1;j<nc;++j)a[i][j]-=mul*a[r][j];
        }
        ++r;
    }
    return r;
}
#include "hex_validity.h"
struct Geometry {
    Deck& d;
    Lattice lattice;
    std::unordered_map<int,int> element_index;
    std::vector<bool> has_density;
    P3 center{};
    double scale=0,elongation=1,shape_concentration=0;
    bool single_wedge=false;
    int nonaffine_count=0;
    int max_workers=1;
    explicit Geometry(Deck& v):d(v){}
    const P3& p(const Element& e,int i) const {return d.nodes[e.v[i]].p;}
    using Jacobian=std::array<P3,3>; // columns dX/dr, dX/ds, dX/dt
    using VertexJacobians=std::array<Jacobian,4>;
    inline static constexpr int tet_edges[6][2]={{0,1},{1,2},{2,0},{0,3},{1,3},{2,3}};
    inline static constexpr double bary_grad[4][3]={{-1,-1,-1},{1,0,0},{0,1,0},{0,0,1}};
    static bool positive_tet_domain(const VertexJacobians& J,int depth) {
        // J varies linearly in barycentric coordinates. By the multilinearity
        // of det, these are the degree-three Bernstein coefficients for det(J).
        // Their minimum bounds det(J) throughout the reference tetrahedron.
        constexpr double margin=1e-9; // all input coordinates scaled by the cell edge maximum
        double polar[4][4][4]{};
        for(int j=0;j<4;++j)for(int k=0;k<4;++k) {
            auto prod=cross(J[j][1],J[k][2]);
            for(int i=0;i<4;++i)polar[i][j][k]=dot(J[i][0],prod);
        }
        bool all_positive=true;
        for(int i=0;i<4;++i) {
            if(!(polar[i][i][i]>margin))return false;
            for(int j=i;j<4;++j)for(int k=j;k<4;++k) {
                const double sum=polar[i][j][k]+polar[i][k][j]+polar[j][i][k]+
                    polar[j][k][i]+polar[k][i][j]+polar[k][j][i];
                if(!(sum>6*margin))all_positive=false;
            }
        }
        if(all_positive)return true;
        if(depth==0)return false;
        std::array<Jacobian,10> sub_j{};
        std::copy(J.begin(),J.end(),sub_j.begin());
        for(int e=0;e<6;++e)for(int k=0;k<3;++k)for(int j=0;j<3;++j)
            sub_j[4+e][k][j]=.5*(J[tet_edges[e][0]][k][j]+J[tet_edges[e][1]][k][j]);
        constexpr int children[8][4]={{0,4,6,7},{1,4,5,8},{2,5,6,9},{3,7,8,9},
            {4,9,5,6},{4,9,6,7},{4,9,7,8},{4,9,8,5}};
        for(const auto& child:children)
            if(!positive_tet_domain({sub_j[child[0]],sub_j[child[1]],sub_j[child[2]],sub_j[child[3]]},depth-1))return false;
        return true;
    }
    static void quadratic_tet(const std::array<P3,10>& loc,double s) {
        VertexJacobians J{};
        for(auto& vertex:J)for(int j=0;j<3;++j)for(int k=0;k<3;++k)vertex[j][k]=loc[j+1][k]/s;
        for(int e=0;e<6;++e) {
            const int a=tet_edges[e][0],b=tet_edges[e][1];
            for(int k=0;k<3;++k) {
                const double deviation=(loc[4+e][k]-.5*(loc[a][k]+loc[b][k]))/s;
                // x(L) = sum L_i x_i + 4 sum L_i L_j deviation_ij
                for(int j=0;j<3;++j) {
                    J[a][j][k]+=4*bary_grad[b][j]*deviation;
                    J[b][j][k]+=4*bary_grad[a][j]*deviation;
                }
            }
        }
        require(positive_tet_domain(J,2),"curved_tet_jacobian_not_positive_throughout");
        std::array<std::array<double,30>,24> B{};
        constexpr double small=.138196601125011,large=.585410196624968;
        // CalculiX gauss3d5 uses 4 equal positive weights (1/24).
        for(int g=0;g<4;++g) {
            double L[4]={0,small,small,small};
            if(g)L[g]=large;
            L[0]=1.-L[1]-L[2]-L[3];
            Jacobian at{};
            for(int i=0;i<4;++i)for(int j=0;j<3;++j)for(int k=0;k<3;++k)at[j][k]+=L[i]*J[i][j][k];
            Jacobian inverse={cross(at[1],at[2]),cross(at[2],at[0]),cross(at[0],at[1])};
            double det=dot(at[0],inverse[0]);
            require(det>1e-9&&std::isfinite(det),"curved_tet_quadrature_jacobian");
            for(auto& row:inverse)for(double& q:row)q/=det;
            for(int n=0;n<10;++n) {
                P3 grad{};
                for(int j=0;j<3;++j) {
                    double ref;
                    if(n<4)ref=(4*L[n]-1)*bary_grad[n][j];
                    else {
                        int a=tet_edges[n-4][0],b=tet_edges[n-4][1];
                        ref=4*(L[a]*bary_grad[b][j]+L[b]*bary_grad[a][j]);
                    }
                    for(int k=0;k<3;++k)grad[k]+=ref*inverse[j][k];
                }
                const int r=g*6,c=3*n;
                B[r][c]=grad[0];B[r+1][c+1]=grad[1];B[r+2][c+2]=grad[2];
                B[r+3][c]=grad[1];B[r+3][c+1]=grad[0];B[r+4][c+1]=grad[2];B[r+4][c+2]=grad[1];
                B[r+5][c]=grad[2];B[r+5][c+2]=grad[0];
            }
        }
        require(rank(B,24,30)==24,"curved_tet_strain_rank");
    }
    bool element_geometry(const Element& e,bool defer_curved=false) const {
        std::array<P3,10> v{};
        for(int i=1;i<d.kind;++i)v[i]=sub(p(e,i),p(e,0));
        const P3& a=v[1];
        const P3& b=v[d.kind==8?3:2];
        const P3& c=v[d.kind==8?4:3];
        double s=std::max({length_scale(a),length_scale(b),length_scale(c)});
        require(s>1e-90&&s<1e90,"geometric_scale");
        double jac=dot(cross(a,b),c);
        require(jac>1e-8*s*s*s,"nonpositive_or_degenerate_element");
        const double altitude=jac/(s*s);
        if(d.kind==8||d.kind==6) {
            int plane=d.kind==8?4:3;
            bool affine=true;
            for(int i=1;i<plane;++i)affine=affine&&near_edge(sub(v[i+plane],v[i]),c,altitude);
            if(d.kind==8)affine=affine&&near_edge(sub(v[2],a),b,altitude);
            if(!affine) {
                require(d.kind==8,"nonaffine_element");
                if(!defer_curved)certify_hex8(v);
                return true;
            }
        } else if(d.kind==10) {
            for(int i=0;i<6;++i) {
                P3 middle{};
                for(int k=0;k<3;++k)middle[k]=.5*(v[tet_edges[i][0]][k]+v[tet_edges[i][1]][k]);
                if(!near_edge(v[4+i],middle,altitude)) {
                    if(!defer_curved)quadratic_tet(v,s);
                    return true;
                }
            }
        }
        return false;
    }
    void prove_curved(const std::vector<int>& pending) {
        if(pending.empty())return;
        int workers=std::min(max_workers,std::max(1,int(pending.size()/2048)));
        if(workers==1) {
            for(int id:pending)require(element_geometry(d.elements[id]),"curved_element_changed");
            nonaffine_count+=int(pending.size());
            return;
        }
        // Every worker reads fully resolved nodes/connectivity. Only its own
        // count and exception slot are written. Joining precedes classification.
        std::vector<int> checked(workers,0);
        std::vector<std::exception_ptr> errors(workers);
        auto segment=[&](int worker) {
            const size_t start=pending.size()*worker/workers;
            const size_t end=pending.size()*(worker+1)/workers;
            try {
                int count=0;
                for(size_t i=start;i<end;++i) {
                    require(element_geometry(d.elements[pending[i]]),"curved_element_changed");
                    ++count;
                }
                checked[worker]=count;
            } catch(...) {errors[worker]=std::current_exception();}
        };
        std::vector<std::thread> active;active.reserve(workers-1);
        try {
            for(int j=1;j<workers;++j)active.emplace_back(segment,j);
        } catch(...) {
            for(auto& task:active)task.join();
            throw std::runtime_error("certificate_worker_start_failed");
        }
        segment(0);
        for(auto& task:active)task.join();
        for(const auto& failure:errors)if(failure)std::rethrow_exception(failure);
        const int completed=std::accumulate(checked.begin(),checked.end(),0);
        require(size_t(completed)==pending.size(),"incomplete_curved_element_proof");
        nonaffine_count+=completed;
    }
    // Gradients at the actual two C3D6 integration points. A single affine
    // wedge has an extra zero-energy mode; it cannot use the simple rigid rank test.
    void wedge_matrix(Matrix24& B,int offset,const Element& e,const std::array<int,6>& col_node) const {
        constexpr int grad[3][2]={{-1,-1},{1,0},{0,1}};
        for(int g=0;g<2;++g) {
            const double z=(g?1.0:-1.0)/std::sqrt(3.);
            P3 a{},b{},c{};
            for(int n=0;n<6;++n) {
                auto x=sub(p(e,n),p(e,0));
                double sign=n<3?-1.:1.,weight=.5*(1+sign*z);
                for(int j=0;j<3;++j) {
                    a[j]+=x[j]*weight*grad[n%3][0];
                    b[j]+=x[j]*weight*grad[n%3][1];
                    c[j]+=x[j]*sign/6.;
                }
            }
            P3 rows[3]={cross(b,c),cross(c,a),cross(a,b)};
            const double det=dot(a,rows[0]);
            require(det>0&&std::isfinite(det),"wedge_jacobian");
            for(auto& row:rows)for(double& q:row)q/=det;
            for(int n=0;n<6;++n) {
                double sign=n<3?-1.:1.,weight=.5*(1+sign*z);
                P3 dN{};
                for(int j=0;j<3;++j)dN[j]=weight*(grad[n%3][0]*rows[0][j]+grad[n%3][1]*rows[1][j])+sign*rows[2][j]/6.;
                const int r=offset+6*g, k=3*col_node[n];
                B[r][k]=dN[0];B[r+1][k+1]=dN[1];B[r+2][k+2]=dN[2];
                B[r+3][k]=dN[1];B[r+3][k+1]=dN[0];
                B[r+4][k+1]=dN[2];B[r+4][k+2]=dN[1];
                B[r+5][k]=dN[2];B[r+5][k+2]=dN[0];
            }
        }
    }
    bool rigid_wedge_pair(const Element& a,const Element& b) const {
        std::array<int,12> union_nodes{};
        std::array<int,6> one{},two{};
        int count=6;
        for(int i=0;i<6;++i){union_nodes[i]=a.v[i];one[i]=i;}
        for(int i=0;i<6;++i) {
            auto found=std::find(union_nodes.begin(),union_nodes.begin()+count,b.v[i]);
            two[i]=int(found-union_nodes.begin());
            if(found==union_nodes.begin()+count)union_nodes[count++]=b.v[i];
        }
        if(count!=8)return false;
        Matrix24 m{};
        wedge_matrix(m,0,a,one);wedge_matrix(m,12,b,two);
        return rank(m,24,24)==18; // three translations + three rotations remain
    }
    bool rectangular() {
        if(d.kind!=8)return false;
        std::array<std::vector<double>,3> axes;
        size_t count=1;
        for(int i=0;i<3;++i) {
            auto& v=axes[i];v.reserve(d.nodes.size());
            for(const auto& node:d.nodes)v.push_back(node.p[i]);
            std::sort(v.begin(),v.end());v.erase(std::unique(v.begin(),v.end()),v.end());
            if(v.size()<2||count>d.nodes.size()/v.size())return false;
            count*=v.size();
            lattice.h.full_nodes[i]=int(v.size());
            lattice.h.spacing[i]=(v.back()-v.front())/double(v.size()-1);
            const double h=lattice.h.spacing[i];
            for(size_t j=1;j<v.size();++j)if(std::abs((v[j]-v[j-1])-h)>h*1e-9)return false;
        }
        if(count!=d.nodes.size())return false;
        const int nx=lattice.h.full_nodes[0],ny=lattice.h.full_nodes[1],nz=lattice.h.full_nodes[2];
        if(size_t(nx-1)*(ny-1)*(nz-1)!=d.elements.size())return false;
        std::vector<int> reverse(count,-1);
        std::vector<std::array<int,3>> locations(count);
        for(int n=0;n<int(count);++n) {
            auto& q=locations[n];
            for(int j=0;j<3;++j)q[j]=int(std::lower_bound(axes[j].begin(),axes[j].end(),d.nodes[n].p[j])-axes[j].begin());
            int k=lattice.cell(q[0],q[1],q[2]);
            if(reverse[k]>=0)return false;
            reverse[k]=n;
        }
        std::vector<bool> occupied(d.elements.size(),false);
        for(const auto& el:d.elements) {
            auto lo=locations[el.v[0]];
            for(int i=1;i<8;++i)for(int j=0;j<3;++j)lo[j]=std::min(lo[j],locations[el.v[i]][j]);
            int mask=0;
            for(int i=0;i<8;++i) {
                int corner=0;
                for(int j=0;j<3;++j) {
                    int v=locations[el.v[i]][j]-lo[j];
                    if(v<0||v>1)return false;
                    corner|=v<<j;
                }
                mask|=1<<corner;
            }
            if(mask!=255)return false;
            int cell=(lo[2]*(ny-1)+lo[1])*(nx-1)+lo[0];
            if(occupied[cell])return false;
            occupied[cell]=true;
        }
        lattice.node_at=std::move(reverse);
        return true;
    }
    void face_proof() {
        const int ne=int(d.elements.size());
        std::vector<Face> faces;
        faces.reserve(size_t(ne)*(d.kind==8?6:d.kind==6?5:4));
        std::vector<bool> wedge_covered;
        if(d.kind==6)wedge_covered.resize(ne,false);
        std::vector<std::array<int,3>> quadratic_edges;
        if(d.kind==10)quadratic_edges.reserve(size_t(ne)*6);
        for(int i=0;i<ne;++i) {
            const auto& e=d.elements[i];
            auto put=[&](int a,int b,int c,int q=-1) {
                std::array<int,4> ids={e.v[a],e.v[b],e.v[c],q<0?-1:e.v[q]};
                std::sort(ids.begin(),ids.end());faces.push_back({ids,i});
            };
            if(d.kind==8) {
                put(0,1,2,3);put(4,5,6,7);put(0,1,5,4);put(1,2,6,5);put(2,3,7,6);put(3,0,4,7);
            } else if(d.kind==6) {
                put(0,1,2);put(3,4,5);put(0,1,4,3);put(1,2,5,4);put(2,0,3,5);
            } else {
                put(0,1,2);put(0,1,3);put(0,2,3);put(1,2,3);
                if(d.kind==10) {
                    constexpr int ends[6][2]={{0,1},{1,2},{2,0},{0,3},{1,3},{2,3}};
                    for(int k=0;k<6;++k) {
                        int a=e.v[ends[k][0]],b=e.v[ends[k][1]];
                        quadratic_edges.push_back({std::min(a,b),std::max(a,b),e.v[4+k]});
                    }
                }
            }
        }
        if(d.kind==10) {
            std::sort(quadratic_edges.begin(),quadratic_edges.end());
            std::vector<int> first(d.nodes.size(),-1);
            for(const auto& e:d.elements)for(int k=0;k<4;++k)first[e.v[k]]=-2;
            for(size_t i=0;i<quadratic_edges.size();++i) {
                const auto& e=quadratic_edges[i];
                if(i&&quadratic_edges[i-1][0]==e[0]&&quadratic_edges[i-1][1]==e[1])
                    require(quadratic_edges[i-1][2]==e[2],"unshared_c3d10_midpoint");
                auto& used=first[e[2]];
                require(used!=-2,"c3d10_midpoint_also_used_as_corner");
                require(used==-1||quadratic_edges[used]==e,"c3d10_node_on_different_edges");
                used=int(i);
            }
        }
        std::sort(faces.begin(),faces.end(),[](const Face& a,const Face& b){return a.key<b.key;});
        Union groups(ne);
        for(size_t i=0;i<faces.size();) {
            size_t j=i+1;
            while(j<faces.size()&&faces[i].key==faces[j].key)++j;
            require(j-i<=2,"nonmanifold_face");
            if(j-i==2) {
                int a=faces[i].elem,b=faces[i+1].elem;
                const auto& key=faces[i].key;
                const int first=key[0]<0?1:0;
                const auto& ref=d.nodes[key[first]].p;
                const P3 normal=cross(sub(d.nodes[key[first+1]].p,ref),sub(d.nodes[key[first+2]].p,ref));
                auto side=[&](int element) {
                    double s=0;const int corners=d.kind==10?4:d.kind;
                    for(int k=0;k<corners;++k)s+=dot(normal,sub(p(d.elements[element],k),ref));
                    return s;
                };
                double side_a=side(a),side_b=side(b);
                require((side_a>0&&side_b<0)||(side_a<0&&side_b>0),"overlapping_or_invalid_adjacent_solids");
                groups.join(a,b);
                if(d.kind==6&&faces[i].key[0]>=0&&(!wedge_covered[a]||!wedge_covered[b])&&
                    rigid_wedge_pair(d.elements[a],d.elements[b]))wedge_covered[a]=wedge_covered[b]=true;
            }
            i=j;
        }
        require(groups.parent[groups.root(0)]==-ne,"not_face_connected");
        if(d.kind==6) {
            single_wedge=ne==1;
            require(single_wedge||std::find(wedge_covered.begin(),wedge_covered.end(),false)==wedge_covered.end(),
                "unresolved_wedge_zero_mode");
        }
    }
    void prepare() {
        require(!d.nodes.empty()&&!d.elements.empty()&&!d.sections.empty(),"incomplete_mechanical_mesh");
        require(d.nodes.size()<=size_t(INT32_MAX/3)&&d.elements.size()<=size_t(INT32_MAX/6),"mesh_index_range");
        std::sort(d.nodes.begin(),d.nodes.end(),[](const Node& a,const Node& b){return a.id<b.id;});
        d.node_index.reserve(d.nodes.size());
        P3 lo=d.nodes[0].p,hi=lo;
        // Only the routing heuristic uses these moments. No modification of the mesh.
        const bool large=d.kind==8 && d.nodes.size()>=233334;
        const P3 origin=lo;
        double sum[3]{}, moment[3][3]{};
        for(int i=0;i<int(d.nodes.size());++i) {
            require(d.node_index.emplace(d.nodes[i].id,i).second,"duplicate_node");
            if(large){
                double a[3];
                for(int j=0;j<3;++j){
                    a[j]=d.nodes[i].p[j]-origin[j];sum[j]+=a[j];
                    for(int k=0;k<=j;++k)moment[j][k]+=a[j]*a[k];
                }
            }
            for(int k=0;k<3;++k){lo[k]=std::min(lo[k],d.nodes[i].p[k]);hi[k]=std::max(hi[k],d.nodes[i].p[k]);}
        }
        for(int k=0;k<3;++k){center[k]=lo[k]*.5+hi[k]*.5;scale=std::max(scale,hi[k]-lo[k]);}
        require(scale>0&&std::isfinite(scale),"mesh_extent");
        // Use existing extent calculation. No second pass over the coordinates.
        double spans[3]={hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2]};
        std::sort(spans,spans+3);
        if(spans[1]>0)elongation=spans[2]/spans[1];
        if(large){
            // trace(C*C)/trace(C)^2, invariant to rigid rotation.
            const double inverse=1.0/static_cast<double>(d.nodes.size());
            double tr=0,norm=0;
            for(int j=0;j<3;++j)for(int k=0;k<=j;++k){
                double value=moment[j][k]-sum[j]*sum[k]*inverse;
                if(j==k)tr+=value;
                norm+=(j==k?1.:2.)*value*value;
            }
            double ratio=tr>0?norm/(tr*tr):0;
            if(std::isfinite(ratio)&&ratio>0&&ratio<=1.000001)shape_concentration=ratio;
        }
        std::vector<bool> used(d.nodes.size(),false);
        const bool defer_curved=(d.kind==10||d.kind==8)&&d.elements.size()>=8192&&max_workers>1;
        std::vector<int> pending_curved;
        element_index.reserve(d.elements.size());
        for(int i=0;i<int(d.elements.size());++i) {
            auto& e=d.elements[i];
            require(element_index.emplace(e.id,i).second,"duplicate_element");
            for(int k=0;k<d.kind;++k) {
                auto it=d.node_index.find(e.v[k]);require(it!=d.node_index.end(),"unknown_element_node");
                e.v[k]=it->second;used[it->second]=true;
                for(int j=0;j<k;++j)require(e.v[j]!=e.v[k],"repeated_element_node");
            }
            if(element_geometry(e,defer_curved)) {
                if(defer_curved)pending_curved.push_back(i);else ++nonaffine_count;
            }
        }
        prove_curved(pending_curved);
        require(std::find(used.begin(),used.end(),false)==used.end(),"unused_node");
        std::vector<bool> assigned(d.elements.size(),false);
        has_density.resize(d.elements.size(),false);
        for(const auto& s:d.sections) {
            auto mat=d.materials.find(s.second);require(mat!=d.materials.end()&&mat->second[2]==1,"missing_elastic_material");
            if(d.elastic[2]==0)d.elastic=mat->second;
            else if(d.elastic!=mat->second)d.uniform_material=false;
            auto it=d.esets.find(s.first);require(it!=d.esets.end()&&!it->second.empty(),"missing_section_set");
            auto& ids=it->second;std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
            for(int id:ids) {
                auto e=element_index.find(id);require(e!=element_index.end(),"unknown_section_element");
                require(!assigned[e->second],"overlapping_sections");assigned[e->second]=true;
                has_density[e->second]=d.densities.count(s.second)!=0;
            }
        }
        require(std::find(assigned.begin(),assigned.end(),false)==assigned.end(),"unassigned_element");
        for(const auto& s:d.nsets)for(int id:s.second)require(d.node_index.count(id)!=0,"unknown_nset_node");
        for(const auto& s:d.esets)for(int id:s.second)require(element_index.count(id)!=0,"unknown_elset_element");
        if(nonaffine_count||!rectangular())face_proof();
    }
    int restrained(const std::vector<unsigned char>& fixed) const {
        int free=0;
        double basis[6][6]{};
        int rank6=0;
        for(int n=0;n<int(d.nodes.size());++n) {
            const auto& p0=d.nodes[n].p;
            const double x=(p0[0]-center[0])/scale,y=(p0[1]-center[1])/scale,z=(p0[2]-center[2])/scale;
            double rows[3][6]={{1,0,0,0,z,-y},{0,1,0,-z,0,x},{0,0,1,y,-x,0}};
            for(int k=0;k<3;++k) {
                if(!(fixed[n]&(1<<k))){++free;continue;}
                if(rank6==6)continue;
                auto& v=rows[k];
                for(int pass=0;pass<2;++pass)for(int j=0;j<rank6;++j) {
                    double dp=0;for(int c=0;c<6;++c)dp+=v[c]*basis[j][c];
                    for(int c=0;c<6;++c)v[c]-=dp*basis[j][c];
                }
                double norm=0;for(double q:v)norm+=q*q;
                if(norm>1e-14){for(int c=0;c<6;++c)basis[rank6][c]=v[c]/std::sqrt(norm);++rank6;}
            }
        }
        require(rank6==6&&free>0,"unrestrained_rigid_motion_or_no_equations");
        if(single_wedge) {
            Matrix24 m{},restricted{};
            const auto& e=d.elements[0];wedge_matrix(m,0,e,{0,1,2,3,4,5});
            int cols=0;
            for(int i=0;i<6;++i)for(int k=0;k<3;++k)if(!(fixed[e.v[i]]&(1<<k))) {
                for(int r=0;r<12;++r)restricted[r][cols]=m[r][3*i+k];
                ++cols;
            }
            require(rank(restricted,12,cols)==cols,"single_wedge_zero_mode");
        }
        return free;
    }
    bool grid_for(const std::vector<unsigned char>& fixed,Grid& grid) const {
        if(lattice.node_at.empty()||!d.uniform_material||!(d.elastic[1]>0))return false;
        GridHeader h=lattice.h;
        std::memcpy(h.magic,"CCXFD01",8);
        h.mu=d.elastic[0]/(2*(1+d.elastic[1]));
        h.lambda=d.elastic[0]*d.elastic[1]/((1+d.elastic[1])*(1-2*d.elastic[1]));
        if(!std::isfinite(h.mu)||!std::isfinite(h.lambda)||h.mu<=0||h.lambda<=0)return false;
        // mastruct.c assigns the unconstrained mechanical equations in ascending
        // actual node label order, then displacement direction 1,2,3 within a node.
        std::vector<std::array<int,3>> eq(fixed.size());
        for(size_t i=0;i<fixed.size();++i)for(int c=0;c<3;++c)
            eq[i][c]=(fixed[i]&(1<<c))?-1:h.total_n++;
        std::vector<int> maps;maps.reserve(h.total_n);
        for(int c=0;c<3;++c) {
            int lo[3]={h.full_nodes[0],h.full_nodes[1],h.full_nodes[2]},hi[3]={-1,-1,-1};
            int count=0;
            for(int z=0;z<h.full_nodes[2];++z)for(int y=0;y<h.full_nodes[1];++y)for(int x=0;x<h.full_nodes[0];++x) {
                if(eq[lattice.node_at[lattice.cell(x,y,z)]][c]<0)continue;
                int coord[3]={x,y,z};
                for(int j=0;j<3;++j){lo[j]=std::min(lo[j],coord[j]);hi[j]=std::max(hi[j],coord[j]);}
                ++count;
            }
            if(count==0)return false;
            size_t product=1;
            bool constrained=false;
            for(int j=0;j<3;++j) {
                if(lo[j]>1||hi[j]<h.full_nodes[j]-2)return false;
                h.ends[c][j]=(lo[j]==1?1:0)|(hi[j]==h.full_nodes[j]-2?2:0);
                constrained|=h.ends[c][j]!=0;
                product*=size_t(hi[j]-lo[j]+1);
            }
            if(!constrained||product!=size_t(count))return false;
            for(int z=lo[2];z<=hi[2];++z)for(int y=lo[1];y<=hi[1];++y)for(int x=lo[0];x<=hi[0];++x) {
                int k=eq[lattice.node_at[lattice.cell(x,y,z)]][c];if(k<0)return false;
                maps.push_back(k);
            }
        }
        if(maps.size()!=size_t(h.total_n))return false;
        grid.header=h;grid.map=std::move(maps);return true;
    }
};
}
