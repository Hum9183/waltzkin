// Optional white-furnace experiment. Included by glass_furnace.cpp.
namespace lut {
constexpr waltzkin::Vec3 up{0,0,1}, down{0,0,-1};
constexpr int cells = 4, colors = 32, maxSteps = 8192;
using Curve = std::array<double,colors+1>;
using Grid = std::array<Curve,(cells+1)*(cells+1)>;

template<class F> void parallel(int count, F run)
{
    std::atomic<int> next{0};
    std::vector<std::thread> workers;
    for (int i=0;i<8;++i) workers.emplace_back([&] {
        for (;;) {
            const int index = next++;
            if (index>=count) break;
            run(index);
        }
    });
    for (auto& worker : workers) worker.join();
}

// A walk escaping after N volume collisions contributes a^N for any albedo a.
// Use optical depth, an infinite half-space and the renderer's GGX boundary.
bool generate(Curve& curve, float eta, float rough, std::uint32_t rng)
{
    constexpr int paths = 65536;
    const float ggx = rough*rough;
    std::vector<int> histogram(maxSteps+1);
    for (int i=0;i<paths;) {
        auto entry = sampleDielectricBoundary(up,up,ggx,eta,rng);
        if (!entry) return false;
        if (!entry->transmitted) continue;
        ++i;
        double depth = 0;
        float z = entry->direction.z;
        int steps = 0;
        while (steps<=maxSteps) {
            depth += z*std::log1p(-double(random01(rng)));
            if (depth>=0) {
                ++steps;
                z = 2*random01(rng)-1;
                continue;
            }
            const waltzkin::Vec3 view{std::sqrt(std::max(0.f,1-z*z)),0,-z};
            auto exit = sampleDielectricBoundary(down,view,ggx,1/eta,rng);
            if (!exit) return false;
            if (exit->transmitted) {
                ++histogram[steps];
                break;
            }
            z = exit->direction.z;
            depth = 0;
        }
    }
    for (int k=1;k<=colors;++k) {
        double lo=0, hi=1;
        for (int j=0;j<32;++j) {
            const double a=(lo+hi)*.5;
            double sum=0;
            for (int n=maxSteps;n>=1;--n) sum=(sum+histogram[n])*a;
            if (sum/paths<.8*k/colors) lo=a;
            else hi=a;
        }
        if (std::pow(hi,maxSteps)>.0001 || lo<=curve[k-1]) return false;
        curve[k]=lo;
    }
    return true;
}

float lookup(const Grid& grid, double eta, double rough, double c)
{
    const double x=std::clamp((eta-1.2)*10,0.,double(cells));
    const double y=std::clamp(rough*4,0.,double(cells));
    const double z=std::clamp(c*colors/.8,0.,double(colors));
    const int i=std::min(int(x),cells-1), j=std::min(int(y),cells-1), k=std::min(int(z),colors-1);
    double value=0;
    for (int u=0;u<=1;++u) for (int v=0;v<=1;++v) {
        const auto& curve=grid[(i+u)*(cells+1)+j+v];
        value+=(u?x-i:1-(x-i))*(v?y-j:1-(y-j))*
               (curve[k]+(z-k)*(curve[k+1]-curve[k]));
    }
    return float(value);
}

bool compare(const EnvironmentLighting& env, unsigned seedOffset, bool finite)
{
    const auto cube=furnaceCube();
    if (!cube.mesh) return false;
    Grid grid{};
    std::atomic<bool> ok{true};
    parallel(int(grid.size()),[&](int i) {
        if (!generate(grid[i],1.2f+.1f*(i/5),.25f*(i%5),10001u+i*7919u+seedOffset)) {
            std::printf("Invalid LUT cell %d\n",i);
            ok=false;
        }
    });
    if (!ok) return false;
    constexpr int samples=16384;
    parallel(cells*cells,[&](int i) {
        auto object=cube;
        auto& m=object.material;
        m.ior=1.25f+.1f*(i/4);
        m.roughness=.125f+.25f*(i%4);
        const float distance=finite ? .25f : 1.f/128;
        m.meanFreePath={distance,distance,distance};
        std::uint32_t rng=930111u+9973u*i+seedOffset;
        double internal=0;
        for (int k=0;k<262144;++k) {
            const float u=random01(rng);
            auto h=sampleDielectricBoundary(up,{std::sqrt(u),0,std::sqrt(1-u)},
                                           m.roughness*m.roughness,1/m.ior,rng);
            if (!h) { ok=false; return; }
            internal+=!h->transmitted;
        }
        internal/=262144;
        for (float c : {.0625f,.1875f,.4875f,.7125f,.7875f}) {
            const float r=float(c/(1-internal*(1-c)));
            m.scatteringAlbedo={lookup(grid,m.ior,m.roughness,c),
                waltzkin::vanDeHulstAlbedo({r,0,0}).x,
                1-std::exp(c*(-11.43f+c*(15.38f-13.91f*c)))};
            double sums[3]{}, squares=0, leak=0;
            int entered=0;
            for (int j=0;j<samples;++j) {
                spherePath={};
                auto l=traceSurface(env,{},up,up,up,up,object,false,2,rng,false,true,
                                    MetalScattering::KullaConty,false,allLightingComponents);
                if (l.terms[3].x>0) continue;
                ++entered;
                const auto v=l.terms[subsurfaceTerm];
                if (spherePath.exitPosition.z<.99999f) {
                    leak+=v.x+l.terms[transmissionTerm].x;
                    continue;
                }
                sums[0]+=v.x; sums[1]+=v.y; sums[2]+=v.z;
                squares+=v.x*v.x;
            }
            const double mean=sums[0]/entered;
            const double se=std::sqrt(std::max(0.,squares/entered-mean*mean)/entered);
            if (!std::isfinite(mean) || !std::isfinite(leak) ||
                (!finite && !(std::abs(mean-c)<.025 && leak/entered<.001))) ok=false;
            std::printf("LUT %.2f %.3f %.4f %.7f %.7f %.7f %.7f %.7f %.7f\n",
                        m.ior,m.roughness,c,mean,sums[1]/entered,sums[2]/entered,
                        se,leak/entered,m.scatteringAlbedo.x);
        }
    });
    return ok;
}
} // namespace lut
