#include "../src/brdf.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace waltzkin;

static bool checkMetalFresnel()
{
    Material m;
    m.metallic = 1;
    m.baseColor = {0.556730276f, 0.554642121f, 0.555099410f};
    m.conductor = conductorIorFromColors(m.baseColor);
    auto& ior = *m.conductor;
    const auto response = [&](float c) {
        const auto f = fresnelComponents(m, c);
        return f.normal.x + f.grazing.x;
    };
    const float exact = response(0.4f);
    const float average = ior.averageFresnel.x;
    setMetalFresnel(ior, MetalFresnel::Approximate);
    const float approx = response(0.4f);
    if (std::abs(response(1) - m.baseColor.x) > 1e-5f || response(0) != 1 ||
        !(approx > 0.66f && approx < 0.68f && exact > 0.73f && exact < 0.75f) ||
        !(ior.averageFresnel.x < average)) return false;
    setMetalFresnel(ior, MetalFresnel::Exact);
    return response(0.4f) == exact && ior.averageFresnel.x == average;
}

static bool checkComparisonFit()
{
    Material m;
    m.baseColor = {0.95f, 0.5f, 1.f};
    m.roughness = 0.9f;
    m.conductor = conductorIorFromColors(m.baseColor);
    const Vec3 n{0,0,1};
    for (float metallic : {0.f, 0.5f, 1.f}) {
        m.metallic = metallic;
        const auto single = evaluateSpecularBrdf(m,n,n,n);
        setGgxEnergyTable({0.42f,0,0,0.5f},1);
        const auto fit = evaluateSpecularBrdf(m,n,n,n,MetalScattering::Approximate);
        setGgxEnergyTable({},0);
        // Reference compensation at E = 0.42, including the perfect-reflector limit.
        if (!(std::abs(fit.x-single.x-metallic*0.15354219f) < 1e-6f &&
              std::abs(fit.y-single.y-metallic*0.03225054f) < 1e-6f &&
              std::abs(fit.z-single.z-metallic*0.18461973f) < 1e-6f)) return false;
    }
    return true;
}

int main()
{
    if (!checkMetalFresnel() || !checkComparisonFit()) return 1;
    constexpr float pi = 3.14159265f;
    constexpr int count = 1048576;
    std::mt19937 rng(42);
    auto uniform = [&] { return ((rng() >> 9) + 0.5f) * 0x1p-23f; };
    Material m;
    m.metallic = 1;
    m.baseColor = {1,1,1};
    m.conductor = ConductorIor{{0,0,0}, {1,1,1}, {1,1,1}};
    bool ok = true;
    for (float roughness : {0.1f, 0.5f, 0.9f, 1.f}) {
        m.roughness = roughness;
        const float a = roughness * roughness, a2 = a*a;
        for (float c : {1.f, 0.25f}) {
            const Vec3 wo{std::sqrt(1-c*c),0,c};
            double sum = 0, squares = 0;
            for (int i = 0; i < count; ++i) {
                // Mix VNDF reflection and cosine sampling to cover both lobes.
                const float u = uniform(), phi = 2*pi*uniform();
                Vec3 wi;
                if (uniform() < 0.5f) {
                    const Vec3 h = sampleVisibleGgx(wo,a,u,phi);
                    const float k = 2*(wo.x*h.x+c*h.z);
                    wi = {k*h.x-wo.x,k*h.y,k*h.z-c};
                } else {
                    wi = {std::sqrt(u)*std::cos(phi),std::sqrt(u)*std::sin(phi),std::sqrt(1-u)};
                }
                if (wi.z <= 0) continue;
                const Vec3 h{wi.x+wo.x,wi.y,wi.z+c};
                const float nh = h.z*(1.f/std::sqrt(h.x*h.x+h.y*h.y+h.z*h.z));
                const float pdf = 0.5f*(wi.z/pi + ggxDistributionValue(nh,a2) /
                                        (2*(c+std::sqrt(a2+(1-a2)*c*c))));
                const double value = evaluateSpecularBrdf(m,{0,0,1},wi,wo,MetalScattering::Smith,rng()).x*wi.z/pdf;
                sum += value;
                squares += value*value;
            }
            const double mean = sum/count;
            const double se = std::sqrt((squares/count-mean*mean)/(count-1));
            std::printf("roughness %.2f NoV %.2f energy %.6f SE %.6f\n",roughness,c,mean,se);
            ok &= se < 0.005 && std::abs(mean-1) < 5*se+0.002;
        }
    }
    return ok ? 0 : 1;
}
