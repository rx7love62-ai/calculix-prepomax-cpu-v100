// Included in ccx_cert::detail. Full integration C3D8 only.
// Reject inconclusive shapes. Never modify coordinates, analysis deck or material.
inline void certify_hex8(const std::array<P3,10>& rel) {
    constexpr int corner[8][3]={{0,0,0},{1,0,0},{1,1,0},{0,1,0},
                                 {0,0,1},{1,0,1},{1,1,1},{0,1,1}};
    double s=0;
    for(int k=1;k<8;++k)s=std::max(s,length_scale(rel[k]));
    require(std::isfinite(s)&&s>1e-90&&s<1e90,"hex8_extent");
    P3 u[8]{};
    for(int k=0;k<8;++k)for(int j=0;j<3;++j)u[k][j]=rel[k][j]/s;
    auto eval=[&](double x,double y,double z,P3 (&grad)[8],P3 (&inv)[3]){
        P3 a{},b{},c{};
        for(int k=0;k<8;++k){
            const auto& h=corner[k];
            double r=h[0]?x:1-x,t=h[1]?y:1-y,w=h[2]?z:1-z;
            grad[k]={(h[0]?1.:-1.)*t*w,(h[1]?1.:-1.)*r*w,(h[2]?1.:-1.)*r*t};
            for(int j=0;j<3;++j){
                a[j]+=u[k][j]*grad[k][0];b[j]+=u[k][j]*grad[k][1];c[j]+=u[k][j]*grad[k][2];
            }
        }
        inv[0]=cross(b,c);inv[1]=cross(c,a);inv[2]=cross(a,b);
        return dot(a,inv[0]);
    };
    // det(J) of a trilinear map is at most quadratic in each variable.
    // Convert its 3x3x3 samples to tensor Bernstein coefficients. Positivity
    // of ALL coefficients bounds the whole cell including edges and faces.
    P3 grad[8]{},adj[3]{};
    double coeff[27]{};
    for(int k=0;k<27;++k)coeff[k]=eval(.5*(k%3),.5*((k/3)%3),.5*(k/9),grad,adj);
    for(int stride:{1,3,9})for(int k=0;k<27;++k)if((k/stride)%3==1)
        coeff[k]=2*coeff[k]-.5*(coeff[k-stride]+coeff[k+stride]);
    for(double v:coeff)require(std::isfinite(v)&&v>1e-8,"hex8_unproven_jacobian");
    // Use actual 2x2x2 integration points. Require exactly six rigid modes.
    std::array<std::array<double,24>,48> B{};
    constexpr double d=.28867513459481288225;
    for(int g=0;g<8;++g) {
        const double det=eval(.5+((g&1)?d:-d),.5+((g&2)?d:-d),.5+((g&4)?d:-d),grad,adj);
        require(det>1e-8&&std::isfinite(det),"hex8_gauss_jacobian");
        for(int k=0;k<8;++k) {
            P3 q{};
            for(int j=0;j<3;++j)for(int p=0;p<3;++p)q[j]+=grad[k][p]*adj[p][j]/det;
            int r=g*6,j=3*k;
            B[r][j]=q[0]; B[r+1][j+1]=q[1]; B[r+2][j+2]=q[2];
            B[r+3][j]=q[1]; B[r+3][j+1]=q[0]; B[r+4][j+1]=q[2];
            B[r+4][j+2]=q[1]; B[r+5][j]=q[2]; B[r+5][j+2]=q[0];
        }
    }
    require(rank(B,48,24)==18,"hex8_strain_rank");
}
