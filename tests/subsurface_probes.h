// One camera path, including later intersections and all its color walks.
struct BoundaryAudit {
    int first = 0, later = 0, reflected = 0, survived = 0;
};
thread_local BoundaryAudit* boundaryAudit = nullptr;
thread_local void (*recordBoundaryPath)(const BoundaryAudit&, const waltzkin::Vec3&) = nullptr;
// First-medium contributions only. Each pair stores single then multiple
// scattering. A re-hit owns its entire continuation, including later media.
struct ExitParts {
    std::array<waltzkin::Vec3,2> direct{}, reflectedDirect{}, sky{}, rehit{};
};
thread_local ExitParts* exitParts = nullptr;
// Keep the unscattered environment contribution separate from re-hits.
thread_local waltzkin::Vec3* clearEnvironment = nullptr;
thread_local bool rehitAtExit = false;
#include "subsurface_rehit.h"

struct ExitProbe {
    waltzkin::Vec3 direct{}, firstFacet{}, firstBoundary{}, extra{}, aligned{}, single{}, consecutive{};
};
thread_local ExitProbe* exitProbe = nullptr;
struct ExitComparison { waltzkin::Vec3 refracted{}, diffuse{}; };
thread_local ExitComparison* exitComparison = nullptr;
// Diagnostic only: ignore internal reflection after volume scattering.
thread_local bool forceDiffuseExit = false;
// Test a refracted first order and a cosine exit for higher orders.
thread_local bool diffuseMultipleOnly = false;
// The regression test can replay the original three walks at every rehit.
struct ChannelAudit {
    bool splitAll = false;
    unsigned walks = 0;
};
thread_local ChannelAudit* channelAudit = nullptr;

namespace exitTest {
using V = waltzkin::Vec3;

void replayLight(const DirectLight& light, const std::vector<Sphere>& spheres,
                 V position, V normal, V wo, float offset, float alpha, float relativeIor,
                 float throughput, V attenuation, std::uint32_t rng)
{
    // Replay identical microfacet decisions. Only the disk direction changes.
    auto diskRng=rng ^ 0x784da5b7u;
    for (int k=0;k<3;++k) {
        const float u=random01(diskRng), v=random01(diskRng);
        float cosine;
        const auto dir=light.sample(u,v,cosine);
        if (dot(normal,dir)>=0) continue;
        const waltzkin::Vec3 start{position.x-offset*normal.x,position.y-offset*normal.y,
                                   position.z-offset*normal.z};
        const auto visibility=shadowTransmission(spheres,start,dir);
        if (!hasEnergy(visibility)) continue;
        auto replay=rng;
        DielectricLightSample test{dir};
        sampleDielectricBoundary(normal,wo,alpha,relativeIor,replay,&test);
        const auto w=float(throughput*test.escapeDensity/
            (relativeIor*relativeIor*sceneUnitLuminance*cosine));
        auto& a=exitProbe->extra;
        a.x+=light.illuminanceLux.x*w*attenuation.x*visibility.x;
        a.y+=light.illuminanceLux.y*w*attenuation.y*visibility.y;
        a.z+=light.illuminanceLux.z*w*attenuation.z*visibility.z;
    }
}

void recordLight(const DirectLight& light, const DielectricLightSample& sample, V exitTransmission,
                 V attenuation, V normal, V wo, float weight, float alpha, float throughput,
                 float relativeIor, float axialCosine, int depth, int boundary, unsigned term,
                 unsigned initialHits, unsigned segmentHits, bool reflectedBeforeScatter,
                 const snee::Segment& path, snee::Sampler* sampler)
{
    if (rehitTest::active && depth==maxBounces-1) {
        const auto bin = rehitTest::exitBin(spherePath.volumeHits-initialHits,
            spherePath.volumeHits-segmentHits,boundary);
        rehitTest::active->add(bin,{
            light.illuminanceLux.x * weight * attenuation.x * exitTransmission.x,
            light.illuminanceLux.y * weight * attenuation.y * exitTransmission.y,
            light.illuminanceLux.z * weight * attenuation.z * exitTransmission.z});
    }
    if (exitParts && depth==maxBounces && term==subsurfaceTerm) {
        auto& group = boundary==1 ? exitParts->direct : exitParts->reflectedDirect;
        auto& part = group[spherePath.volumeHits-initialHits>1];
        part.x += light.illuminanceLux.x * weight * attenuation.x * exitTransmission.x;
        part.y += light.illuminanceLux.y * weight * attenuation.y * exitTransmission.y;
        part.z += light.illuminanceLux.z * weight * attenuation.z * exitTransmission.z;
    }
    // Same first interior boundary, incident path, light sample and visibility.
    // Compare angular responses only, without changing any continuation.
    if (exitComparison && depth==maxBounces && boundary==1 && term==subsurfaceTerm) {
        const auto rgb=product(attenuation,product(light.illuminanceLux,exitTransmission));
        const float diffuse=static_cast<float>(-dot(normal,sample.direction)/
                                               (pi*sceneUnitLuminance*axialCosine));
        exitComparison->refracted=snee::advance(exitComparison->refracted,rgb,weight);
        exitComparison->diffuse=snee::advance(exitComparison->diffuse,rgb,diffuse);
    }
    if (sampler && term==subsurfaceTerm) {
        const auto rgb=product(attenuation,product(light.illuminanceLux,exitTransmission));
        sampler->retained=snee::advance(sampler->retained,rgb,weight);
        auto& group=spherePath.volumeHits-initialHits==1 ? sampler->single :
                    path.hits>=2 ? sampler->consecutive : sampler->other;
        group=snee::advance(group,rgb,weight);
        if (spherePath.volumeHits-initialHits==1) {
            const bool before=reflectedBeforeScatter;
            const bool after=spherePath.volumeHits==segmentHits;
            const int index=4*int(before)+2*int(after);
            auto& bins=sampler->singlePaths;
            const double scale=throughput/(relativeIor*relativeIor*sceneUnitLuminance*axialCosine);
            bins[index]=snee::advance(bins[index],rgb,float(scale*sample.firstDensity));
            bins[index+1]=snee::advance(bins[index+1],rgb,
                float(scale*(sample.escapeDensity-sample.firstDensity)));
        }
    }
    if (exitProbe && term==subsurfaceTerm) {
        const auto record=[&](waltzkin::Vec3& a,float w) {
            a.x+=light.illuminanceLux.x*w*attenuation.x*exitTransmission.x;
            a.y+=light.illuminanceLux.y*w*attenuation.y*exitTransmission.y;
            a.z+=light.illuminanceLux.z*w*attenuation.z*exitTransmission.z;
        };
        record(exitProbe->direct,weight);
        if (boundary==1) record(exitProbe->firstBoundary,weight);
        if (spherePath.volumeHits-initialHits==1) record(exitProbe->single,weight);
        if (spherePath.volumeHits-segmentHits>=2) record(exitProbe->consecutive,weight);
        const auto first=float(throughput*sample.firstDensity/
            (relativeIor*relativeIor*sceneUnitLuminance*axialCosine));
        record(exitProbe->firstFacet,first);
        // Refraction half-vector relative to the inward geometric normal.
        const auto l=sample.direction;
        const waltzkin::Vec3 h{wo.x+relativeIor*l.x,wo.y+relativeIor*l.y,wo.z+relativeIor*l.z};
        const auto tangent=cross(normal,h);
        const float axial=dot(normal,h);
        if (dot(tangent,tangent)<=alpha*alpha*axial*axial)
            record(exitProbe->aligned,first);
    }
}

void recordContinuation(int depth, unsigned term, bool multiple, V radiance, float throughput, V attenuation)
{
    if (rehitTest::active && depth==maxBounces-1) {
        const auto bin = rehitTest::active->further ? rehitTest::Further :
            term==subsurfaceTerm ? rehitTest::ScatteredSky :
            term==transmissionTerm ? rehitTest::ClearSky : rehitTest::Reflected;
        rehitTest::active->add(bin,{radiance.x*throughput*attenuation.x,
                                   radiance.y*throughput*attenuation.y,radiance.z*throughput*attenuation.z});
    }
    if (clearEnvironment && depth==maxBounces && term==transmissionTerm && !rehitAtExit) {
        clearEnvironment->x += radiance.x * throughput * attenuation.x;
        clearEnvironment->y += radiance.y * throughput * attenuation.y;
        clearEnvironment->z += radiance.z * throughput * attenuation.z;
    }
    if (exitParts && depth==maxBounces && term==subsurfaceTerm) {
        auto& part = (rehitAtExit ? exitParts->rehit : exitParts->sky)[multiple];
        part.x += radiance.x * throughput * attenuation.x;
        part.y += radiance.y * throughput * attenuation.y;
        part.z += radiance.z * throughput * attenuation.z;
    }
}
} // namespace exitTest
