// Run from build. Export linear Beauty and SSS for paired RGB comparisons.
bool compareSubsurfaceImages(const std::string& id, int size, int runs, bool direct, bool probe=false,
                             bool subdivision=false, unsigned seedOffset=0, bool sweep=false)
{
    if (size<64 || size>2048 || runs<2 || runs>64) return false;
    assetsDirectory=std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets() || !selectPreset(assetSets.front(),"subsurface") || !loadEnvironmentPresets())
        return false;
    const auto& scene=*assetSets.front().spheres;
    const auto it=std::find_if(environmentPresets.begin(),environmentPresets.end(),
                               [&](const auto& p){return p.id==id;});
    if (it==environmentPresets.end() || scene.size()!=12) return false;
    EnvironmentLighting env;
    if (!env.sky.load(assetsDirectory/it->hdr,{},it->unitLuminance/sceneUnitLuminance) ||
        (direct && !it->lightData.empty() && !env.direct.load(assetsDirectory/it->lightData))) return false;
    const float y=it->yawDegrees*pi/180, p=it->pitchDegrees*pi/180;
    env.rotation={std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
    env.direct.direction=env.rotation.toWorld(env.direct.direction);
    env.direct.tangent=env.rotation.toWorld(env.direct.tangent);
    env.direct.bitangent=env.rotation.toWorld(env.direct.bitangent);
    renderSize={size,size};
    const auto camera=currentCamera();
    const auto eye=camera.eye();
    if (subdivision) {
        for (const auto& s:scene)
            if (s.mesh || s.material.thinWalled || s.material.ior<=1 ||
                !roughDielectric(s.material) || s.material.meanFreePath.x<=0) return false;
    }
    struct Pixel { waltzkin::Vec3 beauty,sss; float slot; };
    static_assert(sizeof(Pixel)==7*sizeof(float));
    std::vector<Pixel> pixels(size*size);
    if ((probe || subdivision) && !env.direct.enabled()) return false;
    static_assert(sizeof(ExitProbe)==21*sizeof(float));
    std::vector<ExitProbe> probes(probe ? pixels.size() : 0);
    std::vector<waltzkin::Vec3> delta(subdivision?pixels.size()*2:0);
    constexpr int spp=32;
    // Multipliers of the existing depth-dependent probability, by roughness.
    constexpr float rates[][3]={{0,0,0},{1,1,1},{.5f,.5f,.5f},{.25f,.25f,.25f},
                                {1,1,0},{1,.5f,.25f},{.5f,.25f,.25f},{.25f,.25f,.5f}};
    const int modes=sweep ? int(std::size(rates)) : probe ? 1 : 2;
    for (int run=0;run<runs;++run) for (int j=0;j<modes;++j) {
        const int mode=(run+j)%modes;
        const auto start=std::chrono::steady_clock::now();
        renderPixelRanges(pixels.size(),[&](size_t begin,size_t end) {
            const auto saved=walkPolicy;
            walkPolicy=mode && !subdivision ? WalkPolicy::Early : WalkPolicy::Fixed;
            for (auto i=begin;i<end;++i) {
                const auto seed=std::uint32_t(i) ^ (0x27d4eb2du*(run+seedOffset));
                if (subdivision) {
                    snee::stream=seed^0x73bca452u;
                    snee::added=snee::removed={};
                }
                if (probe) {
                    probes[i]={};
                    exitProbe=&probes[i];
                }
                Lighting sum{};
                int slot=-1,hits=0;
                for (int done=0;done<spp;done+=16) for (int a=0;a<4;++a) {
                    auto cr=seed ^ (0x85ebca6bu*(done+1u)) ^ (0xc2b2ae35u*(a+1u));
                    const float dx=random01(cr),dy=random01(cr);
                    auto ray=primaryRay(int(i)%size,int(i)/size,renderSize,camera,
                                        (a%2+dx)/2,(a/2+dy)/2);
                    waltzkin::Vec3 n,pos,shading;
                    const auto* hit=intersectScene(scene,eye,ray,n,pos,nullptr,&shading);
                    if (!hit) continue;
                    if (subdivision) {
                        const float r=hit->material.roughness;
                        snee::rate=rates[mode][r<.3f ? 0 : r<.7f ? 1 : 2];
                    }
                    slot=int(hit-scene.data());
                    ++hits;
                    auto rng=seed ^ (0x9e3779b9u*(done+a+1u));
                    sum.add(sampleSurface(env,scene,pos,n,shading,{-ray.x,-ray.y,-ray.z},*hit,
                        done/4,4,seed,rng,false,true,MetalScattering::KullaConty,
                        done==0?allLightingComponents:(allLightingComponents & ~1u),a,4));
                }
                auto& out=pixels[i];
                out.slot=hits==spp/4?float(slot):-1.f;
                for (unsigned k=0;k<componentCount;++k) {
                    auto& v=sum.terms[k];
                    const float scale=k==0?1.f/16:1.f/spp;
                    v={v.x*scale,v.y*scale,v.z*scale};
                }
                out.beauty=sum.sum(allLightingComponents);
                out.sss=sum.terms[subsurfaceTerm];
                if (subdivision) {
                    delta[2*i]=snee::added;
                    delta[2*i+1]=snee::removed;
                }
            }
            snee::rate=0;
            exitProbe=nullptr;
            walkPolicy=saved;
            return true;
        });
        const double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        const auto name=std::string(sweep?"rate-":subdivision?"snee-":probe?"exit-":"walk-")+std::to_string(run)+"-"+std::to_string(mode)+".bin";
        std::ofstream file(name,std::ios::binary);
        if (!file.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(Pixel))) return false;
        if (probe && !file.write(reinterpret_cast<const char*>(probes.data()),probes.size()*sizeof(ExitProbe)))
            return false;
        if (subdivision && mode) {
            std::ofstream diffs(sweep ? "delta-"+name : "delta-"+std::to_string(run)+".bin",std::ios::binary);
            if (!diffs.write(reinterpret_cast<const char*>(delta.data()),delta.size()*sizeof(delta[0]))) return false;
        }
        if (sweep) std::printf("RATE %d %g %g %g\n",mode,rates[mode][0],rates[mode][1],rates[mode][2]);
        std::printf("IMAGE %d %d %.6f %.8f\n",run,mode,sec,std::exp2(it->initialStops()));
        std::fflush(stdout);
    }
    return true;
}
