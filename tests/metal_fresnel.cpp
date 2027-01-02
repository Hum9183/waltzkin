#include "../src/indirect_lighting.h"
#include <complex>
#include <cstdio>
#include <utility>

namespace shader {
using float3 = waltzkin::Vec3;
using std::clamp;
using std::sqrt;
#include "../src/brdf.hlsli"
}

struct Channel {
    float f0, n, k;
    float exact(float c) const { return shader::conductorFresnel(c,n,k); }
    float schlick(float c) const { return f0 + (1-f0)*shader::schlickGrazing(c); }
    double reference(double c) const {
        const std::complex<double> eta(n,k);
        const auto t = std::sqrt(eta*eta - (1-c*c));
        return 0.5*(std::norm((c-t)/(c+t)) + std::norm((eta*eta*c-t)/(eta*eta*c+t)));
    }
};

// Cross-check the peak texel with a denser, visible-normal sequence.
static double visibleDelta(const Channel& channel, float nv, float roughness)
{
    constexpr unsigned count = 131072;
    const float alpha = roughness*roughness, a2 = alpha*alpha;
    const float gv = std::sqrt(a2+(1-a2)*nv*nv);
    const waltzkin::Vec3 v{std::sqrt(1-nv*nv),0,nv};
    double sum = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto h = waltzkin::sampleVisibleGgx(v,alpha,(i+0.5f)/count,
                                                  2*indirect::pi*indirect::radicalInverse(i));
        const float vh = std::clamp(v.x*h.x+nv*h.z,0.f,1.f);
        const float nl = 2*vh*h.z-nv;
        if (nl <= 0) continue;
        const float weight = 2*nl*shader::smithVisibility(nl,nv,a2)*(nv+gv);
        sum += (channel.exact(vh)-channel.schlick(vh))*weight;
    }
    return sum/count;
}

// Reuse the Split-Sum quadrature at texel centers. Keep the environment and
// multiscatter term out of the comparison and check against the production LUT.
static bool checkLut(const Channel& channel, const std::vector<float>& lut)
{
    constexpr int size = indirect::lutSize;
    constexpr unsigned count = 256;
    for (int y : {6,31,32,57}) {
        const float r = (y+0.5f)/size, a2 = r*r*r*r;
        double peak = 0;
        float at = 0;
        for (int x = 0; x < size; ++x) {
            const float nv = (x+0.5f)/size, vx = std::sqrt(1-nv*nv);
            double exact = 0, schlick = 0;
            for (unsigned i = 0; i < count; ++i) {
                const float u = (i+0.5f)/count;
                const float nh = std::sqrt((1-u)/(1+(a2-1)*u));
                const float hx = std::sqrt(1-nh*nh)*std::cos(2*indirect::pi*indirect::radicalInverse(i));
                const float vh = vx*hx + nv*nh, nl = 2*vh*nh - nv;
                if (vh <= 0 || nl <= 0) continue;
                const float weight = 4*nl*vh*shader::smithVisibility(nl,nv,a2)/(nh*count);
                exact += channel.exact(vh)*weight;
                schlick += channel.schlick(vh)*weight;
            }
            const float* ab = &lut[4*(y*size+x)];
            if (!(std::abs(schlick-(channel.f0*ab[0]+ab[1])) < 1e-5)) return false;
            if (std::abs(exact-schlick) > std::abs(peak)) {
                peak = exact-schlick;
                at = nv;
            }
        }
        const double reference = visibleDelta(channel,at,r);
        if (!std::isfinite(reference)) return false;
        std::printf(" r=%.4f:%+.6f@%.4f(v=%+.6f)", r, peak, at, reference);
    }
    return true;
}

// Compare the runtime C++ projection with the same white-edge materials as
// metal_fresnel_basis.py. The sampled maximum includes the grazing endpoints.
static bool checkBelcour(Channel channel)
{
    const auto w = belcour::coefficients(channel.f0, channel.n, channel.k);
    const auto response = [&](waltzkin::Vec3 b) {
        return channel.f0 + w.x*b.x + w.y*b.y + w.z*b.z;
    };
    double peak = 0, mean = 0;
    for (int i = 0; i <= 9000; ++i) {
        const float c = i == 9000 ? 0.f : float(std::cos(i*std::acos(-1.)/18000));
        const double delta = std::abs(response(belcour::sample(c))-channel.reference(c));
        if (!std::isfinite(delta)) return false;
        peak = std::max(peak,delta);
    }
    for (int i = 0; i < 4096; ++i) {
        const double c = (i+0.5)/4096;
        mean += 2*c*channel.reference(c)/4096;
    }
    std::printf(" Belcour=%.6f",peak);
    return peak < 0.010 && std::abs(mean-response(belcour::average())) < 0.005;
}

int main()
{
    const auto lut = indirect::integrateBrdf();
    // Built-in Metal plus the separate Standard chrome.
    for (const auto& material : std::vector<std::pair<const char*,waltzkin::Vec3>>{
        {"Gold",{0.962585375f,0.78691576f,0.408220334f}},
        {"Silver",{0.990565944f,0.982836296f,0.980346996f}},
        {"Copper",{0.943329674f,0.619450163f,0.539170892f}},
        {"Chromium",{0.556730276f,0.554642121f,0.555099410f}},
        {"Chrome",{0.95f,0.95f,0.95f}}}) {
        const auto f = material.second;
        const auto ior = waltzkin::conductorIorFromColors(f);
        const auto n = ior.n, k = ior.k;
        int index = 0;
        for (Channel channel : {Channel{f.x,n.x,k.x},Channel{f.y,n.y,k.y},Channel{f.z,n.z,k.z}}) {
            float peak = 0;
            int at = 0;
            double maxError = 0;
            std::printf("%s %c",material.first,"RGB"[index++]);
            for (int i = 0; i <= 9000; ++i) {
                const float c = i == 9000 ? 0.f : float(std::cos(i*std::acos(-1.)/18000));
                const float delta = channel.exact(c)-channel.schlick(c);
                const double error = std::abs(channel.exact(c)-channel.reference(c));
                if (!(error < 0.0001 && std::isfinite(delta))) return 1;
                maxError = std::max(maxError,error);
                if (std::abs(delta) > std::abs(peak)) { peak = delta; at = i; }
                if (i == 6000 || i == 7500) std::printf(" %d:%.6f/%.6f",i/100,channel.exact(c),channel.schlick(c));
                if ((i == 0 || i == 9000) && std::abs(delta) > 1e-5f) return 1;
            }
            std::printf(" peak=%+.6f@%.2f ref=%.2g",peak,at/100.,maxError);
            if (!checkBelcour(channel) || !checkLut(channel,lut)) return 1;
            std::puts("");
        }
    }
}
