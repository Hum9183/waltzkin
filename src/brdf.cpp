#include "brdf.h"

#include <algorithm>
#include <cmath>

namespace waltzkin {
Vec3 vanDeHulstAlbedo(Vec3 baseColor)
{
    const auto channel = [](double r) {
        // Solve (1-s)(1-0.139s) = r(1+1.17s) for the smaller root.
        // Rationalize the root and compute 1-s separately for dark colors.
        const double b = 1.139 + 1.17*r;
        const double s = 2*(1-r)/(b + std::sqrt(b*b - 4*.139*(1-r)));
        return static_cast<float>(r*(1+1.17*s)*(1+s)/(1-.139*s));
    };
    return {channel(baseColor.x), channel(baseColor.y), channel(baseColor.z)};
}

namespace {

using float3 = Vec3;
using std::clamp;
using std::sqrt;

std::vector<float> ggxEnergy;
int energySize = 0;
std::vector<float> dielectricAlbedo;
int dielectricAlbedoSize = 0;

float sampleEnergy(const float* table, int size, float cosine, float roughness, int channel)
{
    const float u = clamp(cosine * size - 0.5f, 0.0f, static_cast<float>(size - 1));
    const float v = clamp(roughness * size - 0.5f, 0.0f, static_cast<float>(size - 1));
    const int x = static_cast<int>(u), y = static_cast<int>(v);
    const int right = std::min(x + 1, size - 1), bottom = std::min(y + 1, size - 1);
    const auto index = [channel, size](int column, int row) { return 2 * (row * size + column) + channel; };
    const auto lerp = [](float a, float b, float weight) { return a + (b-a)*weight; };
    return lerp(lerp(table[index(x, y)], table[index(right, y)], u-x),
                lerp(table[index(x, bottom)], table[index(right, bottom)], u-x), v-y);
}

float dot(float3 a, float3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

#include "brdf.hlsli"

} // namespace

Vec3 sampleVisibleGgx(Vec3 view, float alpha, float u, float phi)
{
    // Stretch the view to the unit hemisphere, then sample its visible projection.
    Vec3 stretched{alpha * view.x, alpha * view.y, view.z};
    const float inverseLength = 1.0f / std::sqrt(dot(stretched, stretched));
    stretched = {stretched.x * inverseLength, stretched.y * inverseLength, stretched.z * inverseLength};
    const float xySquared = stretched.x * stretched.x + stretched.y * stretched.y;
    const auto tangent = xySquared > 0.0f
        ? Vec3{-stretched.y / std::sqrt(xySquared), stretched.x / std::sqrt(xySquared), 0.0f}
        : Vec3{1, 0, 0};
    const Vec3 bitangent{-stretched.z * tangent.y, stretched.z * tangent.x,
                         stretched.x * tangent.y - stretched.y * tangent.x};
    const float radius = std::sqrt(u);
    const float x = radius * std::cos(phi);
    const float diskY = radius * std::sin(phi);
    const float blend = 0.5f * (1.0f + stretched.z);
    const float y = (1.0f - blend) * std::sqrt(std::max(0.0f, 1.0f - x*x)) + blend * diskY;
    const float z = std::sqrt(std::max(0.0f, 1.0f - x*x - y*y));
    Vec3 halfway{
        alpha * (x*tangent.x + y*bitangent.x + z*stretched.x),
        alpha * (x*tangent.y + y*bitangent.y + z*stretched.y),
        std::max(0.0f, y*bitangent.z + z*stretched.z)
    };
    const float inverseHalfwayLength = 1.0f / std::sqrt(dot(halfway, halfway));
    return {halfway.x * inverseHalfwayLength, halfway.y * inverseHalfwayLength, halfway.z * inverseHalfwayLength};
}

void setGgxEnergyTable(const std::vector<float>& lut, int size)
{
    energySize = size;
    ggxEnergy.resize(2 * size * size);
    for (int i = 0; i < size * size; ++i) {
        ggxEnergy[2*i] = clamp(lut[4*i] + lut[4*i+1], 0.0f, 1.0f);
        ggxEnergy[2*i+1] = lut[4*i+3];
    }
}

float exactConductorFresnel(float cosine, float n, float k)
{
    return conductorFresnel(cosine, n, k);
}

float ggxDistributionValue(float nDotH, float alphaSquared)
{
    return ggxDistribution(nDotH, alphaSquared);
}

float smithVisibilityValue(float nDotI, float nDotO, float alphaSquared)
{
    return smithVisibility(nDotI, nDotO, alphaSquared);
}

float dielectricFresnelValue(float cosine, float ior)
{
    return dielectricFresnel(cosine, ior);
}

static float metalReflectance(float c, float n, float k, MetalFresnel mode)
{
    if (mode == MetalFresnel::Exact) return conductorFresnel(c, n, k);
    // Matches the measured smooth-metal response in Kick. Keep the same n and k.
    const float a = n*n + k*k;
    const float b = 2*n*c;
    const float c2 = c*c;
    return 0.5f * ((a-b+c2)/(a+b+c2) + (a*c2-b+1)/(a*c2+b+1));
}

static float averageConductorFresnel(float n, float k, MetalFresnel mode)
{
    constexpr int samples = 128;
    float average = 0.0f;
    for (int i = 0; i < samples; ++i) {
        const float cosine = (i + 0.5f) / samples;
        average += metalReflectance(cosine, n, k, mode) * (2.0f * cosine / samples);
    }
    return average;
}

void setMetalFresnel(ConductorIor& ior, MetalFresnel mode)
{
    ior.fresnel = mode;
    ior.averageFresnel = {averageConductorFresnel(ior.n.x, ior.k.x, mode),
                          averageConductorFresnel(ior.n.y, ior.k.y, mode),
                          averageConductorFresnel(ior.n.z, ior.k.z, mode)};
}

ConductorIor conductorIorFromColors(Vec3 baseColor, Vec3 edgeTint)
{
    // Gulbrandsen: interpolate n between its bounds, then solve for k at fixed F0.
    const auto convert = [](float base, float tint, float& n, float& k) {
        const double r = clamp(base, 0.0f, 0.999999f);
        const double root = std::sqrt(r);
        const double lower = (1.0 - r) / (1.0 + r);
        const double upper = (1.0 + root) / (1.0 - root);
        const double eta = lower + (1.0 - clamp(tint, 0.0f, 1.0f)) * (upper - lower);
        n = static_cast<float>(eta);
        k = static_cast<float>(std::sqrt(std::max(0.0, (upper - eta) * (eta - 1.0 / upper))));
    };
    ConductorIor result{};
    convert(baseColor.x, edgeTint.x, result.n.x, result.k.x);
    convert(baseColor.y, edgeTint.y, result.n.y, result.k.y);
    convert(baseColor.z, edgeTint.z, result.n.z, result.k.z);
    setMetalFresnel(result, MetalFresnel::Exact);
    return result;
}

void setDielectricAlbedoTable(const std::vector<float>& lut, int size)
{
    dielectricAlbedo = lut;
    dielectricAlbedoSize = size;
}

Vec3 evaluateDiffuseBrdf(const Material& material, float nDotI, float nDotO)
{
    if (material.metallic == 1.0f || nDotI <= 0 || nDotO <= 0) return {};
    float weight = 1.0f / pi;
    if (dielectricAlbedoSize != 0) {
        const float r = clamp(material.roughness, 0.045f, 1.0f);
        const float ior = clamp((material.ior - 1.0f) * 8.0f, 0.0f,
                                static_cast<float>(dielectricAlbedoIorCount - 1));
        const int low = static_cast<int>(ior);
        const int high = std::min(low + 1, dielectricAlbedoIorCount - 1);
        const int stride = 2 * dielectricAlbedoSize * dielectricAlbedoSize;
        const auto lookup = [&](float cosine, int channel) {
            const float a = sampleEnergy(dielectricAlbedo.data() + low * stride, dielectricAlbedoSize, cosine, r, channel);
            if (low == high || ior == low) return a;
            const float b = sampleEnergy(dielectricAlbedo.data() + high * stride, dielectricAlbedoSize, cosine, r, channel);
            return a + (b - a) * (ior - low);
        };
        weight = layeredDiffuseWeight(lookup(nDotI, 0), lookup(nDotO, 0), lookup(0.5f, 1));
    }
    weight *= 1.0f - material.metallic;
    return {weight * material.baseColor.x, weight * material.baseColor.y, weight * material.baseColor.z};
}

FresnelComponents fresnelComponents(const Material& material, float halfCosine)
{
    const float f0 = dielectricF0(material.ior);
    const float dielectric = (1.0f - material.metallic) *
        dielectricGrazing(dielectricFresnel(halfCosine, material.ior), f0);
    const float conductor = material.metallic * schlickGrazing(halfCosine);
    const float normal = (1.0f - material.metallic - dielectric) * f0;
    if (material.conductor) {
        const auto& ior = *material.conductor;
        const auto split = [&](float base, float n, float k, float& baseTerm, float& grazingTerm) {
            const float r = clamp(base, 0.0f, 0.999999f);
            const float weight = r < 1.0f ? (metalReflectance(halfCosine, n, k, ior.fresnel) - r) / (1.0f - r) : 0.0f;
            baseTerm = normal + material.metallic * r * (1.0f - weight);
            grazingTerm = dielectric + material.metallic * weight;
        };
        FresnelComponents terms{};
        split(material.baseColor.x, ior.n.x, ior.k.x, terms.normal.x, terms.grazing.x);
        split(material.baseColor.y, ior.n.y, ior.k.y, terms.normal.y, terms.grazing.y);
        split(material.baseColor.z, ior.n.z, ior.k.z, terms.normal.z, terms.grazing.z);
        return terms;
    }
    const float tint = material.metallic - conductor;
    const float grazing = dielectric + conductor;
    return {{normal + tint * material.baseColor.x, normal + tint * material.baseColor.y,
             normal + tint * material.baseColor.z}, {grazing, grazing, grazing}};
}

// Heitz et al. (2016), Smith height walk. The analytic single-scatter
// term is already in the BRDF. Connect orders >= 2 to the requested
// light direction, returning f (the caller applies N.L exactly once).
static Vec3 smithMultiple(const ConductorIor& ior, Vec3 normal, Vec3 view, Vec3 light,
                          float alpha, std::uint32_t seed)
{
    // Separate stream so path length cannot shift the outer MIS samples.
    std::uint64_t state = seed;
    auto uniform = [&]() {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return (static_cast<float>((z ^ (z >> 31)) >> 41) + 0.5f) * 0x1p-23f;
    };
    const auto unit = [](Vec3 v) {
        const float s = 1.0f / sqrt(dot(v,v));
        return Vec3{v.x*s, v.y*s, v.z*s};
    };
    const Vec3 t = unit(std::abs(normal.y) < 0.99f ? Vec3{normal.z,0,-normal.x}
                                                   : Vec3{0,-normal.z,normal.y});
    const Vec3 b{normal.y*t.z-normal.z*t.y, normal.z*t.x-normal.x*t.z, normal.x*t.y-normal.y*t.x};
    const auto local = [&](Vec3 w) { return Vec3{dot(t,w), dot(b,w), clamp(dot(normal,w),0.f,1.f)}; };
    Vec3 v = local(view);
    const Vec3 l = local(light);
    const float a2 = alpha*alpha;
    const float sinTerm = a2 * (1-l.z*l.z);
    const double lambda = sinTerm / (2.0*l.z*(sqrt(l.z*l.z+sinTerm)+l.z));
    const auto reflectance = [&](float c) {
        c = clamp(c,0.f,1.f);
        return Vec3{metalReflectance(c,ior.n.x,ior.k.x,ior.fresnel),
                    metalReflectance(c,ior.n.y,ior.k.y,ior.fresnel),
                    metalReflectance(c,ior.n.z,ior.k.z,ior.fresnel)};
    };
    Vec3 result{}, throughput{1,1,1};
    double depth = 0; // -log(CDF(height)), zero above the microsurface
    for (unsigned order = 1; ; ++order) {
        const float lateral = a2 * std::max(0.f,1-v.z*v.z);
        const float root = sqrt(v.z*v.z+lateral);
        const float area = v.z < 0 ? 0.5f*lateral/(root-v.z) : 0.5f*(root+v.z);
        if (area <= 0) break;
        depth -= static_cast<double>(v.z)*std::log(uniform())/area;
        if (depth <= 0) break;
        if (order > 1 && v.z+l.z > 0) {
            const auto h = unit({v.x+l.x,v.y+l.y,v.z+l.z});
            const float d = h.x*h.x+h.y*h.y+a2*h.z*h.z;
            const float scale = static_cast<float>(a2*std::exp(-lambda*depth) /
                                                    (4.0*pi*d*d*area*l.z));
            const auto f = reflectance(dot(v,h));
            result.x += throughput.x*f.x*scale;
            result.y += throughput.y*f.y*scale;
            result.z += throughput.z*f.z*scale;
        }
        // Spherical cap VNDF sampling also accepts directions below the horizon.
        const auto s = unit({alpha*v.x,alpha*v.y,v.z});
        const float height = (1+s.z)*uniform();
        if (height <= 0) break;
        const float z = height-s.z;
        const float radius = sqrt(std::max(0.f,1-z*z));
        const float phi = 2*pi*uniform();
        const auto m = unit({alpha*(s.x+radius*std::cos(phi)),alpha*(s.y+radius*std::sin(phi)),height});
        const float c = dot(v,m);
        if (c <= 0) break;
        const auto f = reflectance(c);
        throughput = {throughput.x*f.x,throughput.y*f.y,throughput.z*f.z};
        if (order >= 5) {
            const float p = std::min(0.95f,std::max({throughput.x,throughput.y,throughput.z}));
            if (uniform() >= p) break;
            throughput = {throughput.x/p,throughput.y/p,throughput.z/p};
        }
        v = unit({v.x-2*c*m.x,v.y-2*c*m.y,v.z-2*c*m.z});
    }
    return result;
}

Vec3 evaluateSpecularBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo,
                          MetalScattering scattering, std::uint32_t seed)
{
    const float ni = clamp(dot(normal, wi), 0.0f, 1.0f), no = clamp(dot(normal, wo), 0.0f, 1.0f);
    if (ni == 0.0f || no == 0.0f) return {};
    const Vec3 sum{wi.x + wo.x, wi.y + wo.y, wi.z + wo.z};
    const float invLength = 1.0f / sqrt(dot(sum, sum));
    const Vec3 h{sum.x * invLength, sum.y * invLength, sum.z * invLength};
    const float scaleSingle = specularReflectionScale(material.roughness, ni, no, clamp(dot(normal, h), 0.0f, 1.0f));
    const float cosine = clamp(dot(wi, h), 0.0f, 1.0f);
    const float dielectric = (1.0f - material.metallic) * dielectricFresnel(cosine, material.ior);
    const auto* conductor = material.conductor ? &*material.conductor : nullptr;
    const float grazing = schlickGrazing(cosine);
    const auto single = [&](float base, float n, float k) {
        const float metal = conductor ? metalReflectance(cosine, n, k, conductor->fresnel)
                                      : base + (1.0f - base) * grazing;
        return scaleSingle * (dielectric + material.metallic * metal);
    };
    const Vec3 n = conductor ? conductor->n : Vec3{}, k = conductor ? conductor->k : Vec3{};
    Vec3 result{single(material.baseColor.x, n.x, k.x), single(material.baseColor.y, n.y, k.y),
                single(material.baseColor.z, n.z, k.z)};
    if (material.metallic == 0) return result;
    if (scattering == MetalScattering::Smith && conductor && material.transmission == 0) {
        const float roughness = clamp(material.roughness, 0.045f, 1.f);
        const auto extra = smithMultiple(*conductor, normal, wo, wi, roughness*roughness, seed);
        return {result.x + material.metallic*extra.x, result.y + material.metallic*extra.y,
                result.z + material.metallic*extra.z};
    }
    if (energySize == 0) return result;
    const float r = clamp(material.roughness, 0.045f, 1.0f);
    const float outgoing = sampleEnergy(ggxEnergy.data(), energySize, no, r, 0);
    if (scattering == MetalScattering::Approximate && conductor && material.transmission == 0) {
        // Non-reciprocal comparison fit for white edge tint. See docs/research/dragon.md.
        const float u = 1.0f - outgoing;
        const auto extra = [&](float base) {
            if (base == 1.0f) return material.metallic * u / pi;
            const float x = 2.0f * base - 1.0f;
            const float q = base + (1.0f - base) * (0.0538f - 0.117f*x - 0.0781f*x*x
                                                    + u * (0.0296f + 0.0182f*x));
            return material.metallic * outgoing * u * q*q / ((1.0f - u*q) * pi);
        };
        return {result.x + extra(material.baseColor.x), result.y + extra(material.baseColor.y),
                result.z + extra(material.baseColor.z)};
    }
    const float average = sampleEnergy(ggxEnergy.data(), energySize, 0.5f, r, 1);
    const float incident = sampleEnergy(ggxEnergy.data(), energySize, ni, r, 0);
    const float scale = material.metallic * multiscatterBrdf(incident, outgoing, average);
    const auto compensation = [&](float base, float averageFresnel) {
        return scale * (conductor ? multiscatterFromAverageFresnel(averageFresnel, average)
                                  : multiscatterFresnel(base, average));
    };
    const auto tint = conductor ? conductor->averageFresnel : Vec3{};
    result.x += compensation(material.baseColor.x, tint.x);
    result.y += compensation(material.baseColor.y, tint.y);
    result.z += compensation(material.baseColor.z, tint.z);
    return result;
}

Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
{
    const auto diffuse = evaluateDiffuseBrdf(material, dot(normal, wi), dot(normal, wo));
    const auto specular = evaluateSpecularBrdf(material, normal, wi, wo);
    return {diffuse.x + specular.x, diffuse.y + specular.y, diffuse.z + specular.z};
}

} // namespace waltzkin
