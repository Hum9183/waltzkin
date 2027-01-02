#define WALTZKIN_SSS_EXIT_TEST
// Exercise the actual CPU sphere integrator without starting the desktop UI.
#define WALTZKIN_COMPARE_SPHERES
#include "../src/main.cpp"
#include <cstdlib>
#include <cstring>
#include <random>
#include <queue>

namespace {
enum class ExitTest { Physical, Diffuse, DiffuseOnTransmission, DiffuseMultiple };

void setTestExit(ExitTest mode)
{
    rgbWalk::exitMode = mode == ExitTest::Physical ? SubsurfaceExit::Refracted : SubsurfaceExit::Diffuse;
    forceDiffuseExit = mode == ExitTest::Diffuse;
    diffuseMultipleOnly = mode == ExitTest::DiffuseMultiple;
}

constexpr int bands = 4;
constexpr int trials = 1 << 20;

struct TransmissionCounts {
    int total = 0;
    int pairs[bands][bands]{};
};

// Equal projected solid angle: sin^2(theta) is uniform under cosine sampling.
bool measureBoundary(float eta, float alpha, std::uint32_t rng, TransmissionCounts& counts)
{
    for (int i = 0; i < trials; ++i) {
        const float u = random01(rng);
        const waltzkin::Vec3 view{std::sqrt(u), 0, std::sqrt(1-u)};
        const auto hit = sampleDielectricBoundary({0,0,1}, view, alpha, eta, rng);
        if (!hit) return false;
        const auto d = hit->direction;
        const float length2 = dot(d,d);
        if (!std::isfinite(length2) || std::abs(length2-1) > 1e-4f ||
            (hit->transmitted ? d.z > 0 : d.z < 0)) return false;
        if (!hit->transmitted) continue;
        ++counts.total;
        const int in = static_cast<int>(u * bands);
        const int out = std::clamp(static_cast<int>((1-d.z*d.z) * bands), 0, bands-1);
        ++counts.pairs[in][out];
    }
    return true;
}

bool checkThinSheet(EnvironmentLighting& env)
{
    const auto model = readAssetSet("../assets/builtin/models/sheet.json");
    if (!model || model->spheres->size() != 1) return false;
    const auto& sheets = *model->spheres;
    if (!sheets.front().material.thinWalled || sheets.front().material.ior != 1.5f) return false;
    const auto close = [](float a, float b) { return std::abs(a-b) < 2.e-5f; };
    if (!close(thinReflectance(1,1.5f), 1.f/13) || thinReflectance(0,1) != 0 ||
        thinReflectance(0,1.5f) != 1) return false;

    std::uint32_t rng = 91;
    for (float side : {-1.f,1.f}) {
        for (float c : {1.f, .5f, .1f}) {
            const waltzkin::Vec3 wo{std::sqrt(1-c*c),0,side*c};
            const waltzkin::Vec3 ray{-wo.x,0,-wo.z};
            waltzkin::Vec3 n{}, p{};
            const auto* hit = intersectScene(sheets, wo, ray, n, p);
            if (!hit || !close(dot(n,wo),c)) return false;
            const auto eval = [&](unsigned mask) {
                return traceSurface(env, sheets, p, n, n, wo, *hit, false, 8, rng, false, true,
                                    MetalScattering::KullaConty, false, mask);
            };
            const float f = waltzkin::dielectricFresnelValue(c,1.5f);
            // Explicit sum over round trips, independent of the closed form.
            double t = 0, path = (1-f)*(1-f);
            for (int i=0; i<128; ++i) { t += path; path *= f*f; }
            const float expected = static_cast<float>(t);
            const auto white = eval(allLightingComponents);
            if (!close(white.terms[3].x,1-expected) || !close(white.terms[4].x,expected) ||
                !close(white.sum(allLightingComponents).x,1) ||
                !close(shadowTransmission(sheets,wo,ray).x,expected)) return false;
            // A unit-radiance disk identifies the outgoing direction of each lobe.
            const float sine = std::sin(DirectLight::angularRadius);
            env.direct.illuminanceLux = {float(sceneUnitLuminance)*pi*sine*sine,0,0};
            env.direct.direction = ray;
            const auto through = eval(transmissionComponent);
            env.direct.direction = {-wo.x,0,wo.z};
            const auto mirror = eval(8u);
            env.direct = {};
            if (!close(through.terms[4].x,2*expected) || through.terms[3].x != 0 ||
                !close(mirror.terms[3].x,2*(1-expected)) || mirror.terms[4].x != 0) return false;
            std::printf("Sheet side %.0f cosine %.2f R %.7f T %.7f\n",side,c,white.terms[3].x,white.terms[4].x);
        }
    }
    // A receiver behind the plate should lose only the reflected fraction.
    const Sphere receiver{{0,0,-2},1,{}};
    const waltzkin::Vec3 front{0,0,1};
    env.direct = {front, {1,0,0}, {0,1,0}, {1000,1000,1000}};
    const auto diffuse = [&](bool shadows) {
        auto seed = rng;
        return traceSurface(env, sheets, {0,0,-1}, front, front, front, receiver, false, 1, seed,
                            false, shadows, MetalScattering::KullaConty, false, 1).terms[0].x;
    };
    const float ratio = diffuse(true) / diffuse(false);
    env.direct = {};
    std::printf("Sheet direct diffuse ratio %.7f\n", ratio);
    return close(ratio, 12.f/13);
}

bool checkRoughSheet(EnvironmentLighting& env)
{
    auto model = readAssetSet("../assets/builtin/models/sheet.json");
    if (!model) return false;
    double previousSpread = 0;
    for (const auto preset : {"rough25", "rough50"}) {
        if (!selectPreset(*model, preset)) return false;
        const auto& sheets = *model->spheres;
        const auto& sheet = sheets.front();
        if (!sheet.material.thinWalled || !roughDielectric(sheet.material) ||
            hasEnergy(shadowTransmission(sheets,{0,0,1},{0,0,-1}))) return false;
        std::uint32_t rng = 197;
        for (float c : {1.f, .5f}) {
            double reference = 0;
            for (float side : {1.f,-1.f}) {
                const waltzkin::Vec3 n{0,0,side}, wo{std::sqrt(1-c*c),0,side*c};
                double r = 0, t = 0, spread = 0, squares = 0;
                constexpr int count = 262144;
                for (int i=0; i<count; ++i) {
                    spherePath = {};
                    const auto sample = traceSurface(env,sheets,{},n,n,wo,sheet,false,2,rng,false,true,
                                                     MetalScattering::KullaConty);
                    const auto reflected = sample.terms[3].x, transmitted = sample.terms[4].x;
                    if ((reflected > 0 && dot(n,spherePath.exit) <= 0) ||
                        (transmitted > 0 && dot(n,spherePath.exit) >= 0)) return false;
                    squares += (reflected+transmitted)*(reflected+transmitted);
                    r += reflected;
                    t += transmitted;
                    spread += transmitted * (1.0 + dot(wo,spherePath.exit));
                }
                std::printf("%s cosine %.1f side %.0f R %.6f T %.6f spread %.6f\n",
                            preset,c,side,r/count,t/count,spread/t);
                const double mean = (r+t)/count;
                const double se = std::sqrt(std::max(0.,squares/count-mean*mean)/count);
                std::printf("sum %.6f SE %.6f\n",mean,se);
                if (!(r>0 && t>0 && std::abs(mean-1)<.005 && std::abs(mean-1)<.001+5*se)) return false;
                if (side>0) reference = t/count;
                else if (std::abs(reference-t/count)>.01) return false;
                if (c==1 && side>0) {
                    if (!(spread/t > previousSpread)) return false;
                    previousSpread = spread/t;
                }
            }
        }
        // Cross-check grazing incidence with roulette effectively disabled.
        // An unabsorbed path should then exit with unit weight.
        comparisonRouletteStart = 10000;
        std::uint32_t seed = 9137;
        double energy = 0;
        for (int i=0; i<65536; ++i) {
            const waltzkin::Vec3 n{0,0,1}, wo{std::sqrt(.75f),0,.5f};
            const auto sample = traceSurface(env,sheets,{},n,n,wo,sheet,false,2,seed,false,true,
                                             MetalScattering::KullaConty);
            energy += sample.sum(allLightingComponents).x;
        }
        comparisonRouletteStart = 8;
        std::printf("%s delayed roulette sum %.7f\n",preset,energy/65536);
        if (!(std::abs(energy/65536-1)<.0001)) return false;
        // A disk behind the sheet contributes through exit sampling, even
        // when only transmission is still accumulating.
        const waltzkin::Vec3 front{0,0,1};
        env.direct = {{0,0,-1},{1,0,0},{0,1,0},{1000,0,0}};
        double red = 0, green = 0;
        for (int i=0; i<4096; ++i) {
            const auto sample = traceSurface(env,sheets,{},front,front,front,sheet,false,2,rng,
                false,true,MetalScattering::KullaConty,false,transmissionComponent);
            if (sample.terms[3].x != 0) return false;
            red += sample.terms[4].x;
            green += sample.terms[4].y;
        }
        env.direct = {};
        if (!(std::isfinite(red) && red>green && green>0)) return false;
    }
    return true;
}

bool checkTintedSheet(EnvironmentLighting& env)
{
    auto model = readAssetSet("../assets/builtin/models/sheet.json");
    if (!model) return false;
    const waltzkin::Vec3 n{0,0,1};
    const auto close = [](double a, double b) { return std::abs(a-b)<2.e-5; };
    for (const auto preset : {"green_smooth","green_rough25","green_rough50"}) {
        if (!selectPreset(*model,preset)) return false;
        const auto& sheets = *model->spheres;
        auto clear = sheets;
        clear.front().material.absorption = {};
        for (float c : {1.f,.5f}) {
            const waltzkin::Vec3 wo{std::sqrt(1-c*c),0,c};
            const bool rough = roughDielectric(sheets.front().material);
            const int count = rough ? 65536 : 1;
            std::uint32_t rng = 912;
            double red=0, green=0, blue=0;
            for (int i=0; i<count; ++i) {
                auto seed = rng;
                const auto sample = [&](const std::vector<Sphere>& scene,std::uint32_t& state) {
                    return traceSurface(env,scene,{},n,n,wo,scene.front(),false,2,state,false,true,
                                        MetalScattering::KullaConty);
                };
                const auto tinted = sample(sheets,rng);
                const auto plain = sample(clear,seed);
                const auto r = tinted.terms[3], t = tinted.terms[transmissionTerm];
                const auto bounded = [](waltzkin::Vec3 rgb, float limit) {
                    return 0<=rgb.x && rgb.x<=rgb.z && rgb.z<=rgb.y && rgb.y<=limit+1.e-6f;
                };
                if (!bounded(r,plain.terms[3].x) || !bounded(t,plain.terms[transmissionTerm].x)) return false;
                if (!rough) {
                    const double f = waltzkin::dielectricFresnelValue(c,1.5f);
                    const auto shadow = shadowTransmission(sheets,wo,{-wo.x,0,-wo.z});
                    const auto check = [&](double channel, float reflection, float transmission, float visibility) {
                        const double a = std::pow(channel,1/std::sqrt(1-(1-c*c)/2.25));
                        double expectedR=f, expectedT=0, path=(1-f)*a;
                        for (int j=0; j<128; ++j) {
                            (j%2 ? expectedR : expectedT) += path*(1-f);
                            path *= f*a;
                        }
                        return close(expectedR,reflection) && close(expectedT,transmission) && close(expectedT,visibility);
                    };
                    if (!check(.22,r.x,t.x,shadow.x) || !check(.86,r.y,t.y,shadow.y) ||
                        !check(.42,r.z,t.z,shadow.z)) return false;
                }
                red+=t.x; green+=t.y; blue+=t.z;
            }
            if (!(green>blue && blue>red && red>0)) return false;
            std::printf("%s cosine %.1f T %.6f %.6f %.6f\n",preset,c,red/count,green/count,blue/count);
        }
    }
    return true;
}

Sphere furnaceCube(bool dent = false, float halfDepth=1, bool splitSlots=false)
{
    // The center of the top face approximates a half-space. Record leakage separately.
    const auto path = std::filesystem::temp_directory_path() /
        ("waltzkin-sss-" + std::to_string(GetCurrentProcessId()) + ".obj");
    {
        std::ofstream file(path);
        for (float z : {-halfDepth,halfDepth})
            file << "v -1 -1 " << z << "\nv 1 -1 " << z << "\nv 1 1 " << z << "\nv -1 1 " << z << "\n";
        if (splitSlots) file << "usemtl first\n";
        file << "f 4 3 2 1\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\n";
        if (dent) {
            file << "v 0 0 -0.4\nf 5 6 9\nf 6 7 9\n";
            if (splitSlots) file << "usemtl other\n";
            file << "f 7 8 9\nf 8 5 9\n";
        } else file << "f 5 6 7 8\n";
    }
    Sphere cube{{},std::sqrt(2.f+halfDepth*halfDepth),{}};
    cube.mesh = waltzkin::Mesh::load(path,{},cube.radius);
    std::filesystem::remove(path);
    return cube;
}

#include "subsurface/subsurface_lut.h"
#include "subsurface/subsurface_high.h"
#include "subsurface/subsurface_roulette.h"
bool loadUniformSky(EnvironmentLighting& env)
{
    env.rotation = {0,1,0,1};
    const auto path = std::filesystem::temp_directory_path() /
        ("waltzkin-furnace-" + std::to_string(GetCurrentProcessId()) + ".hdr");
    {
        std::ofstream file(path, std::ios::binary);
        file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
        const unsigned char row[]{2,2,0,8,136,128,136,128,136,128,136,129};
        for (int i=0; i<4; ++i) file.write(reinterpret_cast<const char*>(row),sizeof(row));
    }
    const bool loaded = env.sky.load(path, {}, 1);
    std::filesystem::remove(path);
    return loaded;
}

#include "subsurface/subsurface_cap_audit.h"
#include "subsurface/subsurface_channels.h"
#include "subsurface/subsurface_cap_flights.h"
#include "subsurface/subsurface_images.h"
#include "subsurface/subsurface_integral.h"
#include "subsurface/subsurface_light_rate.h"
#include "subsurface/subsurface_angles.h"
#include "subsurface/subsurface_plane.h"
#include "subsurface/subsurface_triangle.h"
#include "subsurface/subsurface_faces.h"
#include "subsurface/subsurface_fold.h"
#include "subsurface/subsurface_slope.h"
#include "subsurface/subsurface_dragon.h"
#include "subsurface/subsurface_profile.h"
#include "subsurface/subsurface_slab.h"
#include "subsurface/subsurface_shapes.h"
#include "subsurface/subsurface_ear.h"
#include "subsurface/subsurface_boundary_audit.h"

bool checkMeshSnee(EnvironmentLighting& env,bool cap=false)
{
    env.direct={{1,0,0},{0,0,-1},{0,1,0},{1000,1000,1000}};
    bool passed=true;
    for (bool dent : {false,true}) {
        auto cube=furnaceCube(dent);
        if (!cube.mesh) return false;
        const snee::V i{-.75f,0,.2f}, j{.75f,0,.2f};
        if (snee::clearSegment(cube,i,j)==dent ||
            snee::firstBoundary(cube,i,{1,0,0},1.75f)==dent) return false;
        auto& mat=cube.material;
        mat.meanFreePath={.4f,.4f,.4f};
        mat.ior=1.4f;
        mat.scatteringAlbedo={.9f,.9f,.9f};
        for (float rough : {.1f,.5f,.9f}) {
            if (cap) {
                mat.meanFreePath={.4f,.25f,.15f};
                mat.scatteringAlbedo={.9f,.7f,.5f};
            }
            mat.roughness=rough;
            const std::vector<Sphere> scene{cube};
            const float rate=snee::connectionRate(cube,env.direct,subsurfaceComponent);
            if (!rate || snee::connectionRate(cube,env.direct,transmissionComponent)) return false;
            constexpr int samples=8192;
            const int batches=cap ? 16 : rough<.2f ? 1024 : 32;
            struct Pair { double base=0,delta=0,added=0; bool valid=true; };
            std::vector<Pair> results(batches);
            lut::parallel(batches,[&](int b){
                rgbWalk::Scope shared(cap);
                auto& row=results[b];
                std::mt19937 seeds(89301+b);
                for (int k=0;k<samples;++k) {
                    std::uint32_t a=seeds(), c=a;
                    snee::Sampler sampler{cap ? 0.f : rate,static_cast<std::uint32_t>(seeds()),true,cap};
                    const auto eval=[&](std::uint32_t& rng,snee::Sampler* extra) {
                        const snee::V n{1,0,0};
                        return traceSurface(env,scene,{1,.1f,.2f},n,n,n,cube,false,2,rng,
                            false,true,MetalScattering::KullaConty,false,subsurfaceComponent,
                            nullptr,true,extra).terms[subsurfaceTerm].x;
                    };
                    const double base=eval(a,nullptr), combined=eval(c,&sampler);
                    const double delta=combined-base;
                    row.valid &= a==c && std::isfinite(combined) && combined>=0 &&
                        std::abs(delta-sampler.added.x+sampler.removed.x)<1.e-4*(1+base+combined);
                    row.base+=base/samples;
                    row.delta+=delta/samples;
                    row.added+=sampler.added.x/samples;
                }
            });
            double base=0,delta=0,added=0,var=0;
            for (auto row:results) {
                if (!row.valid) return false;
                base+=row.base/batches;
                delta+=row.delta/batches;
                added+=row.added/batches;
            }
            for (auto row:results) var+=(row.delta-delta)*(row.delta-delta);
            const double se=std::sqrt(var/(batches*(batches-1)));
            printf("mesh dent %d rough %.1f base %.7f added %.7f delta %+.7f SE %.7f z %+.3f\n",
                   dent,rough,base,added,delta,se,delta/se);
            passed &= added>0 && se>0 && std::abs(delta)<5*se;
        }
    }
    return passed;
}

bool loadFurnaceMaterials()
{
    return loadMaterials("../assets/builtin/materials/dielectric.json") &&
           loadMaterials("../assets/builtin/materials/metal.json") &&
           loadMaterials("../assets/builtin/materials/brushed.json") &&
           loadMaterials("../assets/builtin/materials/glass.json") &&
           loadMaterials("../assets/builtin/materials/subsurface.json");
}

#include "subsurface/subsurface_regression.h"

// Normal incidence on a smooth, thick, isotropically scattering half-space.
// The reverse path starts at the face center. A unit sky weights every exit
// equally. Count exits on other faces separately to check the finite domain.
bool checkSubsurfaceHalfSpace(const EnvironmentLighting& env)
{
    auto cube = furnaceCube();
    if (!cube.mesh) return false;
    auto& material = cube.material;
    material.roughness = 0;
    material.scatteringAlbedo = {.9f,.9f,.9f};
    constexpr waltzkin::Vec3 n{0,0,1};
    constexpr int batches = 64, samples = 131072;
    bool ok = true;
    struct Case { float ior, extinction; double reference; };
    // Independent half-space quadrature in subsurface/subsurface_half_space.py.
    for (auto test : {Case{1,64,.41494747913}, Case{1.5f,64,.25991856992},
                      Case{1.5f,128,.25991856992}}) {
        material.ior = test.ior;
        const float m = 1/test.extinction;
        material.meanFreePath = {m,m,m};
        struct Batch { double front=0, spec=0, sss=0, leak=0; };
        std::array<Batch,batches> rows{};
        lut::parallel(batches,[&](int b) {
            rgbWalk::Scope shared(false);
            std::mt19937 seeds(624000+b);
            auto& row = rows[b];
            for (int i=0; i<samples; ++i) {
                std::uint32_t rng = seeds();
                spherePath = {};
                const auto light = traceSurface(env,{},n,n,n,n,cube,false,2,rng,false,true,
                                                MetalScattering::KullaConty);
                const double value = light.sum(allLightingComponents).x;
                if (spherePath.exitPosition.z < .99999f) {
                    row.leak += value/samples;
                } else {
                    row.front += value/samples;
                    row.spec += double(light.terms[3].x)/samples;
                    row.sss += double(light.terms[subsurfaceTerm].x)/samples;
                }
            }
        });
        double mean=0, spec=0, sss=0, leak=0, sum=0;
        for (auto row : rows) {
            mean += row.front/batches;
            spec += row.spec/batches;
            sss += row.sss/batches;
            leak += row.leak/batches;
        }
        for (auto row : rows) sum += (row.front-mean)*(row.front-mean);
        const double se = std::sqrt(sum/(batches*(batches-1)));
        const double fresnel = std::pow((test.ior-1.)/(test.ior+1.),2);
        const double specSE = std::sqrt(fresnel*(1-fresnel)/(batches*samples));
        std::printf("Half-space IOR %.1f extinction %.0f R %.8f SE %.8f spec %.8f "
                    "SSS %.8f leak %.8g ref %.8f\n",test.ior,test.extinction,mean,
                    se,spec,sss,leak,test.reference);
        ok &= se>0 && std::abs(mean-test.reference)<=5*se &&
              std::abs(spec-fresnel)<=5*specSE && std::abs(mean-spec-sss)<1.e-8 &&
              leak>=0 && leak<1.e-6;
    }
    return ok;
}

bool checkSubsurfaceReflectance(const EnvironmentLighting& env)
{
    const auto limits = waltzkin::vanDeHulstAlbedo({0,1,.72f});
    if (limits.x != 0 || limits.y != 1 || std::abs(limits.z-.979625f)>1.e-6f) return false;
    const auto explicitMedium = jsonApi::JsonObject::Parse(
        LR"({"baseColor":[1,1,1],"subsurface":{"meanFreePath":1,"albedo":[0,0.5,1]}})");
    const auto direct = readMaterial(explicitMedium,.5).scatteringAlbedo;
    if (direct.x != 0 || direct.y != .5f || direct.z != 1) return false;
    auto cube = furnaceCube();
    if (!cube.mesh) return false;
    const waltzkin::Vec3 n{0,0,1};
    constexpr int count = 131072;
    std::uint32_t rng = 32451;
    for (const auto [eta,roughness] : {std::pair{1.f,.5f},std::pair{1.4f,0.f},std::pair{1.4f,.5f}}) {
        for (float c : {.05f,.18f,.5f,.72f,.8f}) {
            jsonApi::JsonArray rgb;
            for (int k=0;k<3;++k) rgb.Append(jsonApi::JsonValue::CreateNumberValue(c));
            auto def = jsonApi::JsonObject::Parse(LR"({"subsurface":{"meanFreePath":0.015625}})");
            def.SetNamedValue(L"baseColor",rgb);
            def.SetNamedValue(L"ior",jsonApi::JsonValue::CreateNumberValue(eta));
            cube.material = readMaterial(def,roughness);
            const double a = cube.material.scatteringAlbedo.x;
            const double s = std::sqrt(1-a);
            if (std::abs((1-s)*(1-.139*s)/(1+1.17*s)-c)>1.e-6) return false;
            double total=0, squares=0, spec=0, leak=0;
            for (int i=0;i<count;++i) {
                const float u=random01(rng);
                const float phi=2*pi*random01(rng);
                const waltzkin::Vec3 wo{std::sqrt(u)*std::cos(phi),std::sqrt(u)*std::sin(phi),std::sqrt(1-u)};
                spherePath = {};
                const auto l=traceSurface(env,{},n,n,n,wo,cube,false,2,rng,false,true,
                                          MetalScattering::KullaConty,false,allLightingComponents);
                const double energy=l.sum(allLightingComponents).x;
                if (!(energy>=0 && std::isfinite(energy))) return false;
                if (spherePath.exitPosition.z < .99999f) {
                    leak+=energy;
                    continue;
                }
                total+=energy;
                squares+=energy*energy;
                spec+=l.terms[3].x;
            }
            const double mean=total/count;
            const double se=std::sqrt(std::max(0.,squares/count-mean*mean)/count);
            std::printf("SSS eta %.1f rough %.1f C %.2f alpha %.6f front %.6f SE %.6f spec %.6f leak %.6f\n",
                        eta,roughness,c,a,mean,se,spec/count,leak/count);
            if (leak/count>.001 || mean>1+5*se || mean<=spec/count ||
                (eta>1 && (spec==0 || (c==.5f && std::abs(mean-.34)>.015))) ||
                (eta==1 && std::abs(mean-c)>.005+5*se)) return false;
        }
    }
    return true;
}

bool checkExitSlab(const EnvironmentLighting& env)
{
    assetsDirectory=std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets()) return false;
    constexpr int count=262144;
    const waltzkin::Vec3 n{0,0,1};
    for (float h : {.01f,.1f}) {
        auto slab=furnaceCube(false,h);
        if (!slab.mesh) return false;
        for (const auto id : {"skin-10","marble-10","apple-10","potato-10"}) {
            int index=materialIndex(std::string("subsurface.")+id);
            if (index<0) return false;
            slab.material=materialLibrary[index].value;
            // Same seed per mode. Integrate two rear cones and the rear
            // hemisphere separately, excluding unscattered transmission.
            constexpr ExitTest modes[]={ExitTest::Physical,ExitTest::DiffuseOnTransmission,
                                        ExitTest::Diffuse,ExitTest::DiffuseMultiple};
            constexpr int codes[]={0,7,5,9};
            constexpr int stride=int(std::size(modes));
            using Sample=std::array<waltzkin::Vec3,3*stride>;
            std::vector<Sample> samples(count);
            renderPixelRanges(count,[&](size_t begin,size_t end) {
                rgbWalk::Scope shared(true);
                for (auto i=begin;i<end;++i) for (int m=0;m<stride;++m) {
                    setTestExit(modes[m]);
                    std::uint32_t rng=0x9e3779b9u*unsigned(i+1);
                    spherePath={};
                    auto s=traceSurface(env,{},{0,0,h},n,n,n,slab,false,2,rng,false,true,
                                        MetalScattering::KullaConty,false,subsurfaceComponent);
                    const auto c=s.terms[subsurfaceTerm];
                    if (spherePath.exit.z<0) samples[i][m]=c;
                    if (spherePath.exit.z<-.8660254f) samples[i][stride+m]=c;
                    if (.8660254f*spherePath.exit.x-.5f*spherePath.exit.z>.8660254f)
                        samples[i][2*stride+m]=c;
                }
                setTestExit(ExitTest::Physical);
                return true;
            });
            for (int k : {0,stride,2*stride}) for (int m=1;m<stride;++m) for (int j=0;j<3;++j) {
                auto channel=[j](waltzkin::Vec3 c){return double(j==0 ? c.x : j==1 ? c.y : c.z);};
                double a=0,b=0,sq=0;
                for (const auto& s:samples) {
                    const double x=channel(s[k]),y=channel(s[k+m]);
                    a+=x; b+=y; sq+=(x-y)*(x-y);
                }
                a/=count; b/=count;
                const double se=std::sqrt(std::max(0.,sq/count-(a-b)*(a-b))/(count-1));
                if (!(a>0 && b>0 && std::isfinite(a+b+se))) return false;
                printf("SLAB %s %.2f %s %d %d %.8g %.8g %.8g\n",id,2*h,
                       k==0?"rear":k==stride?"axial":"oblique",codes[m],j,a,b,se);
            }
            fflush(stdout);
        }
    }
    return true;
}

#include "brushed_furnace.h"
#include "paint_furnace.h"
#include "coat_furnace.h"

bool checkAbsorption(const EnvironmentLighting& env)
{
    if (!loadFurnaceMaterials()) return false;
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || model->spheres->size() != 12) return false;
    if (model->preset().id != "standard" || !selectPreset(*model, "metal") || !selectPreset(*model, "glass") ||
        !selectPreset(*model, "colored_glass")) return false;
    // Linear transmittance at one scene unit, in preset column order.
    constexpr double colors[4][3] = {
        {0.22,0.86,0.42}, {0.95,0.52,0.12}, {0.15,0.44,0.92}, {0.90,0.14,0.09}
    };
    std::uint32_t sequence = 821;
    constexpr int samplesPerAngle = 32768;
    for (int row = 0; row < 3; ++row) {
        const auto& spheres = *model->spheres;
        Sphere clear = spheres[4*row];
        clear.center = {};
        clear.material.absorption = {};
        int escaped = 0, reflected = 0;
        double maxError = 0, maxSpread = 0;
        double oblique[4][3]{};
        for (int i = 0; i < 2*samplesPerAngle; ++i) {
            const auto seed = randomBits(sequence);
            const float c = i%2 ? 1.f : 0.6f;
            auto evaluate = [&](const Sphere& sphere) {
                auto state = seed;
                Lighting result{};
                traceDielectric(env, {}, {0,0,sphere.radius}, {0,0,1},
                                {std::sqrt(1-c*c),0,c}, sphere, 1, state,
                                false,false,waltzkin::MetalScattering::KullaConty,allLightingComponents,result);
                return result.terms[transmissionTerm];
            };
            const auto white = evaluate(clear);
            if (!std::isfinite(white.x) || white.x < 0 || white.x != white.y || white.x != white.z)
                return false;
            if (white.x == 0) continue;
            ++escaped;
            double lo = 1e30, hi = 0;
            double ratios[4][3]{};
            for (int col = 0; col < 4; ++col) {
                Sphere sphere = spheres[4*row+col];
                sphere.center = {};
                const auto rgb = evaluate(sphere);
                const double values[]{rgb.x, rgb.y, rgb.z};
                for (int k = 0; k < 3; ++k) {
                    const double t = values[k]/white.x;
                    if (!(t >= 0 && t <= 1)) return false;
                    ratios[col][k] = t;
                    if (row == 0 && c < 1) oblique[col][k] += values[k];
                    // Ignore underflow when inverting very dark channels.
                    if (t < 1e-20) continue;
                    const double length = std::log(t)/std::log(colors[col][k]);
                    lo = std::min(lo,length);
                    hi = std::max(hi,length);
                }
            }
            if (!(hi > 0 && lo <= hi)) return false;
            maxSpread = std::max(maxSpread, hi-lo);
            if (row == 0) {
                // Infer the discrete chord count without replaying random choices.
                const double chord = 2 * clear.radius * std::sqrt(1-(1-double(c)*c)/2.25);
                const double chords = std::round(hi/chord);
                if (chords < 1) return false;
                if (chords > 1) ++reflected;
                for (int col = 0; col < 4; ++col)
                    for (int k = 0; k < 3; ++k)
                        maxError = std::max(maxError,
                            std::abs(ratios[col][k]-std::pow(colors[col][k],chords*chord)));
            }
        }
        std::printf("Colored Glass rough %.2f escaped %d distance spread %.8g\n",
                    clear.material.roughness, escaped, maxSpread);
        if (row == 0) {
            // Sum the infinite series of internally reflected paths under white light.
            constexpr double c = 0.6, n = 1.5;
            const double ct = std::sqrt(1-(1-c*c)/(n*n));
            const double rs = (c-n*ct)/(c+n*ct), rp = (n*c-ct)/(n*c+ct);
            const double f = (rs*rs+rp*rp)/2;
            double meanError = 0;
            for (int col = 0; col < 4; ++col) {
                for (int k = 0; k < 3; ++k) {
                    const double t = std::pow(colors[col][k],2*clear.radius*ct);
                    const double expected = (1-f)*(1-f)*t/(1-f*t);
                    meanError = std::max(meanError, std::abs(oblique[col][k]/samplesPerAngle-expected));
                }
            }
            std::printf("Smooth internal reflections %d max error %.8g oblique mean error %.8g\n",
                        reflected, maxError, meanError);
            if (meanError > 0.005) return false;
        }
        if (escaped < 1000 || (!row && !reflected) || maxError > 1e-6 || maxSpread > 1e-4)
            return false;
    }
    return true;
}

bool checkReciprocity(float ior, float rough)
{
    TransmissionCounts air, glass;
    const float alpha = rough * rough;
    if (!measureBoundary(ior, alpha, 123456789u, air) ||
        !measureBoundary(1/ior, alpha, 39748261u, glass)) {
        std::printf("Invalid boundary sample: IOR %.3f rough %.2f\n", ior, rough);
        return false;
    }
    const double scale = double(ior)*ior;
    auto compare = [&](int forward, int reverse, int in, int out) {
        const double p = double(forward)/trials, q = double(reverse)/trials;
        const double se = std::sqrt((p*(1-p) + scale*scale*q*(1-q))/trials);
        // Six standard errors plus a small allowance for sparsely populated bins.
        if (std::abs(p-scale*q) <= 6*se + 6*scale/trials) return true;
        std::printf("Reciprocity failed: bands %d -> %d, air %.7f scaled glass %.7f SE %.7f\n",
                    in, out, p, scale*q, se);
        return false;
    };
    std::printf("IOR %.3f rough %.2f air %.6f scaled glass %.6f\n",
                ior, rough, double(air.total)/trials, scale*glass.total/trials);
    bool pass = compare(air.total, glass.total, -1, -1);
    for (int i = 0; i < bands; ++i)
        for (int j = 0; j < bands; ++j)
            pass &= compare(air.pairs[i][j], glass.pairs[j][i], i, j);
    return pass;
}

#include "subsurface/subsurface_commands.h"
}

int main(int argc, char** argv)
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (argc == 2 && std::strcmp(argv[1],"--brushed") == 0) return brushed::check() ? 0 : 1;
    if (argc == 2 && std::strcmp(argv[1],"--paint") == 0) return paint::check() ? 0 : 1;
    if (argc == 2 && std::strcmp(argv[1],"--coat") == 0) return clearCoat::check() ? 0 : 1;
    if (argc>1) return runSubsurfaceTest(argc,argv);
    EnvironmentLighting env{};
    if (!loadUniformSky(env)) return 2;
    if (!checkAbsorption(env)) {
        std::puts("Colored Glass absorption failed");
        return 1;
    }
    if (!checkSubsurface(env) || !checkSubsurfaceReflectance(env)) {
        std::puts("Subsurface failed");
        return 1;
    }
    if (!checkThinSheet(env) || !checkRoughSheet(env) || !checkTintedSheet(env)) {
        std::puts("Thin Glass failed");
        return 1;
    }
    std::uint32_t rng = 42;
    bool pass = true;
    for (float ior : {1.5f, 2.417f}) {
        const float f0 = (ior-1)/(ior+1);
        pass &= std::abs(waltzkin::dielectricFresnelValue(1,ior) - f0*f0) < 1e-6f;
        pass &= waltzkin::dielectricFresnelValue(0.5f,1/ior) == 1;
        for (float rough : {0.f,0.25f,0.5f,0.9f})
            pass &= checkReciprocity(ior, rough);
    }
    for (float ior : {1.333f,1.458f,1.49f,2.417f}) {
        for (float rough : {0.f,0.25f,0.5f}) {
            Sphere s{{},0.72f,{}};
            s.material.transmission = 1;
            s.material.ior = ior;
            s.material.roughness = rough;
            double sum = 0, energySquares = 0, diff = 0, squares = 0;
            constexpr int count = 262144;
            for (int i=0; i<count; ++i) {
                const float c = std::sqrt(1-random01(rng));
                const waltzkin::Vec3 view{std::sqrt(1-c*c),0,c};
                Lighting color{};
                traceDielectric(env,{}, {0,0,s.radius},{0,0,1},view,s,1,rng,
                                false,false,waltzkin::MetalScattering::KullaConty,allLightingComponents,color);
                const double energy = color.terms[3].x + color.terms[transmissionTerm].x;
                sum += energy;
                energySquares += energy*energy;
                if (!rough) continue;
                // Integrate the exit-light estimator over the exterior hemisphere
                // and compare against the same walk's actual escape event.
                const float z = random01(rng), phi = 2*pi*random01(rng);
                const float r = std::sqrt(1-z*z);
                DielectricLightSample light{{r*std::cos(phi),r*std::sin(phi),-z}};
                const auto hit = sampleDielectricBoundary({0,0,1},view,rough*rough,1/ior,rng,&light);
                const double error = 2*pi*light.escapeDensity - (hit && hit->transmitted);
                diff += error;
                squares += error*error;
            }
            const double se = std::sqrt((squares-diff*diff/count)/(count*(count-1.0)));
            const double energySE = std::sqrt((energySquares-sum*sum/count)/(count*(count-1.0)));
            std::printf("IOR %.3f rough %.2f furnace %.6f SE %.6f exit delta %.6f SE %.6f\n",
                        ior,rough,sum/count,energySE,diff/count,se);
            pass &= std::isfinite(energySE) && std::isfinite(se) &&
                    std::abs(sum/count-1)<5*energySE+0.001 && std::abs(diff/count)<5*se+0.001;
        }
    }
    return pass ? 0 : 1;
}
