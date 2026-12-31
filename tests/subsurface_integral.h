// Independent single-exit integral and a comparison with the two MIS terms.
namespace integral {
constexpr double circlePi = 3.14159265358979323846;
struct Case {
    float eta, roughness, m;
    bool volume;
};

struct Node { double x, weight; };
using Rule = std::vector<Node>;

// Gauss-Legendre on [0,1].
Rule quadrature(int n)
{
    Rule nodes;
    for (int i=0;i<n;++i) {
        double z=std::cos(circlePi*(i+.75)/(n+.5));
        for (int pass=0;pass<20;++pass) {
            double p=1, prev=0;
            for (int k=1;k<=n;++k) {
                const double next=((2*k-1)*z*p-(k-1)*prev)/k;
                prev=p;
                p=next;
            }
            const double derivative=n*(prev-z*p)/(1-z*z);
            if (std::abs(p/derivative)<1e-15) {
                nodes.push_back({(1+z)/2,1/((1-z*z)*derivative*derivative)});
                break;
            }
            z-=p/derivative;
        }
    }
    if (int(nodes.size())!=n) throw std::runtime_error("Invalid quadrature");
    return nodes;
}

// Total probability of leaving through the first facet. Integrate facet
// angles directly, without a refraction Jacobian or light-direction PDF.
template<class F>
double escape(const Rule& nodes, double angle, double eta, double alpha, F record)
{
    const double c=std::cos(angle), critical=std::sqrt(1-1/(eta*eta));
    const auto shape=[alpha](double cosine) {
        return .5*(1+std::sqrt(1+alpha*alpha*(1/(cosine*cosine)-1)));
    };
    const double a=shape(c), logA=std::lgamma(a);
    double total=0;
    for (auto [x,wx]:nodes) {
        // Stretch the polar angle to resolve the narrow GGX peak.
        const double u=x*circlePi/2, slope=alpha*std::tan(u);
        const double z=1/std::sqrt(1+slope*slope), sine=slope*z;
        const double dBeta=alpha*z*z/(std::cos(u)*std::cos(u))*circlePi/2;
        const double denom=sine*sine+alpha*alpha*z*z;
        const double D=alpha*alpha/(circlePi*denom*denom);
        // Bound facet azimuth by total internal reflection and the horizon.
        const double limit=c/z;
        const double minQ=limit>=critical ? critical : .5*(limit+critical*critical/limit);
        const double span=std::sin(angle)*sine;
        const double phiMax=std::acos(std::clamp((minQ-c*z)/span,-1.,1.));
        if (phiMax==0) continue;
        double sum=0;
        for (auto [v,wv]:nodes) {
            const double q=c*z+span*std::cos(phiMax*(1-v*v));
            if (q<=critical) continue;
            const double b=std::sqrt(std::max(0.,1-eta*eta*(1-q*q)));
            const double y=eta*c+(b-eta*q)*z;
            if (y<=0) continue;
            const double rs=(eta*q-b)/(eta*q+b), rp=(q-eta*b)/(q+eta*b);
            const double h=shape(y);
            const double beta=std::exp(logA+std::lgamma(h)-std::lgamma(a+h));
            const double weight=wv*4*v*phiMax*q*(1-.5*(rs*rs+rp*rp))*beta;
            sum+=weight;
            record(eta+(b-eta*q)*q,(b-eta*q)*(z-c*q)/std::sin(angle),
                   wx*dBeta*sine*D*weight/c);
        }
        total+=wx*dBeta*sine*D*sum/c;
    }
    return total;
}

// Radial density of j. For uniform volume starts, integrate the first
// exponential flight backwards from j until reaching the sphere.
double radial(const Rule& nodes, Case test, double r)
{
    if (!test.volume) return std::exp(-r/test.m)/test.m;
    double mass=0;
    for (auto [x,w]:nodes) {
        const double s=r*(2*x-1);
        mass+=w*(-std::expm1(-(std::sqrt(1-r*r+s*s)-s)/test.m));
    }
    return 3*r*r*mass;
}

double reference(Case test, int order)
{
    const Rule nodes=quadrature(order);
    const double split=std::asin(1./test.eta);
    double total=0;
    for (int part=0;part<2;++part) {
        const double lo=part ? split : 0, hi=part ? circlePi/2 : split;
        for (auto [x,wx]:nodes) {
            const double angle=lo+x*(hi-lo), c=std::cos(angle), impact=std::sin(angle);
            double flight=0;
            // mu=sin(theta), impact=r*cos(theta), dr dmu=dImpact dTheta.
            for (auto [v,wv]:nodes) {
                const double theta=(2*v-1)*(circlePi/2-angle);
                const double r=impact/std::cos(theta), t=c-r*std::sin(theta);
                flight+=wv*radial(nodes,test,r)*std::exp(-t/test.m);
            }
            total+=wx*(hi-lo)*c*(circlePi/2-angle)*flight*
                escape(nodes,angle,test.eta,double(test.roughness)*test.roughness,
                       [](double,double,double){});
        }
    }
    // Rotational symmetry gives a uniform exit direction. Normalize the
    // disk solid angle by its projected solid angle.
    return total/(4*circlePi)*2/(1+std::cos(.265*circlePi/180));
}

using V=waltzkin::Vec3;
V direction(std::uint32_t& rng)
{
    const float z=2*random01(rng)-1, phi=2*pi*random01(rng);
    const float r=std::sqrt(1-z*z);
    return {r*std::cos(phi),r*std::sin(phi),z};
}

struct Batch { double ordinary=0, combined=0, extra=0; };
constexpr int count=1<<17;

Batch sample(Case test, unsigned seed, float offset=0, double angle=0)
{
    Sphere sphere{{},1,{}};
    sphere.material.ior=test.eta;
    sphere.material.scatteringAlbedo={1,1,1};
    const float x=float(std::sin(angle)), z=float(std::cos(angle));
    DirectLight light{{x,0,z},{z,0,-x},{0,1,0},{1000,1000,1000}};
    const float inv=1/test.eta, alpha=test.roughness*test.roughness;
    std::mt19937 seeds(seed);
    snee::Sampler sampler{1,0,true};
    Batch result;
    for (int trial=0;trial<count;++trial) {
        std::uint32_t rng=seeds();
        sampler.stream=seeds();
        V i{0,0,offset};
        if (test.volume) {
            const float radius=std::cbrt(random01(rng));
            i=snee::advance({},direction(rng),radius);
        }
        V out{};
        sampler.added={};
        snee::connect(sampler,sphere,i,{1,1,1},test.m,alpha,inv*inv,light,{},out);
        result.extra+=out.x/count;
        result.combined+=out.x/count;

        const float r=-test.m*std::log1p(-random01(rng));
        const V j=snee::advance(i,direction(rng),r);
        if (dot(j,j)>=1) continue;
        const V v=direction(rng);
        const float b=dot(j,v), t=b+std::sqrt(b*b+(1-dot(j,j)));
        if (random01(rng)>=std::exp(-t/test.m)) continue;
        const V k=snee::advance(j,v,-t), n=unitVector(k);
        const float u=random01(rng), az=random01(rng);
        float axial;
        const V l=light.sample(u,az,axial);
        if (dot(n,l)<=0) continue;
        DielectricLightSample ls{l};
        sampleDielectricBoundary({-n.x,-n.y,-n.z},v,alpha,inv,rng,&ls);
        const double value=ls.firstDensity/axial/count;
        result.ordinary+=value;
        result.combined+=value*snee::forwardWeight(sampler.rate,sphere,i,k,n,v,l,r,t,test.m,alpha);
    }
    return result;
}

bool compare(Case test, double ref, double drift, int batches, unsigned seed, float offset, double angle)
{
    bool ok=true;

    std::vector<Batch> results(batches);
    lut::parallel(batches,[&](int i){results[i]=sample(test,seed+i,offset,angle);});
    auto report=[&](const char* name, double Batch::*field) {
        double mean=0, variance=0;
        for (auto b:results) mean+=(b.*field)/batches;
        for (auto b:results) variance+=std::pow((b.*field)-mean,2);
        const double se=std::sqrt(variance/(batches*(batches-1)));
        printf("  %s %.9g error %+.4f%% SE %.4f%% z %+.3f\n",
            name,mean,100*(mean/ref-1),100*se/ref,(mean-ref)/se);
        ok &= se>0 && std::isfinite(se) && std::abs(mean-ref)<=5*se+drift;
    };
    report("ordinary",&Batch::ordinary);
    report("combined",&Batch::combined);
    double extra=0;
    for (auto b:results) extra+=b.extra/batches;
    printf("  additional term %.2f%% of reference\n",100*extra/ref);
    ok &= extra>0;
    fflush(stdout);
    return ok;
}

// Compare shared forward and reverse flights to three scalar quadratures.
// Start uniformly in volume so the connection rate varies with depth.
using SharedBatches = std::vector<std::array<double,3>>;
bool checkShared(float multiplier=1.f, unsigned seed=45820, SharedBatches* lowRoughness=nullptr,
                 double distanceMix=0, V albedo={.93f,.77f,.51f}, int batchCount=64)
{
    Sphere s{{},1,{}};
    auto& mat=s.material;
    mat.ior=1.3f;
    mat.meanFreePath={.6f,.3f,.15f};
    mat.scatteringAlbedo=albedo;
    const V start{.6f,.8f,1};
    const float inv=1/mat.ior;
    DirectLight light{{0,0,1},{1,0,0},{0,1,0},{1000,1000,1000}};
    const int batches=lowRoughness ? 4096 : batchCount;
    bool passed=true;
    for (float rough : {.1f,.5f,.9f}) {
        if (lowRoughness && rough>.1f) continue;
        mat.roughness=rough;
        const float alpha=rough*rough;
        const float rate=multiplier*snee::connectionRate(s,light,subsurfaceComponent);
        SharedBatches rows(batches);
        lut::parallel(batches,[&](int index){
            rgbWalk::enabled=true;
            std::mt19937 seeds(seed+index);
            for (int trial=0;trial<count/4;++trial) {
                std::uint32_t rng=seeds();
                snee::Sampler sampler{rate,static_cast<unsigned>(seeds()),true};
                sampler.distanceMix=distanceMix;
                const float radius=std::cbrt(random01(rng));
                const V i=snee::advance({},direction(rng),radius);
                V out{};
                snee::connect(sampler,s,i,start,.6f,alpha,inv*inv,light,{},out);
                auto forward=[&]() {
                    V weight=start;
                    const float r=rgbWalk::sample(mat,2,weight,rng);
                    const V j=snee::advance(i,direction(rng),r);
                    if (dot(j,j)>=1) return;
                    weight=product(weight,mat.scatteringAlbedo);
                    const V v=direction(rng);
                    const float b=dot(j,v), t=b+std::sqrt(b*b+1-dot(j,j));
                    if (rgbWalk::sample(mat,t,weight,rng)<t) return;
                    const V k=snee::advance(j,v,-t), n=unitVector(k);
                    const float u=random01(rng), az=random01(rng);
                    float axial;
                    const V l=light.sample(u,az,axial);
                    if (dot(n,l)<=0) return;
                    DielectricLightSample ls{l};
                    sampleDielectricBoundary({-n.x,-n.y,-n.z},v,alpha,inv,rng,&ls);
                    const double w=snee::forwardWeight(rate,s,i,k,n,v,l,r,t,.6f,alpha,false,start);
                    out=snee::advance(out,weight,float(w*ls.firstDensity/axial));
                };
                forward();
                int c=0;
                for (float value:{out.x,out.y,out.z}) rows[index][c++]+=double(value)/(count/4);
            }
            rgbWalk::enabled=false;
        });
        const V scale=product(start,mat.scatteringAlbedo);
        const float lengths[]={mat.meanFreePath.x,mat.meanFreePath.y,mat.meanFreePath.z};
        int c=0;
        for (float factor:{scale.x,scale.y,scale.z}) {
            const Case test{mat.ior,rough,lengths[c],true};
            const double ref=factor*reference(test,128);
            const double drift=std::abs(ref-factor*reference(test,64));
            double mean=0,sq=0;
            for (auto& row:rows) mean+=row[c]/batches;
            for (auto& row:rows) sq+=std::pow(row[c]-mean,2);
            const double se=std::sqrt(sq/(batches*(batches-1)));
            printf("rough %.1f ch %d ref %.8g mean %.8g SE %.6g z %+.3f drift %.6g%%\n",
                   rough,c,ref,mean,se,(mean-ref)/se,100*drift/ref);
            passed &= se>0 && drift<.001*ref && std::abs(mean-ref)<=5*se+drift;
            ++c;
        }
        if (lowRoughness) *lowRoughness=std::move(rows);
    }
    return passed;
}

bool checkSharedAlbedos()
{
    if (!checkShared()) return false;
    // Exercise the proposal floor while retaining nonzero scalar references.
    std::puts("Low scattering albedo (0.05, 0.3, 0.9)");
    return checkShared(1.f,45820,nullptr,0,{.05f,.3f,.9f},256);
}

// Integrate the weighted proposal on a single ray, before visibility or MIS.
// The zeroth and first moments must match the RGB exponential mixture.
bool checkDistanceMoments(double beta)
{
    waltzkin::Material mat;
    mat.meanFreePath={.5f,.2f,.1f};
    mat.scatteringAlbedo={1,1,1};
    const V weights{.5f,.25f,.25f};
    const double expected=.5*mat.meanFreePath.x+.25*mat.meanFreePath.y+.25*mat.meanFreePath.z;
    constexpr int n=32768;
    for (V i : {V{.02f,0,.12f}, V{0,0,.12f}, V{.3f,0,.12f}, V{.01f,0,-.12f}}) {
        double mass=0, mean=0;
        bool changed=false;
        // For these three mixing rates the 16 strata cover every RGB
        // interval exactly, including after remapping the selector.
        for (int j=0;j<16;++j) for (int k=0;k<n;++k) {
            const auto f=distanceTest::sample(i,{},V{0,0,1},mat,weights,beta,
                                              (j+.5f)/16,(k+.5f)/n);
            if (!(f.t>=0 && std::isfinite(f.t) && f.weight>=0 && f.weight<=1/(1-beta))) return false;
            mass+=f.weight;
            mean+=f.weight*f.t;
            changed |= f.weight!=1;
        }
        mass/=16*n;
        mean/=16*n;
        printf("t0 %.3f width %.3f mass %.8f mean %.8f\n",i.z,i.x,mass,mean);
        if (changed!=(i.z>i.x) || std::abs(mass-1)>2.e-4 || std::abs(mean-expected)>2.e-4)
            return false;
    }
    return true;
}

// Keep the original MIS weights and change only the reverse flight proposal.
bool checkDistances()
{
    bool ok=true;
    for (double beta : {0., .25, .5, .75}) {
        printf("Equiangular distance mix %.2f\n",beta);
        if (beta>0) ok &= checkDistanceMoments(beta);
        ok &= checkShared(1.f,45820,nullptr,beta);
    }
    return ok;
}

// Use the same forward draws and nested connection trials for all three rates.
bool checkSharedRates()
{
    SharedBatches mid, other;
    constexpr unsigned seed=65820;
    bool ok=checkShared(1.f/3,seed,&mid);
    for (float rate : {1.f,0.f}) {
        printf("Control multiplier %.0f\n",rate);
        ok &= checkShared(rate,seed,&other);
        const double n=double(mid.size());
        for (int c=0;c<3;++c) {
            double mean=0,sq=0;
            for (size_t i=0;i<mid.size();++i) mean+=(mid[i][c]-other[i][c])/n;
            for (size_t i=0;i<mid.size();++i) sq+=std::pow(mid[i][c]-other[i][c]-mean,2);
            const double se=std::sqrt(sq/(n*(n-1)));
            printf("Paired 1/3 minus %.0f ch %d delta %+.8g SE %.6g z %+.3f\n",rate,c,mean,se,mean/se);
            ok &= se>0 && std::abs(mean)<=5*se;
        }
    }
    return ok;
}

bool check()
{
    bool ok=true;
    for (Case test: {Case{1.3f,.1f,1,false},Case{1.3f,.5f,1,false},Case{1.3f,.9f,1,false},
                     Case{1.5f,.1f,.25f,true},Case{1.5f,.5f,.25f,true},Case{1.5f,.9f,.25f,true}}) {
        std::array<double,3> refs{};
        lut::parallel(3,[&](int index){refs[index]=reference(test,64<<index);});
        const double ref=refs.back();
        printf("%s eta %.2f rough %.2f m %.2f integral %.9g %.9g %.9g\n",
            test.volume?"volume":"center",test.eta,test.roughness,test.m,refs[0],refs[1],ref);
        const double drift=std::abs(ref-refs[1]);
        ok &= ref>0 && drift<.001*ref;
        ok &= compare(test,ref,drift,test.roughness<.2f ? 1024 : 256,49201,0,0);
    }
    return ok;
}
} // namespace integral
