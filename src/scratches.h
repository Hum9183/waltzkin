#pragma once

#include "brdf.h"
#include <cmath>

namespace waltzkin {

// The intersection of a thin disk with the surface forms a scratch.
// p is relative to the model center, in units of its radius. Neither the
// camera nor the path sampler participates in generating the pattern.
inline bool scratchAxis(const ScratchPattern& pattern, Vec3 p, Vec3 n, Vec3& axis)
{
    const float scale = 1.f / pattern.maxLength;
    const float x = p.x*scale, y = p.y*scale, z = p.z*scale;
    const int x0 = int(std::floor(x-.5f)), y0 = int(std::floor(y-.5f)), z0 = int(std::floor(z-.5f));
    float closest = .5f*pattern.width*scale;
    bool found = false;
    // A disk fits inside a sphere of radius half a cell. Visit all eight
    // possible center cells. At a crossing use the nearest center line.
    for (int dz=0; dz<2; ++dz) for (int dy=0; dy<2; ++dy) for (int dx=0; dx<2; ++dx) {
        const int i=x0+dx, j=y0+dy, k=z0+dz;
        std::uint32_t state = pattern.seed + i*0x9e3779b9u + j*0x85ebca6bu + k*0xc2b2ae35u;
        const auto uniform = [&state]() {
            state = state*747796405u + 2891336453u;
            const auto word = ((state >> ((state >> 28) + 4)) ^ state)*277803737u;
            return ((word ^ (word >> 22)) >> 8)*0x1p-24f;
        };
        const int whole = int(pattern.density);
        const int count = whole + (uniform() < pattern.density-whole);
        for (int candidate=0; candidate<count; ++candidate) {
            const Vec3 d{x-i-uniform(),y-j-uniform(),z-k-uniform()};
            // Consume the same sequence at every point, including misses.
            const float a = 2*uniform()-1, angle = 6.28318530718f*uniform();
            const float width = (.3f+.7f*uniform()) * (.5f*pattern.width*scale);
            const float falloff = 1-4*(d.x*d.x+d.y*d.y+d.z*d.z);
            if (falloff <= 0) continue;
            const float r = std::sqrt(1-a*a);
            const Vec3 plane{r*std::cos(angle),r*std::sin(angle),a};
            const float distance = std::abs(plane.x*d.x+plane.y*d.y+plane.z*d.z);
            if (distance >= closest) continue;
            const float cosine = plane.x*n.x+plane.y*n.y+plane.z*n.z;
            const Vec3 t{plane.x-cosine*n.x,plane.y-cosine*n.y,plane.z-cosine*n.z};
            const float length = std::sqrt(t.x*t.x+t.y*t.y+t.z*t.z);
            // Elliptical profile. A chord near the disk edge is short and thin.
            if (length < 1.e-5f || distance >= length*closest ||
                distance*distance >= length*length*width*width*falloff) continue;
            closest = distance/length;
            axis = {t.x/length,t.y/length,t.z/length};
            found = true;
        }
    }
    return found;
}

// Resolve once per surface sample. The projected plane normal points
// across the groove, along the broad axis of the GGX distribution.
inline const Material& resolveScratches(const Material& base, Vec3 position, Vec3 center,
                                        float radius, Vec3 normal, std::optional<Material>& scratch)
{
    const auto& scratches = base.coat ? base.coat->scratches : base.scratches;
    if (!scratches) return base;
    const Vec3 p{(position.x-center.x)/radius,(position.y-center.y)/radius,(position.z-center.z)/radius};
    const auto& pattern = *scratches;
    Vec3 t;
    if (!scratchAxis(pattern,p,normal,t)) return base;
    auto& result = scratch.emplace(base);
    if (result.coat) {
        result.coat->ggx = pattern.ggx;
        result.coat->scratches.reset();
    } else {
        result.roughness = pattern.roughness;
        result.anisotropy = pattern.ggx;
        result.scratches.reset();
    }
    auto& ggx = result.coat ? result.coat->ggx : *result.anisotropy;
    const auto local = GgxFrame(normal,ggx).local(t);
    const float norm = std::sqrt(local.x*local.x+local.y*local.y);
    ggx.cosRotation = local.x/norm;
    ggx.sinRotation = local.y/norm;
    return result;
}

} // namespace waltzkin
