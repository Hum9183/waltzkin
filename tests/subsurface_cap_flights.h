// Estimate only the added connection. Misses, entry reflections and flights
// reaching the boundary before a collision remain zero in the average.
bool compareFirstFlights(const EnvironmentLighting& env,const std::vector<Sphere>& scene,
                         int size,int runs,unsigned base,int spp)
{
    using V=waltzkin::Vec3;
    if (scene.size()!=1 || !scene.front().mesh || !env.direct.enabled()) return false;
    const auto camera=currentCamera();
    const auto eye=camera.eye();
    const auto& mat=scene.front().material;
    const float alpha=mat.roughness*mat.roughness;
    const auto m=mat.meanFreePath;
    std::vector<V> pixels(size*size);
    for (int run=0;run<runs;++run) {
        const auto index=base+run;
        const auto start=std::chrono::steady_clock::now();
        renderPixelRanges(pixels.size(),[&](size_t begin,size_t end) {
            rgbWalk::Scope shared(true);
            for (auto i=begin;i<end;++i) {
                const auto seed=std::uint32_t(i)^(0x27d4eb2du*index);
                auto rng=seed^0x6a09e667u;
                auto cr=seed^0xbb67ae85u;
                snee::Sampler sampler{0,seed^0x3c6ef372u,true,true};
                V sum{};
                for (int a=0;a<spp/4;++a) {
                    const float dx=random01(cr),dy=random01(cr);
                    const auto ray=primaryRay(int(i)%size,int(i)/size,renderSize,camera,
                                              (a%2+dx)/2,((a/2)%2+dy)/2);
                    V n,p;
                    const auto* hit=intersectScene(scene,eye,ray,n,p);
                    if (!hit) continue;
                    for (int j=0;j<4;++j) {
                        const auto entry=sampleDielectricBoundary(n,{-ray.x,-ray.y,-ray.z},alpha,mat.ior,rng);
                        if (!entry || !entry->transmitted) continue;
                        V x=p,in{-n.x,-n.y,-n.z},d=entry->direction,k{1,1,1};
                        snee::Segment path{};
                        unsigned term=transmissionTerm;
                        std::uint32_t stop;
                        sampler.exitStates=&stop;
                        walkSubsurface(*hit,std::max({m.x,m.y,m.z}),x,in,d,k,term,allLightingComponents,
                            rng,alpha,1/(mat.ior*mat.ior),env.direct,scene,sum,path,&sampler,true);
                    }
                }
                pixels[i]=sum;
            }
            return true;
        });
        const double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        std::ofstream f("flight-"+std::to_string(index)+".bin",std::ios::binary);
        if (!f.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(V))) return false;
        printf("FLIGHT %u %.8f %d\n",index,sec,spp);
        fflush(stdout);
    }
    return true;
}
