// Test-only isotropic point-of-entry proposal (Meng et al., 2016, section 2).
namespace dwivedi {
using V=waltzkin::Vec3;
thread_local bool enabled=false;

struct Guide {
    V axis;
    double inv=0,logRange=0,stretch=1,ratio=1;
    bool guided=false;

    Guide(V inward,V albedo):axis{-inward.x,-inward.y,-inward.z} {
        if (!enabled) return;
        const double a=std::clamp(double(std::max({albedo.x,albedo.y,albedo.z})),.001,.999999);
        // Solve atanh(k)/k = 1/albedo once per material, k = 1/nu.
        thread_local double previous=0,cached=0;
        if (a!=previous) {
            double lo=0,hi=.999999;
            for (int j=0;j<40;++j) {
                const double k=(lo+hi)*.5;
                if (std::atanh(k)*a>k) hi=k; else lo=k;
            }
            previous=a;
            cached=(lo+hi)*.5;
        }
        inv=cached;
        logRange=2*std::atanh(inv);
    }

    V direction(std::uint32_t& rng) {
        guided=random01(rng)<.5f;
        const double u=random01(rng);
        const double mu=guided ? (1-(1+inv)*std::exp(-logRange*u))/inv : 2*u-1;
        stretch=1-inv*mu;
        ratio=2*inv/(logRange*stretch);
        const double r=std::sqrt(std::max(0.,1-mu*mu)),phi=2*pi*random01(rng);
        const V t=unitVector(cross(std::abs(axis.y)<.99f?V{0,1,0}:V{1,0,0},axis));
        return unitVector(snee::advance(snee::advance(snee::advance({},axis,float(mu)),
            t,float(r*std::cos(phi))),cross(axis,t),float(r*std::sin(phi))));
    }

    float flight(const waltzkin::Material& mat,float boundary,V& weight,std::uint32_t& rng) const {
        const auto q=rgbWalk::mixture(mat,weight);
        const auto m=mat.meanFreePath;
        const double scale=q.choose(m,random01(rng))/(guided?stretch:1.);
        const float d=float(-scale*std::log1p(-double(random01(rng))));
        const double t=std::min(d,boundary);
        const auto density=[&](double rate) {
            return std::exp(-rate*t)*(d<boundary?rate:1.);
        };
        const double r=density(1./m.x),g=density(1./m.y),b=density(1./m.z);
        const double alt=q.eval(density(stretch/m.x),density(stretch/m.y),density(stretch/m.z));
        const double pdf=.5*(q.eval(r,g,b)+ratio*alt);
        weight={float(weight.x*r/pdf),float(weight.y*g/pdf),float(weight.z*b/pdf)};
        return d;
    }
};

// One step inside a unit sphere. Independent cosine quadrature for escape,
// collision and the first moment of escaping directions.
bool check() {
    enabled=true;
    waltzkin::Material mat{};
    mat.meanFreePath={1.3f,.7f,.3f};
    mat.scatteringAlbedo={.95855f,.8381f,.67785f};
    Guide guide({0,0,-1},mat.scatteringAlbedo);
    std::uint32_t rng=933117;
    constexpr int samples=1<<20,steps=65536;
    bool ok=true;
    for (double x:{0.,.75,-.95}) {
        double ref[9]{},sum[9]{},sq[9]{};
        const auto distance=[&](double mu){return std::sqrt(1-x*x*(1-mu*mu))-x*mu;};
        for (int i=0;i<steps;++i) {
            const double mu=(2.*i+1)/steps-1;
            int j=0;
            for (double m:{1.3,.7,.3}) {
                const double p=std::exp(-distance(mu)/m);
                for (double v:{p,1-p,mu*p}) ref[j++]+=v/steps;
            }
        }
        for (int i=0;i<samples;++i) {
            const auto d=guide.direction(rng);
            const float t=float(distance(d.z));
            V w{1,1,1};
            const bool exit=guide.flight(mat,t,w,rng)>=t;
            int j=0;
            for (double a:{w.x,w.y,w.z}) for (double v:{exit?a:0.,exit?0.:a,exit?a*d.z:0.}) {
                sum[j]+=v;
                sq[j++]+=v*v;
            }
        }
        for (int j=0;j<9;++j) {
            const double avg=sum[j]/samples,se=std::sqrt((sq[j]/samples-avg*avg)/(samples-1));
            printf("SPHERE %.2f %d %.9g %.9g %.9g\n",x,j,ref[j],avg,se);
            ok=ok && std::abs(avg-ref[j])<=5*se;
        }
    }
    enabled=false;
    return ok;
}
}
