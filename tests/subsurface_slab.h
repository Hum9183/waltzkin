// Pencil beam at normal incidence on a slab with two smooth dielectric faces.
// Included by glass_furnace.cpp after subsurface_profile.h.
namespace slabProfile {
constexpr int batches = 128, samples = 1 << 17;
constexpr float width = 50.f; // distance to a side in mean free paths
struct Batch {
    profile::Batch face[2]; // entry side, opposite side
    double ballistic[2]{}, leak=0, peak=0, square=0;
    void escape(int side, double r, double w, unsigned hits)
    {
        if (!hits) {
            ballistic[side] += w;
            return;
        }
        face[side].tally(r,w,hits==1);
    }
};

// Infinite lateral extent. Split a forward photon at each surface and
// continue its reflected part. Unlike the renderer, sample only scattering
// events, use continuous absorption, and apply roulette based on weight.
void forward(Batch& row, double thickness, unsigned seed)
{
    std::mt19937_64 engine(seed);
    std::exponential_distribution<double> scatter(.9);
    std::uniform_real_distribution<double> uniform(0,1);
    for (int i=0; i<samples; ++i) {
        double x=0, y=0, z=0, dx=0, dy=0, dz=1;
        double weight=.96;
        row.ballistic[0] += .04;
        unsigned hits=0;
        for (;;) {
            if (weight < .05) {
                if (uniform(engine) >= weight/.05) break;
                weight=.05;
            }
            const double d = scatter(engine);
            const double next = z+d*dz;
            if (next>=0 && next<=thickness) {
                x+=d*dx;
                y+=d*dy;
                z=next;
                weight*=std::exp(-.1*d);
                ++hits;
                dz=2*uniform(engine)-1;
                const double r=std::sqrt(1-dz*dz), phi=6.283185307179586*uniform(engine);
                dx=r*std::cos(phi);
                dy=r*std::sin(phi);
                continue;
            }
            const int side = next>thickness;
            const double t = ((side ? thickness : 0.)-z)/dz;
            x+=t*dx;
            y+=t*dy;
            z=side ? thickness : 0.;
            weight*=std::exp(-.1*t);
            const double a=std::abs(dz), cos2=1-2.25*(1-a*a);
            if (cos2>0) {
                const double b=std::sqrt(cos2);
                const double rs=(1.5*a-b)/(1.5*a+b), rp=(a-1.5*b)/(a+1.5*b);
                const double f=(rs*rs+rp*rp)/2;
                row.escape(side,std::hypot(x,y),weight*(1-f),hits);
                weight*=f;
            }
            // The remaining scattering distance has the same exponential law.
            dz=-dz;
        }
    }
}

void trace(Batch& row, const EnvironmentLighting& env, const Sphere& slab,
           float h, unsigned seed, int mode)
{
    rgbWalk::Scope shared(false);
    if (mode==4) walkPolicy=WalkPolicy::Sparse;
    constexpr waltzkin::Vec3 n{0,0,1};
    std::mt19937 seeds(seed);
    for (int i=0; i<samples; ++i) {
        std::uint32_t rng=seeds();
        spherePath={};
        const auto light=traceSurface(env,{},{0,0,h},n,n,n,slab,false,2,rng,false,true,
                                      MetalScattering::KullaConty);
        const auto p=spherePath.exitPosition;
        const double v=light.sum(allLightingComponents).x;
        if (v==0) continue;
        if (std::abs(std::abs(p.z)-h)>1.e-6f) {
            row.leak+=v;
            continue;
        }
        if (spherePath.volumeHits) {
            row.peak=std::max(row.peak,v);
            row.square+=v*v;
        }
        row.escape(p.z<0,std::hypot(double(p.x),double(p.y))*width,v,spherePath.volumeHits);
    }
    walkPolicy=WalkPolicy::Fixed;
}

// Extra seed groups for the long lateral paths in the thinnest slab.
bool measure(const EnvironmentLighting& env, bool repeat=false)
{
    std::printf("SLAB %d %d",batches,samples);
    for (double r : profile::edges) std::printf(" %.6g",r);
    std::printf("\nFREQUENCIES");
    for (double k : profile::frequencies) std::printf(" %.6g",k);
    std::puts("");
    for (int tenths : {1,5,10,40,80}) {
        if (repeat && tenths!=1) continue;
        const double thickness=tenths*.1;
        const float h=float(thickness/(2*width));
        auto slab=furnaceCube(false,h);
        if (!slab.mesh) return false;
        auto& m=slab.material;
        m.ior=1.5f;
        m.roughness=0;
        m.meanFreePath={1/width,1/width,1/width};
        m.scatteringAlbedo={.9f,.9f,.9f};
        const float radius=slab.radius;
        const int rounds=repeat ? 8 : 1;
        for (int k=0; k<rounds*5; ++k) {
            const int round=repeat ? k/5+1 : 0;
            int mode=k%5;
            if (repeat) {
                if (mode==2 || mode==3) continue;
                if (!(round%2) && mode) mode=5-mode;
            }
            if (mode==2 && tenths!=1 && tenths!=10) continue;
            if (mode>=3 && tenths>10) continue;
            // 3 disables boundary roulette only. The medium is absorbing,
            // and weight roulette inside the volume remains active.
            const int previous=comparisonRouletteStart;
            if (mode==3) comparisonRouletteStart=INT_MAX;
            // Same BVH. As in the half-space control only the offset and
            // near-plane guard use this radius during the walk.
            slab.radius=mode==2 ? radius*.25f : radius;
            const double shift=mode ? double(h-(h-slab.radius*1.e-6f))*width : 0;
            std::printf("SHIFT %d %d %.12g %d\n",tenths,mode,shift,round);
            std::vector<Batch> rows(batches);
            const auto start=std::chrono::steady_clock::now();
            lut::parallel(batches,[&](int b) {
                const unsigned seed=tenths*1000+b+round*200000;
                if (mode) trace(rows[b],env,slab,h,810000+seed,mode);
                else forward(rows[b],thickness,910000+seed);
            });
            const double elapsed=std::chrono::duration<double>(
                std::chrono::steady_clock::now()-start).count();
            comparisonRouletteStart=previous;
            std::printf("SECONDS %d %d %.8f %d\n",tenths,mode,elapsed,round);
            for (const auto& row : rows) {
                std::printf("FLUX %d %d %.12g %.12g %.12g %.12g %.12g",tenths,mode,
                            row.leak/samples,row.peak,row.square/samples,
                            row.ballistic[0]/samples,row.ballistic[1]/samples);
                for (const auto& face : row.face) {
                    for (const auto& order : face.flux)
                        for (double v : order) std::printf(" %.12g",v/samples);
                    for (double v : face.spectrum) std::printf(" %.12g",v/samples);
                }
                std::puts("");
            }
            std::fflush(stdout);
        }
    }
    return true;
}
}
