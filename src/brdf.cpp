#include "brdf.h"

#include <algorithm>
#include <cmath>

namespace waltzkin {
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

static float evaluateConductor(float cosine, float n, float k, ConductorFresnel model)
{
    return model == ConductorFresnel::Exact ? conductorFresnel(cosine, n, k)
                                           : approximateConductorFresnel(cosine, n, k);
}

static float averageConductorFresnel(float n, float k, ConductorFresnel fresnel)
{
    constexpr int samples = 128;
    float average = 0.0f;
    for (int i = 0; i < samples; ++i) {
        const float cosine = (i + 0.5f) / samples;
        average += evaluateConductor(cosine, n, k, fresnel) * (2.0f * cosine / samples);
    }
    return average;
}

ConductorIor measuredConductorIor(Vec3 n, Vec3 k)
{
    constexpr auto model = ConductorFresnel::Exact;
    return {n, k, {averageConductorFresnel(n.x, k.x, model), averageConductorFresnel(n.y, k.y, model),
                   averageConductorFresnel(n.z, k.z, model)}, model};
}

Vec3 conductorReflectanceAtNormal(Vec3 n, Vec3 k)
{
    return {conductorFresnel(1.0f, n.x, k.x), conductorFresnel(1.0f, n.y, k.y),
            conductorFresnel(1.0f, n.z, k.z)};
}

ConductorIor conductorIorFromColors(Vec3 baseColor, Vec3 specularColor, ConductorFresnel fresnel)
{
    // Gulbrandsen 2014, equations 2 and 12. The normal reflectance
    // is limited below one so the upper IOR bound stays finite.
    const auto convert = [fresnel](float base, float tint, float& n, float& k, float& average) {
        const float r = clamp(base, 0.0f, 0.99f);
        const float root = sqrt(r);
        const float lower = (1.0f - r) / (1.0f + r);
        const float upper = (1.0f + root) / (1.0f - root);
        const float edge = clamp(tint, 0.0f, 1.0f);
        n = edge * lower + (1.0f - edge) * upper;
        const float plus = n + 1.0f, minus = n - 1.0f;
        k = sqrt(std::max(0.0f, (r * plus * plus - minus * minus) / (1.0f - r)));

        average = averageConductorFresnel(n, k, fresnel);
    };
    ConductorIor result{};
    result.fresnel = fresnel;
    convert(baseColor.x, specularColor.x, result.n.x, result.k.x, result.averageFresnel.x);
    convert(baseColor.y, specularColor.y, result.n.y, result.k.y, result.averageFresnel.y);
    convert(baseColor.z, specularColor.z, result.n.z, result.k.z, result.averageFresnel.z);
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
            const float r = ior.fresnel == ConductorFresnel::Exact ? base : clamp(base, 0.0f, 0.99f);
            const float weight = r < 1.0f ? (evaluateConductor(halfCosine, n, k, ior.fresnel) - r) / (1.0f - r) : 0.0f;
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

Vec3 evaluateSpecularBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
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
        const float metal = conductor ? evaluateConductor(cosine, n, k, conductor->fresnel)
                                      : base + (1.0f - base) * grazing;
        return scaleSingle * (dielectric + material.metallic * metal);
    };
    const Vec3 n = conductor ? conductor->n : Vec3{}, k = conductor ? conductor->k : Vec3{};
    Vec3 result{single(material.baseColor.x, n.x, k.x), single(material.baseColor.y, n.y, k.y),
                single(material.baseColor.z, n.z, k.z)};
    if (energySize == 0 || material.metallic == 0) return result;
    const float r = clamp(material.roughness, 0.045f, 1.0f);
    const float average = sampleEnergy(ggxEnergy.data(), energySize, 0.5f, r, 1);
    const float incident = sampleEnergy(ggxEnergy.data(), energySize, ni, r, 0);
    const float outgoing = sampleEnergy(ggxEnergy.data(), energySize, no, r, 0);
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
