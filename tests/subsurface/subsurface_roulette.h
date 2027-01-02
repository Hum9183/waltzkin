// Fixed sample counts avoid dropping long walks at a time deadline.
namespace lut {
bool compareRoulette(const EnvironmentLighting& env)
{
    const auto cube=furnaceCube();
    if (!cube.mesh) return false;
    struct Case { const char* name; float eta,rough,thickness,albedo; };
    constexpr Case cases[]={
        {"white",1.75f,.375f,128,1},
        {"light",1.75f,.375f,128,.9999f},
        {"marbleR",1.5f,.5f,1.44f/.045618357f,.999042015f},
        {"skinR",1.3f,.5f,1.44f/.129533679f,.958549223f},
    };
    constexpr int batches=32, samples=2048;
    bool ok=true;
    for (auto c:cases) {
        auto object=cube;
        auto& m=object.material;
        m.ior=c.eta;
        m.roughness=c.rough;
        const float d=2/c.thickness;
        m.meanFreePath={d,d,d};
        m.scatteringAlbedo={c.albedo,c.albedo,c.albedo};
        for (int batch=0;batch<batches;++batch) {
            for (int j=0;j<4;++j) {
                const int mode=(batch+j)%4;
                walkPolicy=static_cast<WalkPolicy>(mode);
                std::uint32_t rng=731927u+batch*37813u;
                double front=0,squares=0,total=0,peak=0,hits=0;
                int entered=0;
                const auto begin=std::chrono::steady_clock::now();
                for (int i=0;i<samples;++i) {
                    spherePath={};
                    const auto l=traceSurface(env,{},up,up,up,up,object,false,2,rng,false,true,
                                              MetalScattering::KullaConty,false,allLightingComponents);
                    if (l.terms[3].x>0) continue;
                    ++entered;
                    const double v=l.terms[subsurfaceTerm].x+l.terms[transmissionTerm].x;
                    hits+=spherePath.volumeHits;
                    peak=std::max(peak,v);
                    total+=v;
                    if (spherePath.exitPosition.z>=.99999f) {
                        front+=v;
                        squares+=v*v;
                    }
                }
                const double ms=std::chrono::duration<double,std::milli>(
                    std::chrono::steady_clock::now()-begin).count();
                if (!entered || !std::isfinite(total) || front<=0 || front>total ||
                    (mode==1 && (peak>1.0001 || (c.albedo==1 && std::abs(total-entered)>.0001*entered))))
                    ok=false;
                std::printf("RR %s %d %d %d %.8f %.8f %.5f %.3f %.3f %.9f\n",c.name,mode,batch,
                            entered,front/entered,total/entered,peak,hits/entered,ms,squares/entered);
            }
        }
    }
    walkPolicy=WalkPolicy::Fixed;
    return ok;
}
} // namespace lut
