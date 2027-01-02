// Run from build. Export linear Beauty and SSS for paired RGB comparisons.
bool compareSubsurfaceImages(const std::string& id, int size, int runs, bool direct, bool probe=false,
                             bool subdivision=false, unsigned seedOffset=0, bool sweep=false, bool pilot=false,
                             bool deepPilot=false, const std::string& rgbModel={}, bool rgbSnee=false, bool compareExit=false,
                             bool orders=false,int capTest=-1,bool longPixels=false,bool audit=false,bool checkCap=false,
                             bool seeds=false,bool rays=false,int crop=0,int variant=-1,int spp=32)
{
    if (size<64 || size>2048 || runs<2 || runs>64) return false;
    if (pilot && (runs<16 || runs%8 || size%4)) return false;
    assetsDirectory=std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets()) return false;
    const bool rgb=!rgbModel.empty();
    const auto model=std::find_if(assetSets.begin(),assetSets.end(),
        [&](const auto& item){return item.id==(rgb ? rgbModel : "spheres");});
    if (model==assetSets.end() || (model->id=="spheres" && !selectPreset(*model,"subsurface"))) return false;
    auto scene=*model->spheres;
    if (rgb && rgbModel!="spheres") {
        const int skin=materialIndex("subsurface.skin-10");
        if (skin<0 || scene.empty()) return false;
        for (auto& object:scene) object.material=materialLibrary[skin].value;
    } else if (scene.size()!=12) return false;
    EnvironmentLighting env;
    double exposure=1;
    if (pilot && id.rfind("uniform-",0)==0) {
        if (!loadUniformSky(env)) return false;
        float z=1, x=0;
        if (id=="uniform-side") { x=1; z=0; }
        else if (id=="uniform-back") z=-1;
        else if (id!="uniform-front" && id!="uniform-weak") return false;
        const float lux=id=="uniform-weak" ? 100.f : 10000.f;
        env.direct={{x,0,z},{z,0,-x},{0,1,0},{lux,lux,lux}};
        exposure=.25;
    } else {
        if (!loadEnvironmentPresets()) return false;
        const auto it=std::find_if(environmentPresets.begin(),environmentPresets.end(),
                                   [&](const auto& p){return p.id==id;});
        if (it==environmentPresets.end()) return false;
        if (!env.sky.load(assetsDirectory/it->hdr,{},it->unitLuminance/sceneUnitLuminance) ||
            (direct && !it->lightData.empty() && !env.direct.load(assetsDirectory/it->lightData))) return false;
        const float y=it->yawDegrees*pi/180, p=it->pitchDegrees*pi/180;
        env.rotation={std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
        env.direct.direction=env.rotation.toWorld(env.direct.direction);
        env.direct.tangent=env.rotation.toWorld(env.direct.tangent);
        env.direct.bitangent=env.rotation.toWorld(env.direct.bitangent);
        exposure=std::exp2(it->initialStops());
    }
    renderSize={size,size};
    if (capTest==4 || capTest==5) return compareFirstFlights(env,scene,size,runs,seedOffset,capTest==4 ? 256 : 128);
    const auto camera=currentCamera();
    const auto eye=camera.eye();
    if (subdivision) {
        for (const auto& s:scene)
            if (s.mesh || s.material.thinWalled || s.material.ior<=1 ||
                !roughDielectric(s.material) || s.material.meanFreePath.x<=0) return false;
    }
    struct Pixel { waltzkin::Vec3 beauty,sss; float slot; };
    static_assert(sizeof(Pixel)==7*sizeof(float));
    if (variant>=0 && (crop<64 || crop>size || crop%2)) return false;
    std::vector<Pixel> pixels(crop ? crop*crop : size*size);
    struct Budget { waltzkin::Vec3 first; std::array<waltzkin::Vec3,3> extras; };
    static_assert(sizeof(Budget)==12*sizeof(float));
    std::vector<Budget> budgets(rays ? pixels.size() : 0);
    std::vector<ExitComparison> comparisons(compareExit ? pixels.size() : 0);
    if ((probe || subdivision || rgbSnee || compareExit) && !env.direct.enabled()) return false;
    static_assert(sizeof(ExitProbe)==21*sizeof(float));
    std::vector<ExitProbe> probes(probe ? pixels.size() : 0);
    std::vector<waltzkin::Vec3> delta(subdivision?pixels.size()*2:0);
    std::vector<waltzkin::Vec3> directExit(rgbSnee ? pixels.size() : 0);
    using Orders = std::array<waltzkin::Vec3,5>;
    static_assert(sizeof(Orders)==15*sizeof(float));
    std::vector<Orders> classes(orders ? pixels.size() : 0);
    using SinglePaths = decltype(snee::Sampler::singlePaths);
    static_assert(sizeof(SinglePaths)==24*sizeof(float));
    std::vector<SinglePaths> paths(orders ? pixels.size() : 0);
    // Picked from full-coverage pixels only, one per quadrant, before measuring.
    constexpr size_t selected[]={28*64+18,22*64+46,32*64+18,47*64+34};
    constexpr size_t blocks=512;
    if (longPixels) {
        if (size!=64 || capTest!=3 || runs<4 || runs%2) return false;
        if (checkCap) return capAudit::check(scene,env.direct,runs,seedOffset);
        pixels.resize(blocks*std::size(selected));
        printf("LONG %d %u %.10g\n",runs,seedOffset,exposure);
    }
    std::vector<capAudit::Record> records(audit ? blocks : 0);
    std::vector<std::array<std::uint32_t,32>> states(seeds ? blocks : 0);
    if (seeds && (scene.size()!=1 || !scene.front().mesh)) return false;
    // Multipliers of the existing depth-dependent probability, by roughness.
    constexpr float rates[][3]={{0,0,0},{1,1,1},{.5f,.5f,.5f},{.25f,.25f,.25f},
                                {1,1,0},{1,.5f,.25f},{.5f,.25f,.25f},{.25f,.25f,.5f}};
    const int modes=sweep ? int(std::size(rates)) : probe ? 1 : 2;
    // Two paired estimates plus two ordinary frames on the same sparse grid.
    constexpr int pilotMode[]={0,1,1,0,0,0};
    constexpr int pilotIndex[]={0,0,1,1,0,1};
    // Repeat the sparse grid four times with disjoint seeds, no full frames.
    const int passes=seeds ? runs*32 : deepPilot ? runs/2 : runs;
    for (int pass=0;pass<passes;++pass) for (int j=pilot && (deepPilot || pass%8==0) ? -6 : 0;j<(deepPilot?0:modes);++j) {
        const int run=seeds ? pass%runs : deepPilot ? pass/4*8 : pass;
        const unsigned base=seeds ? seedOffset+unsigned(pass/runs)*65536u : seedOffset;
        const bool sparse=j<0;
        const int mode=sparse ? pilotMode[j+6] : (run+j)%modes;
        if (crop && mode!=(variant&1)) continue;
        if ((audit || rays) && !mode) continue;
        if (orders && !mode) continue; // Only the shared RGB walk.
        const auto& profile=rates[pilot && mode ? 5 : mode];
        const auto pixelTotal=audit ? blocks : sparse ? pixels.size()/16 : pixels.size();
        const int repeat=deepPilot ? (pass%4)*(runs/2) : 0;
        const int sequence=sparse ? repeat+run/4+pilotIndex[j+6]+(j>=-2 ? runs/4 : 0) : run;
        const unsigned index=base+(sparse ? runs+sequence : run);
        const auto start=std::chrono::steady_clock::now();
        renderPixelRanges(pixelTotal,[&](size_t begin,size_t end) {
            const auto saved=walkPolicy;
            setTestExit(variant==5 ? ExitTest::Diffuse : variant==7 ? ExitTest::DiffuseOnTransmission : ExitTest::Physical);
            dwivedi::enabled=capTest==7 && mode;
            rgbWalk::enabled=capTest>=0 ? (capTest&1)!=0 : rgb && mode;
            walkPolicy=mode && !subdivision && !rgb ? WalkPolicy::Early : WalkPolicy::Fixed;
            for (auto sampleIndex=begin;sampleIndex<end;++sampleIndex) {
                const auto phase=(run/8*7)%16;
                const auto i=crop ? (sampleIndex/crop+(size-crop)/2)*size+sampleIndex%crop+(size-crop)/2 :
                    audit ? selected[0] : longPixels ? selected[sampleIndex%std::size(selected)] :
                    sparse ? (4*(sampleIndex/(size/4))+phase/4)*size+
                    4*(sampleIndex%(size/4))+phase%4 : sampleIndex;
                const unsigned stream=longPixels ? base+unsigned(run*blocks+(audit ? sampleIndex : sampleIndex/std::size(selected))) : index;
                const auto seed=std::uint32_t(i) ^ (0x27d4eb2du*stream);
                snee::Sampler sampler{0,seed^0x73bca452u,true};
                if (rays) {
                    budgets[sampleIndex]={};
                    sampler.capExtras=&budgets[sampleIndex].extras;
                    sampler.extraStream=seed^0x7a4d21abu;
                }
                if (audit) {
                    records[sampleIndex]={};
                    sampler.audit=records[sampleIndex].collisions;
                    if (seeds) sampler.exitStates=states[sampleIndex].data();
                }
                if (compareExit) {
                    comparisons[i]={};
                    exitComparison=&comparisons[i];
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
                    if (rgbSnee) sampler.rate=snee::connectionRate(*hit,env.direct,allLightingComponents);
                    if (capTest>=0) {
                        sampler.lightCap=capTest!=7 && mode && hit->mesh && sampler.rate>0;
                        if (capTest==7) sampler.rate=0;
                        if (!(capTest&2)) sampler.rate=0;
                        sampler.stream=seed ^ (0x9e3779b9u*(done+a+1u)) ^ 0x73bca452u;
                        sampler.capStream=sampler.stream ^ 0x65c27d91u;
                    }
                    if (subdivision) {
                        const float r=hit->material.roughness;
                        sampler.rate=pilot && mode ? snee::connectionRate(*hit,env.direct,allLightingComponents) : profile[r<.3f ? 0 : r<.7f ? 1 : 2];
                    }
                    slot=int(hit-scene.data());
                    ++hits;
                    auto rng=seed ^ (0x9e3779b9u*(done+a+1u));
                    sum.add(sampleSurface(env,scene,pos,n,shading,{-ray.x,-ray.y,-ray.z},*hit,
                        done/4,4,seed,rng,false,true,MetalScattering::KullaConty,
                        done==0?allLightingComponents:(allLightingComponents & ~1u),a,4,(sampler.rate>0 || sampler.lightCap || capTest>=0) ? &sampler : nullptr));
                }
                auto& out=pixels[sampleIndex];
                if (rays) budgets[sampleIndex].first=sampler.capAdded;
                if (audit) {
                    records[sampleIndex].added=sampler.capAdded;
                    records[sampleIndex].removed=sampler.capRemoved;
                }
                out.slot=hits==spp/4?float(slot):-1.f;
                for (unsigned k=0;k<componentCount;++k) {
                    auto& v=sum.terms[k];
                    const float scale=k==0?1.f/16:1.f/spp;
                    v={v.x*scale,v.y*scale,v.z*scale};
                }
                out.beauty=sum.sum(allLightingComponents);
                out.sss=sum.terms[subsurfaceTerm];
                if (orders) {
                    paths[sampleIndex]=sampler.singlePaths;
                    classes[sampleIndex]={sampler.single,sampler.consecutive,sampler.other,
                                          sampler.added,sampler.removed};
                }
                if (rgbSnee)
                    directExit[sampleIndex]=snee::advance(sampler.retained,sampler.added,1);
                if (subdivision) {
                    delta[2*sampleIndex]=sampler.added;
                    delta[2*sampleIndex+1]=sampler.removed;
                }
            }
            exitComparison=nullptr;
            setTestExit(ExitTest::Physical);
            exitProbe=nullptr;
            rgbWalk::enabled=false;
            dwivedi::enabled=false;
            walkPolicy=saved;
            return true;
        });
        const double sec=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        if (rays) {
            std::ofstream f("cap-rays-"+std::to_string(index)+".bin",std::ios::binary);
            if (!f.write(reinterpret_cast<const char*>(budgets.data()),pixelTotal*sizeof(Budget))) return false;
            printf("RAYS %u %.6f\n",index,sec);
            fflush(stdout);
            continue;
        }
        if (seeds) {
            if (!capAudit::compareSeeds(scene.front(),env.direct,records,states,index)) return false;
            continue;
        }
        if (audit) {
            std::ofstream f("audit-"+std::to_string(index)+".bin",std::ios::binary);
            if (!f.write(reinterpret_cast<const char*>(records.data()),blocks*sizeof(capAudit::Record))) return false;
            printf("AUDIT %u %.5f\n",index,sec);
            fflush(stdout);
            continue;
        }
        const std::string prefix = crop ? "crop-"+std::to_string(variant)+"-" : longPixels ? "long-cap-" :
            capTest>=0 ? "cap-"+std::to_string(capTest)+"-" : orders ? "orders-"+rgbModel+"-" :
            compareExit ? "boundary-"+rgbModel+"-" : rgb ? (rgbSnee ? "rgb-snee-" : "rgb-")+rgbModel+"-" :
            deepPilot?"deep-":sparse?"pilot-":pilot?"eval-":sweep?"rate-":subdivision?"snee-":probe?"exit-":"walk-";
        const auto name=prefix+std::to_string(sequence)+"-"+std::to_string(mode)+".bin";
        std::ofstream file(name,std::ios::binary);
        if (!file.write(reinterpret_cast<const char*>(pixels.data()),pixelTotal*sizeof(Pixel))) return false;
        if (orders) {
            std::ofstream singles("single-"+name,std::ios::binary);
            if (!singles.write(reinterpret_cast<const char*>(paths.data()),pixelTotal*sizeof(SinglePaths))) return false;
            std::ofstream groups("classes-"+name,std::ios::binary);
            if (!groups.write(reinterpret_cast<const char*>(classes.data()),pixelTotal*sizeof(Orders))) return false;
        }
        if (compareExit && !file.write(reinterpret_cast<const char*>(comparisons.data()),
                                      pixelTotal*sizeof(ExitComparison))) return false;
        if (probe && !file.write(reinterpret_cast<const char*>(probes.data()),probes.size()*sizeof(ExitProbe)))
            return false;
        if (rgbSnee) {
            std::ofstream exits("direct-"+name,std::ios::binary);
            if (!exits.write(reinterpret_cast<const char*>(directExit.data()),pixelTotal*sizeof(directExit[0]))) return false;
        }
        if (subdivision && mode) {
            std::ofstream diffs((sweep || pilot) ? "delta-"+name : "delta-"+std::to_string(run)+".bin",std::ios::binary);
            if (!diffs.write(reinterpret_cast<const char*>(delta.data()),2*pixelTotal*sizeof(delta[0]))) return false;
        }
        if (sweep) std::printf("RATE %d %g %g %g\n",mode,rates[mode][0],rates[mode][1],rates[mode][2]);
        std::printf("%s %d %d %.6f %.8f\n",sparse?"PILOT":"IMAGE",sequence,mode,sec,exposure);
        std::fflush(stdout);
    }
    return true;
}
