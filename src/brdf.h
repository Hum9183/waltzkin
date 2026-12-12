#pragma once
#include <optional>
#include <cstdint>
#include <vector>

namespace waltzkin {

struct Vec3 {
    float x, y, z;
};

struct ConductorIor {
    Vec3 n, k;
    Vec3 averageFresnel;
};

struct Material {
    Vec3 baseColor{0.8f, 0.8f, 0.8f}; // Linear RGB, each channel in [0, 1].
    float metallic = 0.0f;            // [0, 1].
    float roughness = 0.5f;           // Perceptual roughness in [0, 1].
    float ior = 1.5f;
    std::optional<ConductorIor> conductor{};
    float transmission = 0.0f;        // [0, 1].
    Vec3 absorption{};                // Beer-Lambert coefficients per scene unit.
};

// For metals, edgeTint corresponds to Specular Color in Arnold Standard Surface.
ConductorIor conductorIorFromColors(Vec3 baseColor, Vec3 edgeTint = {1, 1, 1});
float ggxDistributionValue(float nDotH, float alphaSquared);
float smithVisibilityValue(float nDotI, float nDotO, float alphaSquared);
float dielectricFresnelValue(float cosine, float ior);
Vec3 sampleVisibleGgx(Vec3 view, float alpha, float u, float phi);
Vec3 evaluateDiffuseBrdf(const Material& material, float nDotI, float nDotO);
// A seed selects Smith random walk for opaque conductors. Otherwise use Kulla-Conty.
Vec3 evaluateSpecularBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo,
                          std::optional<std::uint32_t> smithSeed = std::nullopt);
// IOR slices cover 1.0 through 3.0 at intervals of 0.125.
constexpr int dielectricAlbedoIorCount = 17;
void setDielectricAlbedoTable(const std::vector<float>& lut, int size);
struct FresnelComponents {
    Vec3 normal;
    Vec3 grazing;
};
FresnelComponents fresnelComponents(const Material& material, float halfCosine);
void setGgxEnergyTable(const std::vector<float>& lut, int size);

// All directions are unit vectors, with wi and wo pointing away from the surface.
// Returns f_r in inverse steradians. The incident cosine is applied by the caller.
Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo);

} // namespace waltzkin
