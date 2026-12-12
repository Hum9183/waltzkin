#include "../src/brdf.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace waltzkin;

int main()
{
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
                const double value = evaluateSpecularBrdf(m,{0,0,1},wi,wo,rng()).x*wi.z/pdf;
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
