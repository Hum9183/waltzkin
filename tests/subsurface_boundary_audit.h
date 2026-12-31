// Paired backlight diagnostic. Include via glass_furnace.cpp only.
namespace boundaryTest {
using V = waltzkin::Vec3;
using Clock = std::chrono::steady_clock;
struct Pixel {
    V beauty{}, sss{}, sky{};
    float coverage{}, chord{};
    float paths{}, reflections{}, reached{}, first{}, later{}, survived{};
    float peak{}, peakReached{}, sumY{}, affectedY{}, squareY{}, affectedSquare{};
    float high{}, highReached{}, maxBoundary{};
};
static_assert(sizeof(Pixel)==26*sizeof(float));
struct Breakdown {
    ExitParts sss{};
    V directSpecular{}, indirectSpecular{}, transmission{};
};
static_assert(sizeof(Breakdown)==11*3*sizeof(float));

thread_local Pixel* current=nullptr;
void record(const BoundaryAudit& a, const V& sss)
{
    auto& out=*current;
    const float v=float(lightRate::luminance(sss));
    const bool reached=std::max(a.first,a.later)>=8;
    ++out.paths;
    out.reflections+=a.reflected;
    out.first+=a.first>=8;
    out.later+=a.later>=8;
    out.maxBoundary=std::max(out.maxBoundary,float(std::max(a.first,a.later)));
    out.survived+=a.survived;
    out.peak=std::max(out.peak,v);
    out.sumY+=v;
    out.squareY+=v*v;
    out.high+=v>=100;
    if (reached) {
        ++out.reached;
        out.peakReached=std::max(out.peakReached,v);
        out.affectedY+=v;
        out.affectedSquare+=v*v;
        out.highReached+=v>=100;
    }
}

// First opposite surface along the inward normal at the center sample.
// This is a local thickness proxy, not the distance traveled by the light.
float chord(const std::vector<Sphere>& scene, V eye, V ray)
{
    V n{}, p{}, back{};
    const auto* hit=intersectScene(scene,eye,ray,n,p);
    if (!hit) return 0;
    const V inward{-n.x,-n.y,-n.z};
    const float bias=hit->radius*1.e-6f;
    float t=std::numeric_limits<float>::infinity();
    if (!hit->mesh->intersect(snee::advance(p,inward,bias),inward,t,back)) return -1;
    return t+bias;
}

void measure(Pixel& out, int x, int y, unsigned seed, const Camera& camera,
             const EnvironmentLighting& env, const std::vector<Sphere>& scene, bool shared, bool detail,
             Breakdown* parts, bool useSnee, bool tail=false)
{
    const auto eye=camera.eye();
    const auto center=[&](int i,int j){return primaryRay(i,j,renderSize,camera,.5f,.5f);};
    out.chord=chord(scene,eye,center(x,y));
    const auto uv=[&](int i,int j){return Environment::uv(env.rotation.toEnvironment(center(i,j)));};
    const auto dist=[](std::array<float,2> a,std::array<float,2> b) {
        const float du=std::abs(a[0]-b[0]);
        const float dx=Environment::width*std::min(du,1-du),dy=Environment::height*(a[1]-b[1]);
        return dx*dx+dy*dy;
    };
    const float footprint=std::sqrt(std::max(dist(uv(x,y),uv(x+1,y)),dist(uv(x,y),uv(x,y+1))));
    auto h=seed^0x24943ac9u;
    h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
    Lighting sum{};
    const int samples=detail && !tail ? 256 : 16;
    current=&out;
    exitParts=parts ? &parts->sss : nullptr;
    // Measure the next 16 samples without re-rendering the prefix. The
    // two capped direct components retain their original sample limits.
    const int start=tail ? 256 : 0;
    for (int done=start;done<start+samples;done+=16) {
        unsigned active=0;
        for (unsigned k=0;k<componentCount;++k)
            if (done<sampleLimits[k] || (tail && sampleLimits[k]==256)) active|=1u<<k;
        for (int a=0;a<4;++a) {
            auto cr=seed^(0x85ebca6bu*(done+1u))^(0xc2b2ae35u*(a+1u));
            const float dx=random01(cr),dy=random01(cr);
            const auto ray=primaryRay(x,y,renderSize,camera,(a%2+dx)/2,(a/2+dy)/2);
            V n{},p{},shading{};
            const auto* hit=intersectScene(scene,eye,ray,n,p,nullptr,&shading);
            if (!hit) {
                out.sky=snee::advance(out.sky,env.sky.sampleSkybox(env.rotation.toEnvironment(ray),footprint),4.f/samples);
                continue;
            }
            out.coverage+=4.f/samples;
            auto rng=seed^(0x9e3779b9u*(done+a+1u));
            const auto rate=useSnee ? snee::connectionRate(*hit,env.direct,active) : 0.f;
            snee::Sampler sampler{rate,rng^0x73bca452u,true};
            // Equal camera strata, with two extra walks in the shared test.
            const int count=4+int(shared && (a+int(h&3u))%4<2);
            auto value=sampleSurface(env,scene,p,n,shading,{-ray.x,-ray.y,-ray.z},*hit,
                done/4,count,seed,rng,false,true,MetalScattering::KullaConty,active,a,4,rate>0 ? &sampler : nullptr);
            if (count!=4) for (auto& term:value.terms) term=snee::advance({},term,4.f/count);
            sum.add(value);
        }
    }
    current=nullptr;
    exitParts=nullptr;
    for (unsigned k=0;k<componentCount;++k)
        sum.terms[k]=snee::advance({},sum.terms[k],1.f/std::min(sampleLimits[k],samples));
    out.beauty=sum.sum(allLightingComponents);
    out.sss=sum.terms[subsurfaceTerm];
    if (parts) {
        for (auto group:{&parts->sss.direct,&parts->sss.reflectedDirect,&parts->sss.sky,&parts->sss.rehit})
            for (auto& value:*group) value=snee::advance({},value,1.f/samples);
        parts->directSpecular=sum.terms[1];
        parts->indirectSpecular=sum.terms[3];
        parts->transmission=sum.terms[transmissionTerm];
    }
}

// Sample the same regular 16 x 16 grid for both strategies. Independent
// batches retain the normal AA and component limits before averaging.
bool reference(const Camera& camera, const EnvironmentLighting& env, const std::vector<Sphere>& scene,
               unsigned base, int batches)
{
    constexpr int points=16*16;
    std::vector<Pixel> data(batches*points*2);
    renderPixelRanges(data.size(),[&](size_t begin, size_t end) {
        rgbWalk::Scope rgb(false);
        for (size_t k=begin;k<end;++k) {
            const unsigned i=unsigned(k/2);
            const int x=243+2+4*(i%16), y=209+2+4*(i/16%16);
            const auto seed=unsigned(y*900+x)^(0x27d4eb2du*(base+i/points));
            measure(data[k],x,y,seed,camera,env,scene,false,true,nullptr,(k&1)!=0);
        }
        return true;
    });
    const auto name="sss-rr-grid-"+std::to_string(base)+"-"+std::to_string(batches)+".bin";
    std::ofstream f(name,std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(Pixel));
    f.close();
    return bool(f);
}

// Many independent AA batches at one coordinate, without denoising. Retain
// the two MIS-free terms so the other estimator uses the very same paths.
bool pointTest(const Camera& camera, const EnvironmentLighting& env, const std::vector<Sphere>& scene,
               int x, int y, unsigned base, int count, const std::string& tag)
{
    std::vector<rehitTest::Parts> returns(count);
    std::vector<Breakdown> parts(count);
    renderPixelRanges(count,[&](size_t begin, size_t end) {
        rgbWalk::Scope rgb(false);
        walkPolicy=WalkPolicy::Fixed;
        for (size_t k=begin;k<end;++k) {
            const auto seed=unsigned(y*900+x)^(0x27d4eb2du*(base+unsigned(k)));
            rehitTest::parts=&returns[k];
            Pixel pixel{};
            measure(pixel,x,y,seed,camera,env,scene,false,true,&parts[k],true);
        }
        rehitTest::parts=nullptr;
        return true;
    });
    const auto name="sss-rr-"+tag+"-"+std::to_string(base)+"-"+std::to_string(count);
    std::ofstream a(name+".parts",std::ios::binary), b(name+".returns",std::ios::binary);
    a.write(reinterpret_cast<const char*>(parts.data()),parts.size()*sizeof(Breakdown));
    b.write(reinterpret_cast<const char*>(returns.data()),returns.size()*sizeof(rehitTest::Parts));
    a.close();
    b.close();
    return a && b;
}

// Compare the same two rectangles as the horn test while retaining the
// full camera coordinates in all random streams. Pack them side by side.
bool hornReference(const Camera& camera, const EnvironmentLighting& env, const std::vector<Sphere>& scene,
                   unsigned base, int count, double exposure)
{
    constexpr size_t width=64, height=48, pixels=width*height;
    struct Sample { V beauty; float coverage; };
    static_assert(sizeof(Sample)==4*sizeof(float));
    std::vector<Sample> data(count*pixels);
    const auto start=Clock::now();
    renderPixelRanges(data.size(),[&](size_t begin,size_t end) {
        rgbWalk::Scope rgb(true,SubsurfaceExit::Refracted);
        for (size_t i=begin;i<end;++i) {
            const int col=int(i%width);
            const int x=(col<32 ? 436 : 496)+col%32, y=217+int(i/width%height);
            Pixel pixel{};
            const unsigned seed=base+unsigned(i/pixels);
            measure(pixel,x,y,unsigned(y*900+x)^(0x27d4eb2du*seed),
                    camera,env,scene,false,true,nullptr,false);
            data[i]={pixel.beauty,pixel.coverage};
        }
        return true;
    });
    const auto name="sss-horn-"+std::to_string(base)+"-"+std::to_string(count);
    std::ofstream file(name+".bin",std::ios::binary);
    file.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(Sample));
    file.close();
    const double seconds=std::chrono::duration<double>(Clock::now()-start).count();
    std::ofstream meta(name+".txt");
    meta.precision(12);
    meta<<seconds<<" "<<exposure<<"\n";
    meta.close();
    printf("%s %.3f s\n",name.c_str(),seconds);
    return file && meta;
}

// Independent blocks of the same 256 spp estimator used for the exit comparison.
// Write linear components before any denoising, exposure or display transform.
bool rawReference(const Camera& camera, const EnvironmentLighting& env, const std::vector<Sphere>& scene,
                  int width, int x0, int y0, unsigned base, int count, double exposure)
{
    struct Sample { V beauty, sss, sky; float coverage; };
    static_assert(sizeof(Sample)==10*sizeof(float));
    std::vector<Sample> frame(width*width);
    for (int k=0;k<count;++k) {
        const unsigned seed=base+k;
        const auto start=Clock::now();
        renderPixelRanges(frame.size(),[&](size_t begin,size_t end) {
            rgbWalk::Scope rgb(true,SubsurfaceExit::Refracted);
            for (size_t i=begin;i<end;++i) {
                const int x=x0+int(i)%width, y=y0+int(i)/width;
                Pixel pixel{};
                measure(pixel,x,y,unsigned(y*renderSize.width+x)^(0x27d4eb2du*seed),
                        camera,env,scene,false,true,nullptr,false);
                frame[i]={pixel.beauty,pixel.sss,pixel.sky,pixel.coverage};
            }
            return true;
        });
        const auto name="sss-raw-"+std::to_string(renderSize.width)+"-"+std::to_string(x0)+"-"+
            std::to_string(y0)+"-"+std::to_string(width)+"-"+std::to_string(seed);
        std::ofstream file(name+".bin",std::ios::binary);
        file.write(reinterpret_cast<const char*>(frame.data()),frame.size()*sizeof(Sample));
        file.close();
        if (!file) return false;
        const double seconds=std::chrono::duration<double>(Clock::now()-start).count();
        std::ofstream meta(name+".txt");
        meta.precision(12);
        meta<<seconds<<" "<<exposure<<"\n";
        meta.close();
        if (!meta) return false;
        printf("%s %.3f s\n",name.c_str(),seconds);
        fflush(stdout);
    }
    return true;
}

bool run(const std::string& model, const std::string& id, int width, unsigned base, int pairs, const std::string& mode,
         int x0=211, int y0=177, int rotation=0)
{
    const bool horn=mode=="raw-horn";
    const bool raw=mode=="raw-frame" || mode=="raw-crop" || horn;
    const bool mixed=mode=="mixed", frame=mode=="exit-frame" || mode=="raw-frame";
    const bool thin=mode=="thin" || mixed;
    const bool point=mode=="point", region=mode=="region" || mode=="region-base" || point || thin || mode=="raw-crop";
    const bool rehit=mode=="rehit" || mode=="region", tail=mode=="tail";
    const bool shared=mode=="shared", useSnee=!thin && (shared || mode=="paths-snee" || region || rehit || tail);
    const bool paths=mode=="paths" || mode=="paths-snee" || region || rehit || tail || frame || horn;
    const bool detail=mode=="detail" || paths || mode=="grid";
    if (!shared && !detail && mode!="split") return false;
    if (point ? width!=1 : (width<64 || width>1024)) return false;
    if (pairs<1 || pairs>(point ? 65536 : mode=="grid" || raw ? 1024 : 32)) return false;
    if (raw && rotation!=0) return false;
    if (detail && ((!region && !frame && width!=(horn ? 64 : 128)) || sampleLimits!=SampleLimits{16,32,256,256,256,256})) return false;
    if (region && (x0<0 || x0>900-width || y0<0 || y0>900-width || (rotation!=0 && rotation!=180))) return false;
    const auto tag=region ? mode+"-"+std::to_string(x0)+"-"+std::to_string(y0)+"-"+std::to_string(rotation) : mode;
    assetsDirectory=std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets() || !loadEnvironmentPresets()) return false;
    const auto group=std::find_if(assetSets.begin(),assetSets.end(),[&](auto& g){return g.id==model;});
    const auto it=std::find_if(environmentPresets.begin(),environmentPresets.end(),[&](auto& e){return e.id==id;});
    const auto skin=materialIndex("subsurface.skin-10");
    if (group==assetSets.end() || it==environmentPresets.end() || skin<0 || group->spheres->empty()) return false;
    auto scene=*group->spheres;
    for (auto& s:scene) {
        if (!s.mesh) return false;
        s.material=materialLibrary[skin].value;
    }
    EnvironmentLighting env;
    if (!env.sky.load(assetsDirectory/it->hdr,{},it->unitLuminance/sceneUnitLuminance) ||
        !env.direct.load(assetsDirectory/it->lightData) || !env.direct.enabled()) return false;
    const float y=(it->yawDegrees+rotation)*pi/180, p=it->pitchDegrees*pi/180;
    env.rotation={std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
    env.direct.direction=env.rotation.toWorld(env.direct.direction);
    env.direct.tangent=env.rotation.toWorld(env.direct.tangent);
    env.direct.bitangent=env.rotation.toWorld(env.direct.bitangent);
    const int size=detail && !frame ? 900 : width;
    renderSize={size,size};
    yaw=thin || frame || raw ? pi : -30*pi/180;
    pitch=thin || frame || raw ? 0 : -10*pi/180;
    if (frame) x0=y0=0;
    env.sky.buildSkyboxMips();
    const auto camera=currentCamera();
    if (horn) return hornReference(camera,env,scene,base,pairs,std::exp2(it->initialStops()));
    if (raw) return rawReference(camera,env,scene,width,x0,y0,base,pairs,std::exp2(it->initialStops()));
    if (point) return pointTest(camera,env,scene,x0,y0,base,pairs,tag);
    if (mode=="grid") return reference(camera,env,scene,base,pairs);
    std::vector<Pixel> data(width*width);
    std::vector<ViewportPixel> filtered(data.size());
    std::vector<Breakdown> parts(paths ? data.size() : 0);
    std::vector<rehitTest::Parts> returns(rehit ? data.size() : 0);
    std::vector<V> clear(thin ? data.size() : 0);
    // Cross the exit and RGB switches at the same four walks per AA ray.
    const int variants=frame ? 3 : mixed ? 1 : thin ? 4 : paths ? 1 : 2;
    for (int r=0;r<variants*pairs;++r) {
        const unsigned seed=base+r/variants;
        const bool hybrid=mixed || (frame && r%variants==1);
        const bool diffuse=frame ? r%variants==2 : thin && (r&2);
        const bool shareRgb=shared || frame || mixed || (thin && (r&1));
        const bool sparse=!paths && (seed+r)%2!=0;
        const auto suffix=hybrid ? "-mixed" : diffuse ? "-diffuse" : "-refracted";
        const auto name="sss-rr-"+tag+"-"+std::to_string(width)
            +"-"+std::to_string(seed)+(thin || frame ? suffix : "")
            +(thin || frame ? (shareRgb ? "-rgb" : "-split") : sparse ? "-sparse" : "-fixed");
        const auto start=Clock::now();
        renderPixelRanges(data.size(),[&](size_t begin,size_t end){
            rgbWalk::Scope rgb(shareRgb);
            setTestExit(hybrid ? ExitTest::DiffuseMultiple : diffuse ? ExitTest::DiffuseOnTransmission : ExitTest::Physical);
            walkPolicy=sparse ? WalkPolicy::SparseBoundary : WalkPolicy::Fixed;
            recordBoundaryPath=record;
            for (size_t i=begin;i<end;++i) {
                data[i]={};
                const int x=int(i)%width+(detail ? x0 : 0);
                const int yPixel=int(i)/width+(detail ? y0 : 0);
                if (paths) parts[i]={};
                if (thin) {
                    clear[i]={};
                    clearEnvironment=&clear[i];
                }
                if (rehit) {
                    returns[i]={};
                    rehitTest::parts=&returns[i];
                }
                measure(data[i],x,yPixel,unsigned(yPixel*size+x)^(0x27d4eb2du*seed),camera,env,scene,shared,detail,
                        paths ? &parts[i] : nullptr,useSnee,tail);
            }
            rehitTest::parts=nullptr;
            clearEnvironment=nullptr;
            setTestExit(ExitTest::Physical);
            recordBoundaryPath=nullptr;
            walkPolicy=WalkPolicy::Fixed;
            return true;
        });
        const auto traced=Clock::now();
        for (size_t i=0;i<data.size();++i) {
            const auto& s=data[i];
            filtered[i]={s.beauty.x,s.beauty.y,s.beauty.z,s.coverage};
        }
        if (!denoiseHdr(assetsDirectory.parent_path()/"build",ImageSize{width,width},filtered)) return false;
        const auto end=Clock::now();
        const double seconds=std::chrono::duration<double>(traced-start).count();
        const double total=std::chrono::duration<double>(end-start).count();
        std::ofstream f(name+".bin",std::ios::binary);
        if (!f.write(reinterpret_cast<const char*>(data.data()),data.size()*sizeof(Pixel))
            || !f.write(reinterpret_cast<const char*>(filtered.data()),filtered.size()*sizeof(ViewportPixel))) return false;
        f.close();
        if (paths) {
            std::ofstream file(name+".parts",std::ios::binary);
            file.write(reinterpret_cast<const char*>(parts.data()),parts.size()*sizeof(Breakdown));
            file.close();
            if (!file) return false;
        }
        if (thin) {
            std::ofstream file(name+".clear",std::ios::binary);
            file.write(reinterpret_cast<const char*>(clear.data()),clear.size()*sizeof(V));
            file.close();
            if (!file) return false;
        }
        if (rehit) {
            std::ofstream file(name+".returns",std::ios::binary);
            file.write(reinterpret_cast<const char*>(returns.data()),returns.size()*sizeof(rehitTest::Parts));
            file.close();
            if (!file) return false;
        }
        std::ofstream meta(name+".txt");
        meta.precision(12);
        meta<<seconds<<" "<<total<<" "<<std::exp2(it->initialStops())<<"\n";
        if (!meta || !f) return false;
        printf("%s %.3f s including OIDN\n",name.c_str(),total);
        fflush(stdout);
    }
    return true;
}
}
