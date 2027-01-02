#pragma once

namespace brushed {
using waltzkin::Vec3;
constexpr Vec3 normal{0,0,1};

bool preset()
{
    if (!loadFurnaceMaterials()) return false;
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || model->spheres->size()!=12 || !selectPreset(*model,"brushed")) return false;
    for (size_t i = 0; i < 12; ++i) {
        const auto& m = model->spheres->at(i).material;
        const auto& base = model->spheres->at(i%4).material.baseColor;
        if (m.roughness != .35f || m.metallic != 1 || !m.conductor || bool(m.anisotropy) != (i >= 4) ||
            base.x != m.baseColor.x || base.y != m.baseColor.y || base.z != m.baseColor.z) return false;
        if (i >= 4 && std::abs(m.anisotropy->cosRotation - (i < 8 ? 1.f : 0.f)) > 1e-5f) return false;
    }
    const auto invalid = [](const wchar_t* fields) {
        const auto json = jsonApi::JsonObject::Parse(winrt::hstring(
            std::wstring(L"{\"baseColor\":[1,1,1],") + fields + L"}"));
        try { readMaterial(json,.35); }
        catch (const winrt::hresult_error&) { return true; }
        return false;
    };
    return invalid(L"\"anisotropy\":0.5") && invalid(L"\"metallic\":1,\"anisotropy\":1.1") &&
           invalid(L"\"metallic\":1,\"anisotropy\":-0.1") &&
           invalid(L"\"metallic\":1,\"anisotropyRotationDegrees\":\"90\"");
}

bool widthLimit()
{
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    const int copper = materialIndex("brushed.copper-90-0");
    if (!model || !selectPreset(*model,"brushed") || copper < 0 || metalWidthLimit) return false;
    assetSets.push_back(std::move(*model));
    auto& set = assetSets.back();
    const auto original = set.spheres;
    switchMetalWidthLimit(nullptr,true);
    if (set.spheres != original || !editMaterial(set,0,copper)) return false;
    const auto capped = set.spheres;
    const auto& source = *materialLibrary[copper].value.anisotropy;
    const auto& m = capped->front().material;
    if (!m.anisotropy || m.roughness != .9f || source.alphaT <= 1 || m.anisotropy->alphaT != 1 ||
        m.anisotropy->alphaB != source.alphaB || m.anisotropy->energy == source.energy ||
        !m.anisotropy->energy || capped->at(4).material.anisotropy->energy != original->at(4).material.anisotropy->energy)
        return false;
    switchMetalFresnel(nullptr,waltzkin::MetalFresnel::Approximate);
    if (set.spheres->front().material.anisotropy->alphaT != 1 ||
        !editMaterial(set,overrideSlot,copper) || set.spheres->back().material.anisotropy->alphaT != 1)
        return false;
    switchMetalWidthLimit(nullptr,false);
    const auto& restored = set.spheres->back().material;
    if (restored.conductor->fresnel != waltzkin::MetalFresnel::Approximate ||
        restored.anisotropy->alphaT != source.alphaT || restored.anisotropy->energy != source.energy ||
        m.anisotropy->alphaT != 1) return false;
    switchMetalFresnel(nullptr,waltzkin::MetalFresnel::Exact);
    assetSets.pop_back();
    return true;
}

// Check every cached unit-Fresnel D / visibility combination without the
// multi-scatter term. Use the same disk sample as the production integrator.
bool direct()
{
    EnvironmentLighting env{};
    env.direct = {{.6f,0,.8f},{.8f,0,-.6f},{0,1,0},{1000,1000,1000}};
    Sphere ball{{},1,materialLibrary[materialIndex("brushed.gold-35-0")].value};
    std::uint32_t rng = 712;
    const IndirectSample fixed{false,.5f,.5f};
    float axial;
    auto seed = rng;
    const float u = random01(seed), v = random01(seed);
    const Vec3 light = env.direct.sample(u,v,axial);
    const Vec3 h = unitVector({light.x,light.y,light.z+1});
    float previous = 0;
    for (const float degrees : {0.f,90.f}) {
        waltzkin::setMetalAnisotropy(ball.material,.95f,degrees);
        seed = rng;
        const auto rgb = traceSurface(env,{},normal,normal,normal,normal,ball,true,0,seed,
                                      false,false,MetalScattering::KullaConty,true,3,&fixed);
        const waltzkin::GgxFrame frame(normal,*ball.material.anisotropy);
        const float d = frame.distribution(h), vis = frame.visibility(light,normal);
        const float denom = 4*light.z;
        const float scales[]{vis,1/denom,vis*denom,1};
        const auto f = fresnelComponents(ball.material,dot(light,h));
        for (int i = 0; i < 8; ++i) {
            // Debug stores the response before the current illuminance is applied.
            const float expected = light.z/(float(sceneUnitLuminance)*axial) * scales[i%4]*(i<4 ? d : 1.f);
            const float actual = rgb.directSpecular[i].x;
            const float sum = rgb.directSpecularF0[i].x+rgb.directSpecularF90[i].x;
            if (!(std::abs(actual/expected-1)<1e-5f && std::abs(sum/expected-f.normal.x-f.grazing.x)<1e-5f))
                return false;
        }
        if (rgb.terms[0].x != 0 || !(rgb.terms[1].x > 0)) return false;
        std::printf("Direct, rotation %.0f: D %.7f red %.7f\n",degrees,d,rgb.terms[1].x);
        if (degrees == 90 && !(previous > 5*rgb.terms[1].x)) return false;
        previous = rgb.terms[1].x;
    }
    return true;
}

bool check()
{
    if (!preset()) { std::puts("Brushed preset failed"); return false; }
    if (!widthLimit()) { std::puts("Metal width limit failed"); return false; }
    if (!direct()) { std::puts("Brushed direct cache failed"); return false; }
    EnvironmentLighting env{};
    if (!loadUniformSky(env) || !env.sky.hasImportanceDistribution()) return false;
    waltzkin::setGgxEnergyTable(indirect::integrateBrdf(),indirect::lutSize);
    Sphere ball{{},1,{}};
    auto& m = ball.material;
    m.metallic = 1;
    m.baseColor = {1,1,1};
    m.conductor = waltzkin::ConductorIor{{0,0,0},{1,1,1},{1,1,1}};
    constexpr int batches = 16, perBatch = 8192, count = batches*perBatch;
    bool ok = true;
    std::puts("roughness limit NoV rotation   isoLUT   Kulla   specOnly   Smith   Smith_SE");
    for (bool limit : {false,true}) for (float rough : {.1f,.35f,.7f,.9f}) {
        if (limit && rough != .9f) continue;
        m.roughness = rough;
        for (float z : {1.f,.6f,.28f}) for (float degrees : {0.f,90.f}) {
            if (z==1 && degrees>0) continue;
            const Vec3 view{std::sqrt(1-z*z),0,z};
            waltzkin::setMetalAnisotropy(m,.95f,degrees);
            if (limit) waltzkin::limitMetalGgxWidth(m);
            auto old = ball;
            old.material.anisotropy->energy.reset(); // Keep anisotropic single scattering.
            double sums[4]{}, batchMean[batches]{};
            std::uint32_t seed = 718;
            for (int i = 0; i < count; ++i) {
                const auto integrate = [&](const Sphere& sphere, unsigned active, MetalScattering mode) {
                    const auto uv = indirectSobolSample(i%perBatch,311+i/perBatch,active,true,0,1);
                    return traceSurface(env,{},normal,normal,normal,view,sphere,(i & 2)==0,1,
                                        seed,false,false,mode,false,active,&uv).terms[3].x;
                };
                sums[0] += integrate(old,12,MetalScattering::KullaConty);
                sums[1] += integrate(ball,12,MetalScattering::KullaConty);
                sums[2] += integrate(ball,8,MetalScattering::KullaConty);
                const double smith = integrate(ball,12,MetalScattering::Smith);
                sums[3] += smith;
                batchMean[i/perBatch] += smith/perBatch;
            }
            for (double& value:sums) value/=count;
            double variance = 0;
            for (double mean : batchMean) variance += (mean-sums[3])*(mean-sums[3]);
            const double se = std::sqrt(variance/(batches*(batches-1)));
            std::printf("%.2f %d %.2f %2.0f %.7f %.7f %.7f %.7f %.7f\n",
                        rough,int(limit),z,degrees,sums[0],sums[1],sums[2],sums[3],se);
            ok &= std::abs(sums[1]-1)<.005 && std::abs(sums[2]-1)<.005 &&
                  std::abs(sums[3]-1)<5*se+.002 && se<.02;
        }
    }
    std::puts(ok ? "PASS" : "FAIL");
    return ok;
}
} // namespace brushed
