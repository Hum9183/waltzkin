#pragma once

namespace waltzkin {

struct Vec3 {
    float x, y, z;
};

struct Material {
    Vec3 baseColor{0.8f, 0.8f, 0.8f}; // Linear RGB, each channel in [0, 1].
    float metallic = 0.0f;            // [0, 1].
    float roughness = 0.5f;           // Perceptual roughness in [0, 1].
    float ior = 1.5f;
};

float ggxDistributionValue(float nDotH, float alphaSquared);
float smithVisibilityValue(float nDotI, float nDotO, float alphaSquared);

// All directions are unit vectors, with wi and wo pointing away from the surface.
// Returns f_r in inverse steradians. The incident cosine is applied by the caller.
Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo);

} // namespace waltzkin
