#include "brdf.h"

#include <algorithm>
#include <cmath>

namespace waltzkin {
namespace {

using float3 = Vec3;
using std::clamp;
using std::sqrt;

float dot(float3 a, float3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

#include "brdf.hlsli"

} // namespace

float ggxDistributionValue(float nDotH, float alphaSquared)
{
    return ggxDistribution(nDotH, alphaSquared);
}

float smithVisibilityValue(float nDotI, float nDotO, float alphaSquared)
{
    return smithVisibility(nDotI, nDotO, alphaSquared);
}

Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
{
    return evaluateStandardBrdf(material.baseColor, material.metallic, material.roughness, material.ior,
                                normal, wi, wo);
}

} // namespace waltzkin
