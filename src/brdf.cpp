#include "brdf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <mutex>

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

GgxFrame::GgxFrame(Vec3 normal, const AnisotropicGgx& ggx)
    : n(normal), alphaT(ggx.alphaT), alphaB(ggx.alphaB)
{
    // Fixed longitude in the static model frame. Only the two poles need a fallback.
    const float length = sqrt(n.x*n.x+n.z*n.z);
    const Vec3 east = length > 0 ? Vec3{n.z/length,0,-n.x/length} : Vec3{1,0,0};
    const Vec3 north{n.y*east.z, n.z*east.x-n.x*east.z, -n.y*east.x};
    const float c = ggx.cosRotation, s = ggx.sinRotation;
    t = {c*east.x+s*north.x, s*north.y, c*east.z+s*north.z};
    b = {c*north.x-s*east.x, c*north.y, c*north.z-s*east.z};
}

Vec3 GgxFrame::local(Vec3 w) const
{
    return {dot(t,w),dot(b,w),dot(n,w)};
}

float GgxFrame::distribution(Vec3 h) const
{
    return anisotropicGgxDistribution(local(h),alphaT,alphaB);
}

float GgxFrame::visibility(Vec3 l, Vec3 v) const
{
    return anisotropicSmithVisibility(local(l),local(v),alphaT,alphaB);
}

float GgxFrame::reflectionPdf(Vec3 h, Vec3 v) const
{
    return anisotropicGgxReflectionPdf(distribution(h),local(v),alphaT,alphaB);
}

Vec3 sampleVisibleGgx(Vec3 view, float alpha, float u, float phi)
{
    return sampleVisibleGgx(view, alpha, alpha, u, phi);
}

Vec3 sampleVisibleGgx(Vec3 view, float alphaT, float alphaB, float u, float phi)
{
    // Stretch the view to the unit hemisphere, then sample its visible projection.
    Vec3 stretched{alphaT * view.x, alphaB * view.y, view.z};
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
        alphaT * (x*tangent.x + y*bitangent.x + z*stretched.x),
        alphaB * (x*tangent.y + y*bitangent.y + z*stretched.y),
        std::max(0.0f, y*bitangent.z + z*stretched.z)
    };
    const float inverseHalfwayLength = 1.0f / std::sqrt(dot(halfway, halfway));
    return {halfway.x * inverseHalfwayLength, halfway.y * inverseHalfwayLength, halfway.z * inverseHalfwayLength};
}

// Directional albedo. Mirror symmetry reduces the azimuth to
// one quadrant. Tabulate by sqrt(N.V) to resolve the grazing limit.
struct DirectionalEnergy {
    static constexpr int rows = 48, columns = 16;
    float e[rows+1][columns+1]{};
    float average = 0;

    DirectionalEnergy(float a, float b, float dielectricIor)
    {
        constexpr int count = 1024;
        std::array<float,count> angles{};
        for (int i = 0; i < count; ++i) {
            float step = pi;
            for (int k = i; k; k >>= 1, step *= 0.5f)
                if (k & 1) angles[i] += step;
        }
        for (int j = 0; j <= columns; ++j) {
            const float angle = (0.5f*pi*j)/columns;
            const float x = std::cos(angle), y = std::sin(angle);
            e[0][j] = 1;
            double integral = 0;
            for (int i = dielectricIor > 0 ? 0 : 1; i <= rows; ++i) {
                const float z = float(i*i)/(rows*rows), r = sqrt(1-z*z);
                const Vec3 v{r*x,r*y,z};
                const float root = anisotropicSmithRoot(v,a,b);
                double sum = 0;
                for (int k = 0; k < count; ++k) {
                    const auto h = sampleVisibleGgx(v,a,b,(k+0.5f)/count,angles[k]);
                    const float d = 2*dot(v,h);
                    const Vec3 l{d*h.x-v.x,d*h.y-v.y,d*h.z-v.z};
                    if (l.z <= 0) continue;
                    const float f = dielectricIor > 0 ? dielectricFresnel(clamp(d*0.5f,0.f,1.f),dielectricIor) : 1.f;
                    sum += f*2*l.z*(z+root)*anisotropicSmithVisibility(l,v,a,b);
                }
                e[i][j] = clamp(float(sum/count),0.f,1.f);
                if (!i) continue;
                const double z0 = double((i-1)*(i-1))/(rows*rows);
                integral += (z*z-z0*z0)*0.5*(e[i-1][j]+e[i][j]);
            }
            average += float(integral)*(j == 0 || j == columns ? 0.5f : 1.f)/columns;
        }
    }

    float lookup(Vec3 w) const
    {
        const float row = sqrt(clamp(w.z,0.f,1.f))*rows;
        const float col = std::min(float(columns),std::atan2(std::abs(w.y),std::abs(w.x))*(2*columns/pi));
        const int i = std::min(int(row),rows-1), j = std::min(int(col),columns-1);
        const auto interpolate = [&](int k) { return e[k][j]+(e[k][j+1]-e[k][j])*(col-j); };
        const float low = interpolate(i);
        return low+(interpolate(i+1)-low)*(row-i);
    }
};

static std::shared_ptr<const DirectionalEnergy> directionalEnergy(float a, float b, float dielectricIor)
{
    // Metals use unit Fresnel. For a dielectric the IOR affects the integral.
    static std::map<std::array<float,3>,std::weak_ptr<const DirectionalEnergy>> cache;
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    auto& key = cache[{a,b,dielectricIor}];
    auto lut = key.lock();
    if (!lut) key = lut = std::make_shared<DirectionalEnergy>(a,b,dielectricIor);
    return lut;
}

AnisotropicGgx prepareGgx(float roughness, float amount, float rotationDegrees, float dielectricIor)
{
    const float r = clamp(roughness,0.045f,1.f);
    const float aspect = sqrt(1-0.9f*amount);
    const float a = r*r/aspect, b = r*r*aspect;
    const float angle = std::remainder(rotationDegrees,180.f)*pi/180;
    return {a,b,std::cos(angle),std::sin(angle),directionalEnergy(a,b,dielectricIor)};
}

void setMetalAnisotropy(Material& material, float amount, float rotationDegrees)
{
    if (amount == 0) material.anisotropy.reset();
    else material.anisotropy = prepareGgx(material.roughness,amount,rotationDegrees,0.f);
}

void limitMetalGgxWidth(Material& material)
{
    if (!material.conductor || !material.anisotropy || material.anisotropy->alphaT <= 1.f) return;
    auto& ggx = *material.anisotropy;
    ggx.alphaT = 1.f;
    ggx.energy = directionalEnergy(ggx.alphaT,ggx.alphaB,0.f);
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

Vec3 evaluateDiffuseBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
{
    const float nDotI = dot(normal,wi), nDotO = dot(normal,wo);
    if (material.metallic == 1.0f || nDotI <= 0 || nDotO <= 0) return {};
    float weight = 1.0f / pi;
    if (material.anisotropy && material.anisotropy->energy) {
        const GgxFrame frame(normal,*material.anisotropy);
        const auto& energy = *material.anisotropy->energy;
        weight = layeredDiffuseWeight(energy.lookup(frame.local(wi)),energy.lookup(frame.local(wo)),energy.average);
    } else if (dielectricAlbedoSize != 0) {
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
                          float alpha, std::uint32_t seed, const GgxFrame* frame)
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
    Vec3 v = frame ? frame->local(view) : local(view);
    const Vec3 l = frame ? frame->local(light) : local(light);
    const float ax = frame ? frame->alphaT : alpha;
    const float ay = frame ? frame->alphaB : alpha;
    const float a2 = alpha*alpha;
    const auto lateralSquared = [&](Vec3 w) {
        return frame ? ax*ax*w.x*w.x+ay*ay*w.y*w.y : a2*std::max(0.f,1-w.z*w.z);
    };
    const float sinTerm = lateralSquared(l);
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
        const float lateral = lateralSquared(v);
        const float root = sqrt(v.z*v.z+lateral);
        const float area = v.z < 0 ? 0.5f*lateral/(root-v.z) : 0.5f*(root+v.z);
        if (area <= 0) break;
        depth -= static_cast<double>(v.z)*std::log(uniform())/area;
        if (depth <= 0) break;
        if (order > 1 && v.z+l.z > 0) {
            const auto h = unit({v.x+l.x,v.y+l.y,v.z+l.z});
            const float d = h.x*h.x+h.y*h.y+a2*h.z*h.z;
            const double density = frame ? anisotropicGgxDistribution(h,ax,ay) : a2/(double(pi)*d*d);
            const float scale = static_cast<float>(density*std::exp(-lambda*depth)/(4.0*area*l.z));
            const auto f = reflectance(dot(v,h));
            result.x += throughput.x*f.x*scale;
            result.y += throughput.y*f.y*scale;
            result.z += throughput.z*f.z*scale;
        }
        // Spherical cap VNDF sampling also accepts directions below the horizon.
        const auto s = unit({ax*v.x,ay*v.y,v.z});
        const float height = (1+s.z)*uniform();
        if (height <= 0) break;
        const float z = height-s.z;
        const float radius = sqrt(std::max(0.f,1-z*z));
        const float phi = 2*pi*uniform();
        const auto m = unit({ax*(s.x+radius*std::cos(phi)),ay*(s.y+radius*std::sin(phi)),height});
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
    std::optional<GgxFrame> frame;
    if (material.anisotropy) frame.emplace(normal,*material.anisotropy);
    const float scaleSingle = frame ? frame->distribution(h)*frame->visibility(wi,wo)
        : specularReflectionScale(material.roughness, ni, no, clamp(dot(normal, h), 0.0f, 1.0f));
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
        const auto extra = smithMultiple(*conductor, normal, wo, wi, roughness*roughness, seed,
                                         frame ? &*frame : nullptr);
        return {result.x + material.metallic*extra.x, result.y + material.metallic*extra.y,
                result.z + material.metallic*extra.z};
    }
    const auto* energy = frame ? material.anisotropy->energy.get() : nullptr;
    if (!energy && energySize == 0) return result;
    const float r = clamp(material.roughness, 0.045f, 1.0f);
    const float outgoing = energy ? energy->lookup(frame->local(wo)) :
                                   sampleEnergy(ggxEnergy.data(), energySize, no, r, 0);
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
    const float average = energy ? energy->average : sampleEnergy(ggxEnergy.data(), energySize, 0.5f, r, 1);
    const float incident = energy ? energy->lookup(frame->local(wi)) :
                                   sampleEnergy(ggxEnergy.data(), energySize, ni, r, 0);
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

CoatResponse evaluateCoat(const ClearCoat& coat, const GgxFrame& frame, Vec3 wi, Vec3 wo)
{
    if (dot(frame.n,wi) <= 0 || dot(frame.n,wo) <= 0) return {};
    // Kulla & Conty, SIGGRAPH 2017. Use the smaller available transmission
    // in either direction so an arbitrary reflective base stays reciprocal.
    const auto& energy = *coat.ggx.energy;
    const float incident = energy.lookup(frame.local(wi));
    const float outgoing = energy.lookup(frame.local(wo));
    const Vec3 sum{wi.x+wo.x,wi.y+wo.y,wi.z+wo.z};
    const float inv = 1.f/sqrt(dot(sum,sum));
    const Vec3 h{sum.x*inv,sum.y*inv,sum.z*inv};
    const float f = dielectricFresnel(clamp(.5f/inv,0.f,1.f),coat.ior);
    return {1-coat.weight*std::max(incident,outgoing),
            coat.weight*f*frame.distribution(h)*frame.visibility(wi,wo)};
}

Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
{
    const auto diffuse = evaluateDiffuseBrdf(material, normal, wi, wo);
    const auto specular = evaluateSpecularBrdf(material, normal, wi, wo);
    const auto layer = material.coat
        ? evaluateCoat(*material.coat,GgxFrame(normal,material.coat->ggx),wi,wo) : CoatResponse{};
    return {layer.specular + layer.baseScale*(diffuse.x + specular.x),
            layer.specular + layer.baseScale*(diffuse.y + specular.y),
            layer.specular + layer.baseScale*(diffuse.z + specular.z)};
}

} // namespace waltzkin
