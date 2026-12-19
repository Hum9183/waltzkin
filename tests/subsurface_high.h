// Normal-view half-space experiment. All distances are in extinction lengths.
namespace lut {
namespace high {
constexpr int knots=160, levels=100;
using Curve=std::array<double,levels+1>;
constexpr double target(int k) { return .01*k; }

// Discretize the isotropic half-space reflection law (d'Eon & McCormick,
// Eqs. 66, 77, 78). Normalize each row to its directional albedo.
template<int N> struct Medium {
    using Row=std::array<double,N>;
    std::array<Row,N> p{};
    static double mu(int i) { return (i+.5)/N; }
    void build(double loss)
    {
        const double a=1-loss*loss;
        Row h{},next{};
        h.fill(1);
        for (int it=0;it<80;++it) {
            double delta=0;
            for (int i=0;i<N;++i) {
                double v=0;
                for (int j=0;j<N;++j) v+=mu(j)*h[j]/(mu(i)+mu(j));
                next[i]=.5*(h[i]+1/(loss+.5*a*v/N));
                delta=std::max(delta,std::abs(next[i]-h[i]));
            }
            h=next;
            if (delta<1.e-12) break;
        }
        for (int i=0;i<N;++i) {
            double sum=0;
            for (int j=0;j<N;++j) sum+=p[i][j]=mu(j)*h[j]/(mu(i)+mu(j));
            for (double& v:p[i]) v*=(1-loss*h[i])/sum;
        }
    }
};

template<int N> struct Boundary {
    using Row=typename Medium<N>::Row;
    Row entry{},escape{};
    std::array<Row,N> reflect{};
    static int bin(float z) { return std::clamp(int(std::abs(z)*N),0,N-1); }
    bool sample(float eta,float rough,std::uint32_t rng)
    {
        const float ggx=rough*rough;
        constexpr int count=65536;
        for (int i=0;i<count;) {
            auto h=sampleDielectricBoundary(up,up,ggx,eta,rng);
            if (!h) return false;
            if (h->transmitted) {
                entry[bin(h->direction.z)]+=1./count;
                ++i;
            }
        }
        for (int i=0;i<N;++i) {
            constexpr int samples=8192;
            for (int j=0;j<samples;++j) {
                const float z=(i+(j+.5f)/samples)/N;
                auto h=sampleDielectricBoundary(down,{std::sqrt(1-z*z),0,-z},ggx,1/eta,rng);
                if (!h) return false;
                if (h->transmitted) escape[i]+=1./samples;
                else reflect[i][bin(h->direction.z)]+=1./samples;
            }
        }
        return true;
    }
    double evaluate(const Medium<N>& medium) const
    {
        // Solve v = M (escape + reflect v) for all inward directions.
        Row v{},b{};
        for (int it=0;it<512;++it) {
            for (int i=0;i<N;++i) {
                b[i]=escape[i];
                for (int j=0;j<N;++j) b[i]+=reflect[i][j]*v[j];
            }
            double delta=0;
            for (int i=0;i<N;++i) {
                double next=0;
                for (int j=0;j<N;++j) next+=medium.p[i][j]*b[j];
                delta=std::max(delta,std::abs(next-v[i]));
                v[i]=next;
            }
            if (delta<1.e-10) {
                double r=0;
                for (int i=0;i<N;++i) r+=v[i]*entry[i];
                return r;
            }
        }
        return -1;
    }
};

double lossAt(int j) { return std::pow(double(j)/knots,2); }
constexpr int rows=21, cols=5;
using Table=std::array<Curve,rows*cols>;
bool build(Table& table)
{
    std::vector<Medium<32>> media(knots+1);
    for (int k=0;k<=knots;++k) media[k].build(lossAt(k));
    std::atomic<bool> ok{true};
    parallel(rows*cols,[&](int index) {
        Boundary<32> b;
        if (!b.sample(1.f+.1f*(index/cols),.25f*(index%cols),5231+index*997)) {
            ok=false;
            return;
        }
        auto& curve=table[index]; // Store sqrt(1-alpha), including exact white.
        int k=levels-1;
        double last=1;
        for (int j=1;j<=knots && k>=0;++j) {
            const double value=b.evaluate(media[j]);
            if (!(value>=0 && value<last)) { ok=false; return; }
            while (k>=0 && target(k)>=value) {
                const double t=(last-target(k))/(last-value);
                curve[k]=lossAt(j-1)+t*(lossAt(j)-lossAt(j-1));
                --k;
            }
            last=value;
        }
        if (k>=0) ok=false;
    });
    return ok;
}

double lookupLoss(const Table& table,double eta,double rough,double c)
{
    const double x=(eta-1)*10,y=rough*4,z=c*100;
    const int i=std::clamp(int(x),0,rows-2),j=std::clamp(int(y),0,cols-2);
    const int k=std::clamp(int(z),0,levels-1);
    double result=0;
    for (int u=0;u<2;++u) for (int v=0;v<2;++v) {
        const auto& row=table[(i+u)*cols+j+v];
        result+=(u?x-i:1-(x-i))*(v?y-j:1-(y-j))*(row[k]+(row[k+1]-row[k])*(z-k));
    }
    return result;
}

// Count the subset of half-space paths that never cross a virtual box.
// No reflection at the sides or bottom is included in this diagnostic.
bool checkWalk(const Table& table,float eta,float rough,std::uint32_t rng)
{
    constexpr int count=16384, limit=131072;
    constexpr double targets[]={.805,.905,.955,.985,.995,.999};
    constexpr int size=6;
    double logA[size]{},sum[size]{},sq[size]{},shortSum[size]{},front[size]{};
    for (int i=0;i<size;++i) {
        const double s=lookupLoss(table,eta,rough,targets[i]);
        logA[i]=std::log1p(-s*s);
    }
    int censored=0;
    const float ggx=rough*rough;
    for (int i=0;i<count;) {
        auto entry=sampleDielectricBoundary(up,up,ggx,eta,rng);
        if (!entry) return false;
        if (!entry->transmitted) continue;
        ++i;
        double x=0,y=0,z=0;
        auto w=entry->direction;
        bool inCube=true;
        int steps=0;
        while (steps<=limit) {
            const double t=-std::log1p(-double(random01(rng)));
            const bool hit=z+t*w.z>0;
            const double d=hit ? -z/w.z : t;
            x+=d*w.x; y+=d*w.y; z+=d*w.z;
            inCube=inCube && std::abs(x)<128 && std::abs(y)<128 && z>-256;
            if (!hit) {
                ++steps;
                const float cosine=2*random01(rng)-1, phi=2*pi*random01(rng);
                const float r=std::sqrt(1-cosine*cosine);
                w={r*std::cos(phi),r*std::sin(phi),cosine};
                continue;
            }
            z=0;
            auto exit=sampleDielectricBoundary(down,{-w.x,-w.y,-w.z},ggx,1/eta,rng);
            if (!exit) return false;
            if (!exit->transmitted) { w=exit->direction; continue; }
            for (int k=0;k<size;++k) {
                const double v=std::exp(steps*logA[k]);
                sum[k]+=v;
                sq[k]+=v*v;
                if (steps<=8192) shortSum[k]+=v;
                if (inCube) front[k]+=v;
            }
            break;
        }
        if (steps>limit) ++censored;
    }
    bool ok=true;
    for (int i=0;i<size;++i) {
        const double lower=sum[i]/count;
        const double upper=lower+double(censored)/count*std::exp(limit*logA[i]);
        const double se=std::sqrt(std::max(0.,sq[i]/count-lower*lower)/count);
        std::printf("WALK %.2f %.3f %.3f %.7f %.7f %.7f %.7f %.7f\n",
                    eta,rough,targets[i],shortSum[i]/count,lower,upper,se,front[i]/count);
        ok &= lower<=targets[i]+.005+5*se && upper>=targets[i]-.005-5*se;
    }
    return ok;
}

// Compare the production estimator with unit-albedo walks reweighted at exit.
// Both use the same closed mesh, so side leakage is observable separately.
bool compareVolume(const Table& table,const EnvironmentLighting& env)
{
    const auto cube=furnaceCube();
    if (!cube.mesh) return false;
    std::atomic<bool> ok{true};
    parallel(12,[&](int index) {
        auto object=cube;
        auto& m=object.material;
        m.ior=index%2 ? 1.75f : 1.35f;
        m.roughness=.375f;
        const int thickness=32<<(index/2%3);
        const float distance=2.f/thickness;
        m.meanFreePath={distance,distance,distance};
        countUnweightedWalk=index>=6;
        constexpr int samples=16384;
        std::vector<SpherePath> paths;
        int lost=0;
        for (double c:{.505,.805,.955,.995,.999,1.}) {
            const float s=float(lookupLoss(table,m.ior,m.roughness,c));
            const float a=countUnweightedWalk ? 1.f : 1-s*s;
            m.scatteringAlbedo={a,a,a};
            const double logA=std::log1p(-double(s)*s);
            double sum=0,sq=0,side=0,peak=0,steps=0;
            double rounded=0;
            int entered=0;
            std::uint32_t rng=197773u+index*3109u;
            const bool reuse=!paths.empty();
            for (int i=0;i<(reuse?int(paths.size()):samples);++i) {
                double v=1;
                if (reuse) {
                    spherePath=paths[i];
                } else {
                    spherePath={};
                    const auto l=traceSurface(env,{},up,up,up,up,object,false,2,rng,false,true,
                                              MetalScattering::KullaConty,false,allLightingComponents);
                    if (l.terms[3].x>0) continue;
                    v=l.terms[subsurfaceTerm].x+l.terms[transmissionTerm].x;
                    if (countUnweightedWalk) {
                        if (v==0) {
                            std::printf("LOST %.2f %d %d %u\n",m.ior,thickness,i,spherePath.volumeHits);
                            ++lost;
                        }
                        else if (!(std::abs(v-1)<.0001)) ok=false;
                        paths.push_back(spherePath);
                    }
                }
                ++entered;
                steps+=spherePath.volumeHits;
                if (countUnweightedWalk) {
                    if (dot(spherePath.exit,spherePath.exit)==0) continue;
                    v=std::exp(logA*spherePath.volumeHits);
                }
                if (spherePath.exitPosition.z<.99999f) { side+=v; continue; }
                if (countUnweightedWalk) rounded+=std::pow(double(1-s*s),double(spherePath.volumeHits));
                peak=std::max(peak,v);
                sum+=v;
                sq+=v*v;
            }
            const double mean=sum/entered;
            const double se=std::sqrt(std::max(0.,sq/entered-mean*mean)/entered);
            if (!entered || lost!=0 || !std::isfinite(mean+se+side) ||
                (countUnweightedWalk && (peak>1.0001 || (c==1 && std::abs(mean+side/entered-1)>.0001)))) ok=false;
            std::printf("VOLUME %s %.2f %d %.3f %.7f %.7f %.7f %.4f %.2f %d %.9f\n",
                        countUnweightedWalk?"reference":"normal",m.ior,thickness,c,
                        mean,side/entered,se,peak,steps/entered,lost,countUnweightedWalk?rounded/entered-mean:0);
            if (countUnweightedWalk && thickness==128 && c==.505 && std::abs(mean-c)>.02) ok=false;
        }
        countUnweightedWalk=false;
    });
    return ok;
}

bool compareHigh(const EnvironmentLighting& env)
{
    Table table{};
    if (!build(table)) return false;
    std::atomic<bool> ok{true};
    parallel((rows-1)*(cols-1),[&](int index) {
        const float eta=1.05f+.1f*(index/4),rough=.125f+.25f*(index%4);
        Boundary<64> b;
        if (!b.sample(eta,rough,412801+index*1223)) { ok=false; return; }
        Medium<64> m;
        for (double c : {0.,.005,.015,.055,.185,.355,.505,.705,.795,.805,.855,.905,.955,.985,.995,.999,1.}) {
            const float s=float(lookupLoss(table,eta,rough,c));
            m.build(s);
            const double ref=b.evaluate(m);
            const float a=1-s*s;
            m.build(std::sqrt(1.-a));
            const double stored=b.evaluate(m);
            m.build(std::exp(c*(-11.43+c*(15.38-13.91*c))*.5));
            const double disney=b.evaluate(m);
            if (!(std::abs(stored-c)<.005 && std::abs(ref-c)<.005 && disney>=0)) ok=false;
            std::printf("HIGH %.2f %.3f %.3f %.9f %.9f %.9f %.9f\n",eta,rough,c,ref,stored,disney,a);
        }
    });
    for (int i : {5,13,37}) {
        if (!checkWalk(table,1.1f+.2f*(i/4),.375f,231178+331*i)) ok=false;
    }
    return ok && compareVolume(table,env);
}
} // namespace high
} // namespace lut
