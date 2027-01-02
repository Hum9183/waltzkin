#pragma once

namespace clearCoat {
using waltzkin::Vec3;
using waltzkin::Material;
constexpr Vec3 n{0,0,1};

Material read(const wchar_t* fields)
{
    const auto json = jsonApi::JsonObject::Parse(winrt::hstring(
        std::wstring(L"{\"baseColor\":[1,1,1],\"coat\":") + fields + L"}"));
    return readMaterial(json,.5);
}

bool inputs()
{
    if (read(LR"({"weight":0})").coat || read(LR"({"ior":1})").coat) return false;
    for (auto fields : {LR"({"roughness":-1})",LR"({"weight":1.1})",LR"({"ior":0.9})",
                        LR"({"anisotropy":1.1})",LR"({"weight":"bad"})",LR"({"scratches":{}})",
                        LR"({},"transmission":1)",LR"({},"subsurface":{"meanFreePath":1})"}) {
        try { read(fields); return false; }
        catch (const winrt::hresult_error&) {}
    }
    return true;
}

// Separate the reflected coat from the underlying conductor at a real scratch.
bool direct(const Sphere& bare, const Sphere& coated, const Sphere& scratched)
{
    EnvironmentLighting env{};
    env.direct = {n,{1,0,0},{0,1,0},{1000,1000,1000}};
    std::optional<Material> scratch;
    for (int i=0; i<4096; ++i) {
        const float x = i*.0001f;
        const Vec3 normal{x,0,std::sqrt(1-x*x)};
        const Vec3 p{x*bare.radius,0,normal.z*bare.radius};
        const auto& m = resolveScratches(scratched.material,p,scratched.center,scratched.radius,normal,scratch);
        if (!scratch) continue;
        if (!m.coat || !m.conductor || m.coat->ggx.alphaT <= m.coat->ggx.alphaB ||
            m.anisotropy || m.roughness != bare.material.roughness) return false;
        const auto base = evaluateSpecularBrdf(bare.material,normal,n,n);
        const auto unchanged = evaluateSpecularBrdf(m,normal,n,n);
        if (base.x!=unchanged.x || base.y!=unchanged.y || base.z!=unchanged.z) return false;
        const auto sample = [&](const Sphere& s) {
            std::uint32_t seed=99;
            return traceSurface(env,{},p,normal,normal,n,s,true,0,seed,false,false,
                                MetalScattering::KullaConty,true,3);
        };
        const auto a = sample(bare), b = sample(coated), c = sample(scratched);
        const float surface = c.terms[directCoatTerm].x;
        const float cached = 1000*(c.directSpecularF0[0].x+c.directSpecularF90[0].x);
        return a.terms[directCoatTerm].x==0 && surface>0 && surface!=b.terms[directCoatTerm].x &&
               c.terms[0].x==0 && c.terms[1].x>0 && c.terms[1].x<a.terms[1].x &&
               std::abs(cached/c.terms[1].x-1)<.0002f &&
               c.sum(allLightingComponents).x == c.terms[1].x+surface;
    }
    return false;
}

bool reciprocal(const Material& m)
{
    std::uint32_t rng = 234;
    const auto direction = [&]() {
        const float z = .01f+.99f*random01(rng), r = std::sqrt(1-z*z), phi = 2*pi*random01(rng);
        return Vec3{r*std::cos(phi),r*std::sin(phi),z};
    };
    float worst = 0;
    for (int i=0; i<32768; ++i) {
        const auto l = direction(), v = direction();
        const auto a = evaluateBrdf(m,n,l,v), b = evaluateBrdf(m,n,v,l);
        const auto error = [](float x,float y) { return std::abs(x-y)/std::max(1.e-6f,std::max(x,y)); };
        worst = std::max({worst,error(a.x,b.x),error(a.y,b.y),error(a.z,b.z)});
    }
    std::printf("Max reciprocal relative error %.8g\n",worst);
    return worst < .0002f;
}

// Independent of VNDF draws and their mixture PDF. Use a broad coat here
// so a uniform midpoint grid resolves both lobes.
double quadrature(const Material& m, Vec3 view)
{
    constexpr int rows=512, columns=1024;
    double sum=0;
    for (int i=0; i<rows; ++i) {
        const float z=(i+.5f)/rows, r=std::sqrt(1-z*z);
        for (int j=0; j<columns; ++j) {
            const float phi=(j+.5f)*2*pi/columns;
            sum+=z*evaluateBrdf(m,n,{r*std::cos(phi),r*std::sin(phi),z},view).x;
        }
    }
    return sum*2*pi/(rows*columns);
}

double furnace(const EnvironmentLighting& env, const Material& m, Vec3 view, unsigned active)
{
    const Sphere sphere{{},1,m};
    constexpr int perBatch=16384, count=8*perBatch;
    std::uint32_t seed=712;
    double sum=0;
    for (int i=0; i<count; ++i) {
        const auto uv=indirectSobolSample(i%perBatch,255+i/perBatch,active,true,0,1);
        const auto sample=traceSurface(env,{},n,n,n,view,sphere,(i&2)==0,1,seed,
            false,false,MetalScattering::KullaConty,false,active,&uv);
        sum+=sample.sum(allLightingComponents).x;
    }
    return sum/count;
}

bool check()
{
    if (!inputs() || !loadFurnaceMaterials() || !loadMaterials("../assets/builtin/materials/paint.json")) return false;
    auto set=readAssetSet("../assets/builtin/models/paint.json");
    if (!set || !selectPreset(*set,"copper")) return false;
    const auto bare=set->spheres->front();
    if (!selectPreset(*set,"copper_coat")) return false;
    const auto coated=set->spheres->front();
    if (!selectPreset(*set,"copper_scratches")) return false;
    const auto scratched=set->spheres->front();
    if (bare.material.coat || !coated.material.coat || !scratched.material.coat ||
        !scratched.material.coat->scratches || !direct(bare,coated,scratched)) {
        std::puts("Coat direct or assignment test failed");
        return false;
    }
    EnvironmentLighting env{};
    if (!loadUniformSky(env) || !env.sky.hasImportanceDistribution()) return false;
    waltzkin::setGgxEnergyTable(indirect::integrateBrdf(),indirect::lutSize);
    waltzkin::setDielectricAlbedoTable(indirect::integrateDielectricAlbedo(),indirect::lutSize);
    auto white=coated.material;
    white.baseColor={1,1,1};
    white.conductor=waltzkin::ConductorIor{{0,0,0},{1,1,1},{1,1,1}};
    const auto dielectric=read(LR"({"roughness":0.48,"ior":1.6,"weight":0.6,"anisotropy":0.7,"anisotropyRotationDegrees":35})");
    auto brushed=coated.material;
    brushed.coat=dielectric.coat;
    waltzkin::setMetalAnisotropy(brushed,.8f,105);
    bool ok=reciprocal(coated.material) && reciprocal(dielectric) && reciprocal(brushed);
    for (float z : {1.f,.6f,.28f,.08f}) {
        const Vec3 v{std::sqrt(1-z*z),0,z};
        const double clean=furnace(env,white,v,12), specOnly=furnace(env,white,v,8);
        auto groove=white;
        groove.coat->ggx=scratched.material.coat->scratches->ggx;
        const double across=furnace(env,groove,v,12), along=furnace(env,groove,{0,v.x,z},12);
        std::printf("NoV %.2f white metal %.7f specOnly %.7f scratch T %.7f B %.7f\n",z,clean,specOnly,across,along);
        for (double e : {clean,specOnly,across,along}) ok &= e>.85 && e<1.005;
        ok &= std::abs(clean-specOnly)<.002;
    }
    for (auto m : {dielectric,brushed}) {
        for (float z : {.85f,.35f}) {
            const Vec3 v{std::sqrt(1-z*z),0,z};
            const double grid=quadrature(m,v), production=furnace(env,m,v,12);
            std::printf("Metal %.0f NoV %.2f integral %.7f MIS %.7f\n",m.metallic,z,grid,production);
            ok &= std::abs(grid-production)<.002 && production>0 && production<1.005;
        }
    }
    std::puts(ok?"PASS":"FAIL");
    return ok;
}
} // namespace clearCoat
