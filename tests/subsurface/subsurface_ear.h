// The studio test reweights one terminal lookup for two distant lights.
// A lighting preset needs a separate trace per rotation to sample its disk.
namespace earTest {
using V = waltzkin::Vec3;
struct Response { V beauty{}, clear{}, rehit{}, sss{}; };
struct LightingParts { V transmission{}, direct{}, sky{}, rehit{}; };
template<class Extra>
struct Pixel {
    Response main;
    Extra extra;
    float thickness{}, coverage{};
};

void add(Response& out, V color, V clear, V sss, bool rehit, float cosine)
{
    const float weight = .015f + (cosine > .81915204f ? 1.f : 0.f); // 35 degree cap
    out.beauty = snee::advance(out.beauty,color,weight);
    out.clear = snee::advance(out.clear,clear,weight);
    out.sss = snee::advance(out.sss,sss,weight);
    if (rehit) out.rehit = snee::advance(out.rehit,color,weight);
}

template<class Extra>
bool render(const EnvironmentLighting& env, int size, int spp, int seed,
            const std::string& prefix, const std::string& lighting = {})
{
    static_assert(sizeof(Pixel<Extra>)==26*sizeof(float));
    const int skin = materialIndex("subsurface.skin-10");
    size_t faces=0;
    float radius=0;
    V center{};
    if (skin<0 || !(std::ifstream("sss-ear.txt") >> faces >> radius >> center.x >> center.y >> center.z))
        return false;
    std::vector<Sphere> scene(1);
    auto& ear = scene.front();
    ear.radius = radius;
    ear.center = center;
    ear.material = materialLibrary[skin].value;
    ear.mesh = waltzkin::Mesh::load("sss-ear.ply",center,radius);
    if (!ear.mesh || ear.mesh->triangleCount()!=faces) return false;
    const V key = unitVector({-.30f,.32f,1.f});
    constexpr V ray{0,0,-1}, wo{0,0,1};
    std::vector<std::array<Pixel<Extra>,2>> image(size*size);
    const auto start = std::chrono::steady_clock::now();
    renderPixelRanges(image.size(),[&](size_t begin,size_t end) {
        rgbWalk::Scope shared(true);
        for (size_t i=begin; i<end; ++i) {
            const int x=int(i)%size, y=int(i)/size;
            auto origin=[&](float dx,float dy) -> V {
                return {center.x+6.7f*((x+dx)/size-.5f),6.7f*(.5f-(y+dy)/size),5};
            };
            V n{},p{},back{};
            if (intersectScene(scene,origin(.5f,.5f),ray,n,p)) {
                float t=std::numeric_limits<float>::infinity();
                const auto inside=snee::advance(p,ray,.00001f);
                if (ear.mesh->intersect(inside,ray,t,back))
                    for (auto& q:image[i]) q.thickness=10*(t+.00001f);
            }
            std::uint32_t stream=unsigned(i)^(0x27d4eb2du*unsigned(seed+1u));
            for (int k=0; k<spp; ++k) {
                const float dx=random01(stream), dy=random01(stream);
                const auto eye=origin(((k&1)+dx)*.5f,(((k>>1)&1)+dy)*.5f);
                const auto pathSeed=randomBits(stream);
                if (!intersectScene(scene,eye,ray,n,p)) continue;
                for (int mode=0; mode<2; ++mode) {
                    auto& q=image[i][mode];
                    q.coverage+=1;
                    setTestExit(mode ? ExitTest::DiffuseOnTransmission : ExitTest::Physical);
                    auto rng=pathSeed;
                    spherePath={};
                    V clear{};
                    ExitParts parts{};
                    if constexpr (std::is_same_v<Extra,LightingParts>) exitParts=&parts;
                    clearEnvironment=&clear;
                    rehitAtExit=false;
                    const auto s=traceSurface(env,scene,p,n,n,wo,ear,false,maxBounces,rng,false,true,
                                              MetalScattering::KullaConty);
                    clearEnvironment=nullptr;
                    exitParts=nullptr;
                    const auto c=s.sum(allLightingComponents);
                    if constexpr (std::is_same_v<Extra,LightingParts>) {
                        auto sum=[](V& a,V b){a=snee::advance(a,b,1);};
                        sum(q.main.beauty,c);
                        sum(q.main.clear,clear);
                        sum(q.main.sss,s.terms[subsurfaceTerm]);
                        if (rehitAtExit) sum(q.main.rehit,c);
                        sum(q.extra.transmission,s.terms[transmissionTerm]);
                        for (int j=0; j<2; ++j) {
                            sum(q.extra.direct,parts.direct[j]);
                            sum(q.extra.direct,parts.reflectedDirect[j]);
                            sum(q.extra.sky,parts.sky[j]);
                            sum(q.extra.rehit,parts.rehit[j]);
                        }
                    } else {
                        const auto d=spherePath.exit;
                        const float xy=d.x*key.x+d.y*key.y;
                        add(q.main,c,clear,s.terms[subsurfaceTerm],rehitAtExit,xy+d.z*key.z);
                        add(q.extra,c,clear,s.terms[subsurfaceTerm],rehitAtExit,xy-d.z*key.z);
                    }
                }
            }
        }
        setTestExit(ExitTest::Physical);
        return true;
    });
    const auto name=prefix+std::to_string(faces)+"-"+std::to_string(size)+"-"+
                    std::to_string(spp)+"-"+std::to_string(seed)+(lighting.empty() ? ".bin" : ".day");
    const auto pending=name+"."+std::to_string(GetCurrentProcessId())+".tmp";
    std::ofstream file(pending,std::ios::binary);
    // Publish the lighting and pixels together only once the write has succeeded.
    if (!lighting.empty()) file<<"WALTZKIN_EAR_1 "<<faces<<" "<<size<<" "<<spp<<" "<<seed<<"\n"<<lighting;
    file.write(reinterpret_cast<const char*>(image.data()),image.size()*sizeof(image[0]));
    file.close();
    std::error_code error;
    if (file) std::filesystem::rename(pending,name,error);
    if (!file || error) {
        std::filesystem::remove(pending,error);
        return false;
    }
    std::printf("%s %.2f s\n",name.c_str(),
                std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count());
    return true;
}

bool run(int size, int spp, int seed, const std::string& id, int rotation)
{
    if (size<64 || size>768 || spp<4 || spp>4096 || spp%4 || seed<0) return false;
    assetsDirectory = std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets()) return false;
    EnvironmentLighting env{};
    if (id.empty())
        return loadUniformSky(env) && render<Response>(env,size,spp,seed,"sss-pinna-");
    if (!loadEnvironmentPresets()) return false;
    const auto it=std::find_if(environmentPresets.begin(),environmentPresets.end(),
                               [&](const auto& e){return e.id==id;});
    if (it==environmentPresets.end() ||
        !env.sky.load(assetsDirectory/it->hdr,{},it->unitLuminance/sceneUnitLuminance) ||
        !env.direct.load(assetsDirectory/it->lightData) || !env.direct.enabled()) return false;
    const float y=std::remainder(it->yawDegrees+rotation,360.f)*(pi/180.f);
    const float p=std::remainder(it->pitchDegrees,360.f)*(pi/180.f);
    env.rotation={std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
    auto& light=env.direct;
    light.direction=env.rotation.toWorld(light.direction);
    light.tangent=env.rotation.toWorld(light.tangent);
    light.bitangent=env.rotation.toWorld(light.bitangent);
    const auto prefix="sss-pinna-day-"+std::to_string(rotation)+"-";
    const auto d=light.direction, lux=light.illuminanceLux;
    std::ostringstream info;
    info.precision(12);
    info<<rotation<<" "<<id<<"\n"<<std::exp2(it->initialStops())<<" "<<d.x<<" "<<d.y<<" "<<d.z
        <<" "<<lux.x<<" "<<lux.y<<" "<<lux.z<<"\n";
    return render<LightingParts>(env,size,spp,seed,prefix,info.str());
}
}
