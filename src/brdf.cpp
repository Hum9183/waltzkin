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

Vec3 evaluateBrdf(const Material& material, Vec3 normal, Vec3 wi, Vec3 wo)
{
    return evaluateStandardBrdf(material.baseColor, material.metallic, material.roughness,
                                normal, wi, wo);
}

} // namespace waltzkin
