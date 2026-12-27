#define WALTZKIN_SSS_EXIT_TEST
// Exercise the actual CPU sphere integrator without starting the desktop UI.
#define WALTZKIN_COMPARE_SPHERES
#include "../src/main.cpp"
#include <random>
#include <queue>

namespace {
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

Sphere furnaceCube(bool dent = false, float halfDepth=1)
{
    // The center of the top face approximates a half-space. Record leakage separately.
    const auto path = std::filesystem::temp_directory_path() /
        ("waltzkin-sss-" + std::to_string(GetCurrentProcessId()) + ".obj");
    {
        std::ofstream file(path);
        for (float z : {-halfDepth,halfDepth})
            file << "v -1 -1 " << z << "\nv 1 -1 " << z << "\nv 1 1 " << z << "\nv -1 1 " << z << "\n";
        file << "f 4 3 2 1\nf 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\n";
        if (dent)
            file << "v 0 0 -0.4\nf 5 6 9\nf 6 7 9\nf 7 8 9\nf 8 5 9\n";
        else file << "f 5 6 7 8\n";
    }
    Sphere cube{{},std::sqrt(2.f+halfDepth*halfDepth),{}};
    cube.mesh = waltzkin::Mesh::load(path,{},cube.radius);
    std::filesystem::remove(path);
    return cube;
}

#include "subsurface_lut.h"
#include "subsurface_high.h"
#include "subsurface_roulette.h"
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

#include "subsurface_cap_audit.h"
#include "subsurface_cap_flights.h"
#include "subsurface_images.h"
#include "subsurface_integral.h"
#include "subsurface_angles.h"
#include "subsurface_plane.h"
#include "subsurface_triangle.h"
#include "subsurface_faces.h"
#include "subsurface_fold.h"
#include "subsurface_slope.h"
#include "subsurface_dragon.h"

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

bool checkRgbWalk(const EnvironmentLighting& env)
{
    for (bool mesh : {false,true}) for (bool absorbing : {false,true}) {
        Sphere s=mesh ? furnaceCube() : Sphere{{},1,{}};
        if (mesh && !s.mesh) return false;
        auto& m=s.material;
        m.ior=absorbing ? 1.3f : 1.f;
        m.roughness=.5f;
        m.meanFreePath=absorbing ? waltzkin::Vec3{.129533679f,.095238095f,.067114094f}
                                 : waltzkin::Vec3{2,1,.5f};
        m.scatteringAlbedo=absorbing ? waltzkin::Vec3{.958549223f,.838095238f,.677852349f}
                                     : waltzkin::Vec3{1,1,1};
        constexpr int batches=64, samples=4096;
        double rows[batches][2][6]{};
        lut::parallel(batches,[&](int b){
            std::mt19937 seeds(9821+b);
            const waltzkin::Vec3 n{0,0,1};
            for (int k=0;k<samples;++k) {
                const auto seed=seeds();
                for (int mode=0;mode<2;++mode) {
                    rgbWalk::enabled=mode!=0;
                    std::uint32_t rng=seed;
                    const auto l=traceSurface(env,{},n,n,n,n,s,false,2,rng,false,true,
                                              MetalScattering::KullaConty);
                    const auto total=l.sum(allLightingComponents), straight=l.terms[transmissionTerm];
                    int ch=0;
                    for (float value:{total.x,total.y,total.z,straight.x,straight.y,straight.z})
                        rows[b][mode][ch++]+=double(value)/samples;
                }
            }
            rgbWalk::enabled=false;
        });
        for (int ch=0;ch<(absorbing?3:6);++ch) {
            const double reference=ch<3 ? 1. : std::exp(-double(1<<(ch-3)));
            double base=0,shared=0,mean=0,sq=0;
            for (const auto& row:rows) {
                base+=row[0][ch]/batches;
                shared+=row[1][ch]/batches;
                const double delta=row[1][ch]-(absorbing ? row[0][ch] : reference);
                mean+=delta/batches;
                sq+=delta*delta/batches;
            }
            const double se=std::sqrt(std::max(0.,sq-mean*mean)/(batches-1));
            printf("mesh %d skin %d ch %d base %.6f shared %.6f error %+.6f SE %.6f\n",
                   mesh,absorbing,ch,base,shared,mean,se);
            if (!std::isfinite(shared) || std::abs(mean)>5*se+1.e-5) return false;
        }
    }
    return true;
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
            // Same seed per triplet. Integrate two rear cones and the rear
            // hemisphere separately, excluding unscattered transmission.
            using Sample=std::array<waltzkin::Vec3,9>;
            std::vector<Sample> samples(count);
            renderPixelRanges(count,[&](size_t begin,size_t end) {
                rgbWalk::Scope shared(true);
                constexpr ExitTest modes[]={ExitTest::Physical,ExitTest::DiffuseOnTransmission,ExitTest::Diffuse};
                for (auto i=begin;i<end;++i) for (int m=0;m<3;++m) {
                    exitTest=modes[m];
                    std::uint32_t rng=0x9e3779b9u*unsigned(i+1);
                    spherePath={};
                    auto s=traceSurface(env,{},{0,0,h},n,n,n,slab,false,2,rng,false,true,
                                        MetalScattering::KullaConty,false,subsurfaceComponent);
                    const auto c=s.terms[subsurfaceTerm];
                    if (spherePath.exit.z<0) samples[i][m]=c;
                    if (spherePath.exit.z<-.8660254f) samples[i][3+m]=c;
                    if (.8660254f*spherePath.exit.x-.5f*spherePath.exit.z>.8660254f)
                        samples[i][6+m]=c;
                }
                exitTest=ExitTest::Physical;
                return true;
            });
            for (int k : {0,3,6}) for (int m : {1,2}) for (int j=0;j<3;++j) {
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
                       k==0?"rear":k==3?"axial":"oblique",m==1?7:5,j,a,b,se);
            }
            fflush(stdout);
        }
    }
    return true;
}

bool checkWalkFurnace(const EnvironmentLighting& env, ExitTest test=ExitTest::Physical)
{
    const bool compareExit=test!=ExitTest::Physical;
    rgbWalk::Scope shared(true);
    Sphere s{{},1,{}};
    auto& m=s.material;
    m.ior=1.3f;
    m.roughness=.1f;
    m.meanFreePath={.129533679f,.095238095f,.067114094f};
    m.scatteringAlbedo={.958549223f,.838095238f,.677852349f};
    const waltzkin::Vec3 n{0,0,1};
    constexpr int furnaceSamples=131072;
    bool ok=true;
    for (float z:{1.f,.25f}) {
        double sum[2][3]{},squares[2][3]{};
        for (int mode=0;mode<2;++mode) {
            dwivedi::enabled=!compareExit && mode!=0;
            exitTest=mode ? test : ExitTest::Physical;
            std::uint32_t rng=817109u+mode;
            for (int i=0;i<furnaceSamples;++i) {
                const auto sample=traceSurface(env,{},n,n,n,{std::sqrt(1-z*z),0,z},s,false,2,
                    rng,false,true,MetalScattering::KullaConty,false,subsurfaceComponent);
                const auto v=sample.terms[subsurfaceTerm];
                int j=0;
                for (double x:{v.x,v.y,v.z}) {
                    sum[mode][j]+=x;
                    squares[mode][j++]+=x*x;
                }
            }
        }
        for (int j=0;j<3;++j) {
            const double a=sum[0][j]/furnaceSamples,b=sum[1][j]/furnaceSamples;
            const double se=std::sqrt(((squares[0][j]+squares[1][j])/furnaceSamples-a*a-b*b)/(furnaceSamples-1));
            printf("FURNACE %.2f %d %.9g %.9g %.9g\n",z,j,a,b,se);
            ok=ok && a>0 && b>0 && (test==ExitTest::Diffuse ? (a<=1 && b<=1) : std::abs(a-b)<=5*se);
        }
    }
    dwivedi::enabled=false;
    exitTest=ExitTest::Physical;
    return ok;
}

bool checkSubsurface(const EnvironmentLighting& env)
{
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || !selectPreset(*model,"subsurface")) return false;
    for (const auto& obj : *model->spheres)
        if (!(obj.material.meanFreePath.x > 0) || obj.material.thinWalled) return false;

    Sphere s{{},1,{}};
    auto& m = s.material;
    m.meanFreePath = {1,1,1};
    m.ior = 1;
    m.scatteringAlbedo = {1,1,1};
    const waltzkin::Vec3 n{0,0,1};
    std::uint32_t rng = 1618;
    const auto eval = [&](unsigned active) {
        return traceSurface(env,{},n,n,n,n,s,false,2,rng,false,true,
                            MetalScattering::KullaConty,false,active);
    };
    constexpr int count = 131072;
    double straight = 0, scattered = 0, isolated = 0;
    int displaced = 0;
    for (int i=0; i<count; ++i) {
        const auto l = eval(allLightingComponents);
        straight += l.terms[transmissionTerm].x;
        scattered += l.terms[subsurfaceTerm].x;
        if (std::abs(l.sum(allLightingComponents).x-1) > 1.e-5f) return false;
        const auto only = eval(subsurfaceComponent);
        isolated += only.terms[subsurfaceTerm].x;
        if (only.terms[transmissionTerm].x != 0) return false;

        auto p=n;
        waltzkin::Vec3 inward{0,0,-1}, wi=inward, w{1,1,1};
        unsigned term = transmissionTerm;
        waltzkin::Vec3 unused{};
        snee::Segment segment{};
        if (!walkSubsurface(s,m.meanFreePath.x,p,inward,wi,w,term,allLightingComponents,rng,
                            0,1,env.direct,{},unused,segment,nullptr) ||
            std::abs(dot(p,p)-1) > 1.e-5f || dot(inward,wi) >= 0) return false;
        if (term == subsurfaceTerm && p.x*p.x+p.y*p.y > .01f) ++displaced;
    }
    const double expected = std::exp(-2.);
    std::printf("SSS straight %.6f scattered %.6f isolated %.6f displaced %.6f\n",
                straight/count,scattered/count,isolated/count,double(displaced)/count);
    if (!(std::abs(straight/count-expected)<.005 && std::abs(scattered/count+expected-1)<.005 &&
          std::abs(isolated/count+expected-1)<.005 && displaced > count/2)) return false;

    m.scatteringAlbedo = {1,.5f,0};
    double green = 0;
    for (int i=0; i<count; ++i) {
        const auto rgb = eval(allLightingComponents).terms[subsurfaceTerm];
        if (!(rgb.x >= rgb.y && rgb.z == 0)) return false;
        green += rgb.y;
    }
    if (!(green>0 && green<scattered)) return false;
    m = readMaterial(jsonApi::JsonObject::Parse(
        LR"({"baseColor":[1,1,1],"ior":1,"subsurface":{"meanFreePath":[2,1,0.5]}})"),.5);
    double rgbStraight[3]{};
    for (int i=0;i<count;++i) {
        const auto l = eval(allLightingComponents);
        const auto v = l.terms[transmissionTerm];
        const auto total = l.sum(allLightingComponents);
        for (float e : {total.x,total.y,total.z}) if (!(std::abs(e-1)<1.e-5f)) return false;
        rgbStraight[0]+=v.x;
        rgbStraight[1]+=v.y;
        rgbStraight[2]+=v.z;
    }
    std::printf("SSS RGB straight %.6f %.6f %.6f\n",rgbStraight[0]/count,rgbStraight[1]/count,rgbStraight[2]/count);
    for (int i=0;i<3;++i)
        if (std::abs(rgbStraight[i]/count-std::exp(-double(1<<i)))>.005) return false;
    m.ior = 1.4f;
    m.scatteringAlbedo = {1,1,1};
    m.meanFreePath = {.25f,.25f,.25f};
    double sum = 0, squares = 0;
    for (int i=0; i<count; ++i) {
        const double energy = eval(allLightingComponents).sum(allLightingComponents).x;
        sum += energy;
        squares += energy*energy;
    }
    const double mean = sum/count, se = std::sqrt(std::max(0.,squares/count-mean*mean)/count);
    std::printf("SSS rough furnace %.6f SE %.6f\n",mean,se);
    return std::abs(mean-1)<.001+5*se && std::abs(mean-1)<.01;
}

bool checkAbsorption(const EnvironmentLighting& env)
{
    if (!loadMaterials("../assets/builtin/materials/dielectric.json") ||
        !loadMaterials("../assets/builtin/materials/metal.json") ||
        !loadMaterials("../assets/builtin/materials/glass.json") ||
        !loadMaterials("../assets/builtin/materials/subsurface.json")) return false;
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || model->spheres->size() != 12) return false;
    if (model->preset().id != "standard" || model->presets.size() != 5 ||
        !selectPreset(*model, "metal") || !selectPreset(*model, "glass") ||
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
}

int main(int argc, char** argv)
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (argc==3 && std::string(argv[1])=="--sss-dragon-sweep") return dragonSearch::check(argv[2],dragonSearch::Mode::Sweep) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-sharp") return dragonSearch::check(argv[2],dragonSearch::Mode::Sharp) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-outliers") return dragonSearch::check(argv[2],dragonSearch::Mode::Outliers) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-mixture") return dragonSearch::check(argv[2],dragonSearch::Mode::Mixture) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-far") return dragonSearch::check(argv[2],dragonSearch::Mode::Far) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-replay") return dragonSearch::check(argv[2],dragonSearch::Mode::Replay) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-pixels-repeat") return dragonSearch::check(argv[2],dragonSearch::Mode::PixelsRepeat) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-pixels") return dragonSearch::check(argv[2],dragonSearch::Mode::Pixels) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-random") return dragonSearch::check(argv[2],dragonSearch::Mode::Random) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-coverage-peak") return dragonSearch::check(argv[2],dragonSearch::Mode::CoveragePeak) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-coverage") return dragonSearch::check(argv[2],dragonSearch::Mode::Coverage) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-peak") return dragonSearch::check(argv[2],dragonSearch::Mode::Peak) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-mass") return dragonSearch::check(argv[2],dragonSearch::Mode::Mass) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-split") return dragonSearch::check(argv[2],dragonSearch::Mode::Split) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-mis") return dragonSearch::check(argv[2],dragonSearch::Mode::Mis) ? 0 : 1;
    if (argc==3 && std::string(argv[1])=="--sss-dragon-search") return dragonSearch::check(argv[2]) ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-inside") return slopeTest::check(true) ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-slope") return slopeTest::check() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-fold") return foldTest::check() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-faces") return faceTest::check() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-triangle") return triangleTest::check() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-plane") return plane::check() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-angles") return integral::angles() ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-integral") return integral::check() ? 0 : 1;
    const std::string command=argc>1 ? argv[1] : "";
    if (command=="--sss-exit-slab" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && checkExitSlab(white) ? 0 : 1;
    }
    if (command=="--sss-exit-furnace" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && checkWalkFurnace(white,ExitTest::Diffuse) &&
            checkWalkFurnace(white,ExitTest::DiffuseOnTransmission) ? 0 : 1;
    }
    if (command=="--sss-dwivedi" && argc==2) {
        EnvironmentLighting white{};
        return dwivedi::check() && loadUniformSky(white) && checkWalkFurnace(white) ? 0 : 1;
    }
    if (command=="--sss-dwivedi" && argc==6)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",false,false,false,7) ? 0 : 1;
    const bool seeds=command=="--sss-cap-seeds";
    if ((command=="--sss-cap-long" || command=="--sss-cap-audit" || command=="--sss-cap-check" || seeds) && argc==5)
        return compareSubsurfaceImages(argv[2],64,std::atoi(argv[3]),true,false,false,
            std::strtoul(argv[4],nullptr,10),false,false,false,"dragon",true,false,false,3,true,
            command=="--sss-cap-audit" || seeds,command=="--sss-cap-check",seeds) ? 0 : 1;
    if (command=="--sss-cap-flights" && argc==7 && (std::atoi(argv[6])==256 || std::atoi(argv[6])==128))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",true,false,false,
            std::atoi(argv[6])==256 ? 4 : 5) ? 0 : 1;
    if (command=="--sss-cap-rays" && argc==6)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",true,false,false,3,
            false,false,false,false,true) ? 0 : 1;
    if (command=="--sss-cap" && argc==7) {
        const int profile=std::atoi(argv[3]);
        return profile>=0 && profile<4 && compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),
            true,false,false,std::strtoul(argv[6],nullptr,10),false,false,false,"dragon",true,false,false,profile) ? 0 : 1;
    }
    if (command=="--sss-orders" && argc==7)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),true,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],true,false,true) ? 0 : 1;
    if (command=="--sss-boundary" && argc==7)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),true,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],false,true) ? 0 : 1;
    if (command=="--sss-crop" && argc==9) {
        const int variant=std::atoi(argv[5]), samples=std::atoi(argv[6]);
        if (variant<0 || (variant>3 && variant!=5 && variant!=7) || samples<16 || samples%16) return 1;
        return compareSubsurfaceImages(argv[2],900,std::atoi(argv[7]),true,false,false,
            std::strtoul(argv[8],nullptr,10),false,false,false,argv[3],variant==2 || variant==3,
            false,false,-1,false,false,false,false,false,std::atoi(argv[4]),variant,samples) ? 0 : 1;
    }
    if (command=="--sss-rgb-integral") return integral::checkShared() ? 0 : 1;
    if ((command=="--sss-rgb-snee" && argc==7) || (command=="--sss-rgb" && (argc==7 || (argc==8 && std::string(argv[7])=="sky-only"))))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),argc==7,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],command=="--sss-rgb-snee") ? 0 : 1;
    if (argc==6 && command=="--sss-deep-pilot")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,true,
                                       std::strtoul(argv[5],nullptr,10),false,true,true) ? 0 : 1;
    if ((argc==5 || argc==6) && (command=="--sss-snee" || command=="--sss-rates" || command=="--sss-pilot"))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,true,
                                       argc==6 ? std::strtoul(argv[5],nullptr,10) : 0,
                                       command=="--sss-rates",command=="--sss-pilot") ? 0 : 1;
    if (argc==5 && std::string(argv[1])=="--sss-exit")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,true) ? 0 : 1;
    if ((argc==5 || (argc==6 && std::string(argv[5])=="sky-only")) && std::string(argv[1])=="--sss-images")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),argc==5) ? 0 : 1;
    EnvironmentLighting env{};
    if (!loadUniformSky(env)) return 2;
    if (command=="--sss-rgb-check") return checkRgbWalk(env) ? 0 : 1;
    if (command=="--sss-cap-check") return checkMeshSnee(env,true) ? 0 : 1;
    if (command=="--sss-mesh") return checkMeshSnee(env) ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-roulette") return lut::compareRoulette(env) ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-high") return lut::high::compareHigh(env) ? 0 : 1;
    if (argc==2 && std::string(argv[1])=="--sss-lut") {
        for (unsigned offset : {0u,1000000u,2000000u}) {
            std::printf("Seed offset %u\n",offset);
            if (!lut::compare(env,offset,false)) return 1;
        }
        std::puts("Finite cube");
        return lut::compare(env,0,true) ? 0 : 1;
    }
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
