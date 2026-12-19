#include "brdf.hlsli"
Texture2D sky : register(t0);
Texture2D sphere : register(t1);
SamplerState skySampler : register(s0);
Texture2D indirectDiffuse : register(t2);
Texture2DArray indirectSpecular : register(t3);
Texture2D brdfLut : register(t4);
Texture2D environmentMips : register(t5);
Texture2DArray specularLobeLut : register(t6);
Texture2DArray dielectricAlbedoLut : register(t7);
SamplerState lutSampler : register(s1);
SamplerState environmentMipSampler : register(s2);
cbuffer View : register(b0) {
    float4 rotation;
    float exposure;
    float showSphere;
    float softClip;
    float knee;
    float4 environmentRotation;
    float showSkybox;
    float2 rayScale;
};
struct Vertex {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};
Vertex vs(uint id : SV_VertexID) {
    Vertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2,-2) + float2(-1,1),0,1);
    return output;
}
float4 display(float3 radiance) {
    float3 rgb = max(0.0, exposure * radiance);
    if (softClip != 0) {
        const float shoulder = 1.0 - knee;
        const float3 excess = max(rgb - knee, 0.0);
        rgb = min(rgb, knee) + shoulder * (excess / (excess + shoulder));
    }
    rgb = saturate(rgb);
    return float4(lerp(12.92*rgb,1.055*pow(rgb,1.0/2.4)-0.055,step(0.0031308,rgb)),1);
}
float3 toEnvironment(float3 direction) {
    float sy = environmentRotation.x, cy = environmentRotation.y;
    float sp = environmentRotation.z, cp = environmentRotation.w;
    float z = cp * direction.z - sp * direction.y;
    return float3(cy * direction.x + sy * z, cp * direction.y + sp * direction.z,
                  -sy * direction.x + cy * z);
}
float2 skyUV(float3 dir) {
    float2 uv = float2(0.5 + atan2(dir.x,dir.z)/6.283185307,
                       acos(clamp(dir.y,-1,1))/3.141592654);
    return uv;
}
float3 sampleSky(float3 dir) {
    return sky.SampleLevel(skySampler, skyUV(toEnvironment(dir)), 0).rgb;
}
float3 viewRay(float2 uv) {
    float2 p = (uv * float2(2,-2) + float2(-1,1)) * rayScale;
    float sy = rotation.x, cy = rotation.y, sp = rotation.z, cp = rotation.w;
    float z = cp-sp*p.y;
    return normalize(float3(cy*p.x+sy*z, cp*p.y+sp, -sy*p.x+cy*z));
}
float4 ps(Vertex input) : SV_TARGET {
    if (showSphere != 0) {
        uint w, h;
        sphere.GetDimensions(w, h);
        int2 xy = min(int2(input.uv * float2(w,h)), int2(w-1,h-1));
        float4 overlay = sphere.Load(int3(xy, 0));
        if (showSkybox == 0 || overlay.a >= 1.0) return display(overlay.rgb);
        // The foreground radiance is already weighted by camera-ray coverage.
        if (overlay.a > 0.0)
            return display(overlay.rgb + (1.0 - overlay.a) * sampleSky(viewRay(input.uv)));
    }
    if (showSkybox == 0) return float4(0, 0, 0, 1);
    return display(sampleSky(viewRay(input.uv)));
}

cbuffer Scene : register(b1) {
    float4 cameraPosition;
    float4 directDirection;
    float4 directIlluminance;
    float4 sphereGeometry[64];
    float4 sphereMaterial[64];
    float4 sphereRoughness[64];
    float4 meshEta, meshK, meshAverageFresnel;
    float4 sceneInfo; // Object count, full mesh transport flag
    float4 rasterSettings;
};

float sphereDistance(float3 direction, float4 sphere)
{
    float3 delta = sphere.xyz - cameraPosition.xyz;
    float projected = dot(delta, direction);
    float disc = projected*projected - dot(delta,delta) + sphere.w*sphere.w;
    if (disc < 0) return 1e20;
    float root = sqrt(disc);
    float nearT = projected-root, farT = projected+root;
    return nearT > 0 ? nearT : (farT > 0 ? farT : 1e20);
}

float4 outlinePS(Vertex input) : SV_TARGET {
    uint selected = (uint)cameraPosition.w;
    float4 ball = sphereGeometry[selected];
    float3 ray = viewRay(input.uv);
    float2 pixel = float2(ddx(input.uv.x), ddy(input.uv.y)) * 2.0;
    if (sphereDistance(ray, ball) < 1e20) discard;
    float outlineDistance = 1e20;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            if (x != 0 || y != 0) {
                float2 offset = float2(x,y) * ((x != 0 && y != 0) ? 0.70710678 : 1);
                outlineDistance = min(outlineDistance, sphereDistance(viewRay(input.uv + pixel*offset), ball));
            }
        }
    }
    if (outlineDistance >= 1e20) discard;
    [loop] for (uint i = 0; i < (uint)sceneInfo.x; ++i) {
        if (i != selected && sphereDistance(ray, sphereGeometry[i]) < outlineDistance) discard;
    }
    return float4(1, 0.55, 0.10, 1);
}

Texture2D<float> shadowMap : register(t10);
SamplerComparisonState shadowSampler : register(s3);
cbuffer Shadow : register(b3) {
    float4 shadowCenterScale;
    float4 shadowRight;
    float4 shadowUp;
    float4 shadowLight;
};

float3 lightPosition(float3 world) {
    float3 p = (world - shadowCenterScale.xyz) * shadowCenterScale.w;
    return float3(dot(p, shadowRight.xyz), dot(p, shadowUp.xyz), 0.5 - 0.5 * dot(p, shadowLight.xyz));
}

float4 shadowVS(float3 position : POSITION) : SV_POSITION {
    return float4(lightPosition(position), 1);
}

float meshVisibility(float3 world, float3 n, float cosine) {
    // Cover the bilinear comparison footprint on sloped faces in world units.
    float slope = sqrt(saturate(1 - cosine * cosine));
    float3 p = lightPosition(world + n * (1.45 * slope * shadowLight.w));
    float2 uv = p.xy * float2(0.5, -0.5) + 0.5;
    return shadowMap.SampleCmpLevelZero(shadowSampler, uv, p.z - 0.03 * shadowLight.w * shadowCenterScale.w);
}

struct MeshVertex {
    float4 position : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    nointerpolation uint id : TEXCOORD2;
    nointerpolation float4 material : TEXCOORD3;
    nointerpolation float2 surface : TEXCOORD4;
    nointerpolation float3 geometric : TEXCOORD5;
};

MeshVertex projectVertex(float3 world, float3 normal, uint id) {
    MeshVertex output;
    output.world = world;
    output.normal = normal;
    output.geometric = 0;
    output.id = id;
    output.material = sphereMaterial[id];
    output.surface = sphereRoughness[id].xy;
    float sy = rotation.x, cy = rotation.y, sp = rotation.z, cp = rotation.w;
    float3 delta = output.world - cameraPosition.xyz;
    float3 p = float3(dot(delta,float3(cy,0,-sy)),
                      dot(delta,float3(-sy*sp,cp,-cy*sp)),
                      dot(delta,float3(sy*cp,sp,cy*cp)));
    output.position = float4(p.xy / rayScale, p.z * (100.0/99.99) - (1.0/99.99), p.z);
    return output;
}

MeshVertex sphereVS(float3 normal : POSITION, uint id : SV_InstanceID) {
    return projectVertex(sphereGeometry[id].xyz + sphereGeometry[id].w * normal, normal, id);
}

// Offscreen benchmark only. Preserve the normal color target and depth state.
float4 solidPS() : SV_TARGET {
    return float4(0.5, 0.5, 0.5, 1.0);
}

MeshVertex sharedVS(float3 position : POSITION, float3 normal : NORMAL, uint slot : BLENDINDICES) {
    return projectVertex(position, normal, slot);
}

MeshVertex importedVS(float3 position : POSITION, float3 normal : NORMAL, float3 geometric : NORMAL1,
                      uint slot : BLENDINDICES) {
    MeshVertex output = projectVertex(position, normal, slot);
    output.geometric = geometric;
    return output;
}

#ifdef BELCOUR
struct MetalFit { float4 red, green, blue; };
cbuffer MetalConstants : register(b2) { MetalFit fits[64]; };
Texture2D metalBasis : register(t8);
Texture2DArray metalIntegral : register(t9);

float3 weightedBasis(uint id, float3 basis) {
    return float3(dot(fits[id].red.xyz, basis), dot(fits[id].green.xyz, basis), dot(fits[id].blue.xyz, basis));
}

float3 metalReflectance(float3 base, float vh, uint id) {
    float3 basis = metalBasis.SampleLevel(lutSampler, float2((vh*999+0.5)/1000, 0.5), 0).xyz;
    return saturate(base + weightedBasis(id, basis));
}

// Replace just the metallic Schlick grazing term. The dielectric part is unchanged.
float3 integratedCorrection(uint id, float4 material, float3 uvLayer, float2 energy) {
    float3 basis = metalIntegral.SampleLevel(lutSampler, uvLayer, 0).xyz;
    float3 baseline = (1-material.rgb)*energy.y;
    float3 correction = clamp(weightedBasis(id, basis), -material.rgb*(energy.x+energy.y),
                              (1-material.rgb)*(energy.x+energy.y));
    return material.w * (correction - baseline);
}
#endif

float3 filteredSpecularIBL(float3 n, float3 wo, float nv, float roughness,
                           float4 material, float ior, uint id, uint sampleCount) {
    if (nv <= 0.0) return 0.0;

    const float clampedRoughness = clamp(roughness, 0.045, 1.0);
    const float alpha = clampedRoughness * clampedRoughness;
    const float alphaSquared = alpha * alpha;
    const float3 tangent = normalize(cross(abs(n.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0), n));
    const float3 bitangent = cross(n, tangent);
    const float3 localView = float3(dot(wo, tangent), dot(wo, bitangent), nv);
    const float3 stretchedView = normalize(float3(alpha * localView.xy, nv));
    const float stretchXY = dot(stretchedView.xy, stretchedView.xy);
    const float3 diskX = stretchXY > 0.0
        ? float3(-stretchedView.y, stretchedView.x, 0.0) * rsqrt(stretchXY) : float3(1.0, 0.0, 0.0);
    const float3 diskY = cross(stretchedView, diskX);
    const float diskBlend = 0.5 * (1.0 + stretchedView.z);
    const float smithView = sqrt(alphaSquared + (1.0 - alphaSquared) * nv * nv);

    uint mipWidth, mipHeight;
    environmentMips.GetDimensions(mipWidth, mipHeight);
    const float equatorTexelAngle = (2.0 * pi * pi) / (float(mipWidth) * float(mipHeight));
    float3 radiance = 0.0;
    [loop] for (uint i = 0; i < sampleCount; ++i) {
        const float radius = sqrt((i + 0.5) / sampleCount);
        const float phi = 2.0 * pi * (reversebits(i) * (1.0 / 4294967296.0));
        const float x = radius * cos(phi);
        const float y = lerp(sqrt(saturate(1.0 - x * x)), radius * sin(phi), diskBlend);
        // Heitz 2018: sample a projected disk, then undo the GGX stretch.
        const float3 stretchedNormal = x * diskX + y * diskY + sqrt(saturate(1.0 - x*x - y*y)) * stretchedView;
        const float3 h = normalize(float3(alpha * stretchedNormal.xy, max(0.0, stretchedNormal.z)));
        const float vh = saturate(dot(localView, h));
        const float3 localLight = reflect(-localView, h);
        const float nl = saturate(localLight.z);
        if (nl <= 0.0) continue;

        const float3 direction = localLight.x * tangent + localLight.y * bitangent + localLight.z * n;
        // GGX VNDF PDF in light-direction solid angle, including the reflection Jacobian.
        const float pdf = ggxDistribution(saturate(h.z), alphaSquared) / (2.0 * (nv + smithView));
        const float3 environmentDirection = toEnvironment(direction);
        const float latitudeScale = max(0.02, sqrt(saturate(1.0 - environmentDirection.y * environmentDirection.y)));
        const float texelAngle = equatorTexelAngle * latitudeScale;
        // Kﾅ冓vﾃ｡nek and Colbert 2008: use a wider footprint for lower-probability samples.
        const float lod = max(0.0, 0.5 * log2(4.0 / (sampleCount * pdf * texelAngle)) + rasterSettings.z);
        const float3 light = environmentMips.SampleLevel(environmentMipSampler, skyUV(environmentDirection), lod).rgb;
#ifdef BELCOUR
        const float3 metal = metalReflectance(material.rgb, vh, id);
#else
        const float3 metal = lerp(material.rgb, 1.0, schlickGrazing(vh));
#endif
        const float3 fresnel = lerp(dielectricFresnel(vh, ior), metal, material.w);
        // The GGX distribution cancels in BRDF * NdotL / PDF.
        const float weight = 2.0 * smithVisibility(nl, nv, alphaSquared) * nl * (nv + smithView);
        radiance += light * fresnel * weight;
    }
    return radiance / sampleCount;
}

float3 multiscatterTint(float3 base, float averageEnergy, uint id) {
#ifdef TRACE_MESH
    return float3(multiscatterFromAverageFresnel(meshAverageFresnel.r, averageEnergy),
                  multiscatterFromAverageFresnel(meshAverageFresnel.g, averageEnergy),
                  multiscatterFromAverageFresnel(meshAverageFresnel.b, averageEnergy));
#elif defined(BELCOUR)
    return float3(multiscatterFromAverageFresnel(fits[id].red.w, averageEnergy),
                  multiscatterFromAverageFresnel(fits[id].green.w, averageEnergy),
                  multiscatterFromAverageFresnel(fits[id].blue.w, averageEnergy));
#else
    return float3(multiscatterFresnel(base.r, averageEnergy),
                  multiscatterFresnel(base.g, averageEnergy),
                  multiscatterFresnel(base.b, averageEnergy));
#endif
}

float3 sampleSpecularPrefilter(float3 direction, float level) {
    const float2 uv = skyUV(toEnvironment(direction));
    const float low = floor(level);
    const float3 sharp = low == 0 ? sampleSky(direction)
        : indirectSpecular.SampleLevel(skySampler, float3(uv, low-1), 0).rgb;
    const float3 blurred = indirectSpecular.SampleLevel(skySampler, float3(uv, min(low,7)), 0).rgb;
    return lerp(sharp, blurred, frac(level));
}

float3 multilobeSpecularIBL(float3 n, float3 wo, float nv, float roughness, float3 f0, float4 material, uint id) {
    const float3 viewPlane = wo - nv * n;
    const float sinView = length(viewPlane);
    const float3 tangent = sinView > 1e-5 ? viewPlane / sinView
        : normalize(cross(n, abs(n.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0)));
    const float3 bitangent = cross(n, tangent);
    const uint lobeCount = (uint)rasterSettings.w;
    // The LUT stores two layers per lobe, with the 1-, 2-, 4-, and 8-lobe fits packed in order.
    const uint firstLayer = 2 * (lobeCount - 1);
    float3 result = 0.0;
    [loop] for (uint i = 0; i < lobeCount; ++i) {
        const uint layer = firstLayer + 2*i;
        const float4 lobe = specularLobeLut.SampleLevel(lutSampler, float3(nv, roughness, layer), 0);
        const float2 energy = specularLobeLut.SampleLevel(lutSampler, float3(nv, roughness, layer+1), 0).xy;
        const float3 direction = normalize(lobe.x*tangent + lobe.y*bitangent + lobe.z*n);
        float3 weight = f0*energy.x + energy.y;
#ifdef BELCOUR
        weight += integratedCorrection(id, material, float3(nv, roughness, lobeCount+i), energy);
#endif
        result += sampleSpecularPrefilter(direction, lobe.w) * weight;
    }
    return result;
}

float2 sampleDielectricAlbedo(float cosine, float roughness, float ior) {
    const float slice = clamp((ior - 1.0) * 8.0, 0.0, 16.0);
    const float low = floor(slice);
    const float2 uv = float2(cosine, clamp(roughness, 0.045, 1.0));
    const float2 a = dielectricAlbedoLut.SampleLevel(lutSampler, float3(uv, low), 0).xy;
    if (slice == low) return a;
    const float2 b = dielectricAlbedoLut.SampleLevel(lutSampler, float3(uv, low + 1.0), 0).xy;
    return lerp(a, b, slice - low);
}

#ifdef FACE_BUFFER
StructuredBuffer<float3> faceNormals : register(t11);
#ifdef REFLECTION
struct Surface { float4 geometry : SV_Target0; float3 base : SV_Target1; float3 ibl : SV_Target2; };
Surface spherePS(MeshVertex input, uint faceIndex : SV_PrimitiveID) {
#else
float4 spherePS(MeshVertex input, uint faceIndex : SV_PrimitiveID) : SV_TARGET {
#endif
    input.geometric = faceNormals[faceIndex];
#else
float4 spherePS(MeshVertex input) : SV_TARGET {
#endif
    float3 n = normalize(input.normal);
    float3 wo = normalize(cameraPosition.xyz - input.world);
    float3 ng = n;
    if (any(input.geometric != 0)) {
        float side = dot(input.geometric,wo) < 0 ? -1 : 1;
        ng = side * input.geometric;
        n = dot(n,wo) * side > 0 ? side * n : ng;
    }
    float4 material = input.material;
    float roughness = input.surface.x;
    float ior = input.surface.y;
    uint mask = (uint)directIlluminance.w;
    float3 direct = 0;
    float3 wi = directDirection.xyz;
    float cosine = saturate(dot(n,wi));
    float nv = saturate(dot(n,wo));
    const float2 outgoingAlbedo = material.w < 1.0 ? sampleDielectricAlbedo(nv, roughness, ior) : 0.0;
    if ((mask & 3u) != 0 && cosine > 0 && nv > 0 && dot(ng,wi) > 0) {
        bool blocked = false;
        [branch] if ((mask & 16u) != 0) {
            [loop] for (uint i = 0; i < (uint)sceneInfo.x; ++i) {
                if (i == input.id) continue;
                float3 delta = sphereGeometry[i].xyz - input.world;
                float along = dot(delta,wi);
                blocked = blocked || (along > 0 && dot(delta,delta)-along*along
                                      < sphereGeometry[i].w*sphereGeometry[i].w);
            }
        }
        if (!blocked) {
            float3 h = normalize(wi + wo);
            float vh = saturate(dot(wi, h));
#ifdef BELCOUR
            float3 conductor = metalReflectance(material.rgb, vh, input.id);
            float3 conductorGrazing = (conductor-material.rgb) / max(1-material.rgb, 1e-7);
#else
            float conductorGrazing = schlickGrazing(vh);
#endif
            float dielectric = dielectricFresnel(vh, ior);
            float3 brdf = 0;
            if ((mask & 1u) != 0 && material.w < 1.0) {
                const float incidentAlbedo = sampleDielectricAlbedo(cosine, roughness, ior).x;
                brdf = material.rgb * (1.0 - material.w) *
                    layeredDiffuseWeight(incidentAlbedo, outgoingAlbedo.x, outgoingAlbedo.y);
            }
            if ((mask & 2u) != 0) {
                float alpha = clamp(roughness, 0.045, 1);
                alpha *= alpha;
                float alphaSquared = alpha * alpha;
                float nh = saturate(dot(n, h));
                uint debugMask = (uint)directDirection.w;
                float distribution = (debugMask & 8u) != 0 ? 1.0 : ggxDistribution(nh, alphaSquared);
                float visibility = 1.0;
                if ((debugMask & 16u) == 0) {
                    const bool useG = (debugMask & 32u) == 0;
                    const bool useDenominator = (debugMask & 64u) == 0;
                    const float denominator = 4.0 * cosine * nv;
                    if (useG) {
                        visibility = smithVisibility(cosine, nv, alphaSquared);
                        if (!useDenominator) visibility *= denominator;
                    } else if (useDenominator) {
                        visibility = 1.0 / denominator;
                    }
                }
                float scale = distribution * visibility;
                uint fresnelMask = debugMask & 7u;
                const float dielectricFresnel0 = dielectricF0(ior);
                const float dielectricWeight = dielectricGrazing(dielectric, dielectricFresnel0);
                const float3 grazing = lerp(dielectricWeight, conductorGrazing, material.w);
                const float3 normalFresnel = lerp((1.0 - dielectricWeight) * dielectricFresnel0,
                                                (1.0 - conductorGrazing) * material.rgb, material.w);
                float3 f = ((fresnelMask & 1u) != 0 ? normalFresnel : 0)
                         + ((fresnelMask & 2u) != 0 ? grazing : 0);
#ifdef BELCOUR
                if ((fresnelMask & 3u) == 3u) f = lerp(dielectric, conductor, material.w);
#endif
                if (fresnelMask == 0) f = 1.0;
                brdf += scale * f;
                if (debugMask == 7u && material.w > 0.0) {
                    float r = clamp(roughness, 0.045, 1.0);
                    float2 incident = brdfLut.SampleLevel(lutSampler, float2(cosine, r), 0).xy;
                    float4 outgoing = brdfLut.SampleLevel(lutSampler, float2(nv, r), 0);
                    float compensation = multiscatterBrdf(saturate(incident.x + incident.y),
                                                           saturate(outgoing.x + outgoing.y), outgoing.w);
                    brdf += material.w * compensation * multiscatterTint(material.rgb, outgoing.w, input.id);
                }
            }
            direct = brdf * directIlluminance.rgb * cosine;
            [branch] if ((mask & 32u) != 0) direct *= meshVisibility(input.world, ng, saturate(dot(ng,wi)));
        }
    }
#ifndef REFLECTION
    if ((mask & 12u) == 0) return display(direct);
#endif
    float3 f0 = lerp(dielectricF0(ior),material.rgb,material.w);
    // The prefiltered modes integrate the Schlick basis stored in the LUT.
    float4 lut = brdfLut.SampleLevel(lutSampler,float2(nv,roughness),0);
    float3 response = f0 * lut.x + lut.y;
    float3 irradianceOverPi = indirectDiffuse.SampleLevel(skySampler,skyUV(toEnvironment(n)),0).rgb;
    // Cosine-convolved IBL approximates the direction-dependent incident
    // transmission by its hemispherical average, canceling the normalization.
    float3 diffuse = irradianceOverPi * material.rgb * (1-material.w) * (1.0 - outgoingAlbedo.x);
    if ((mask & 4u) != 0) direct += diffuse;
#ifndef REFLECTION
    if ((mask & 8u) == 0) return display(direct);
#endif
    // Approximate hemispherical integration of the incident energy term with
    // its cosine-weighted average when using prefiltered environment lighting.
    if (material.w > 0.0 && 1.0 - lut.w > 0.0001) {
#ifdef REFLECTION
        if (sceneInfo.y == 0)
#endif
            direct += irradianceOverPi * material.w * (1.0 - saturate(lut.x + lut.y)) *
                      multiscatterTint(material.rgb, lut.w, input.id);
    }
#ifndef REFLECTION
    [branch] if (rasterSettings.y > 0.0) {
        return display(direct + filteredSpecularIBL(n, wo, nv, roughness, material, ior, input.id, (uint)rasterSettings.y));
    }
#ifdef BELCOUR
    if (material.w > 0) response += integratedCorrection(input.id, material, float3(nv,roughness,0), lut.xy);
#endif
#endif
    // Frostbite's dominant direction approximation uses GGX alpha.
    const float alpha = roughness * roughness;
    const float smoothness = 1.0 - alpha;
    const float mirrorWeight = smoothness * (sqrt(smoothness) + alpha);
    const float3 reflectionDirection = normalize(lerp(n, reflect(-wo, n), mirrorWeight));
#ifdef REFLECTION
    Surface o;
    // Store view-space depth explicitly for both ray origins and history reprojection.
    float3 forward = float3(rotation.x * rotation.w, rotation.z, rotation.y * rotation.w);
    o.geometry = float4(n, dot(input.world - cameraPosition.xyz, forward));
    o.base = direct;
    o.ibl = sceneInfo.y != 0 ? 0 : sampleSpecularPrefilter(reflectionDirection, roughness*8)*response;
    return o;
#else
    [branch] if (rasterSettings.x == 3.0) {
        // Near normal incidence the fitted lobes have no stable azimuth. Blend to
        // the rotationally symmetric prefilter there and for near-mirror materials.
        const float lobeWeight = smoothstep(0.15, 0.45, roughness) * (1.0 - smoothstep(0.75, 0.98, nv));
        [branch] if (lobeWeight >= 1.0) {
            return display(direct + multilobeSpecularIBL(n, wo, nv, roughness, f0, material, input.id));
        }
        const float3 splitSum = sampleSpecularPrefilter(reflectionDirection, roughness * 8) * response;
        [branch] if (lobeWeight > 0.0) {
            return display(direct + lerp(splitSum, multilobeSpecularIBL(n, wo, nv, roughness, f0, material, input.id), lobeWeight));
        }
        return display(direct + splitSum);
    }
    return display(direct + sampleSpecularPrefilter(reflectionDirection, roughness * 8) * response);
#endif
}
Texture2D<float4> geom : register(t12);
Texture2D<float3> baseColorBuffer : register(t13);
Texture2D<float3> specBuffer : register(t14);
Texture2D<float4> traced : register(t15);
Texture2D<float4> filtered : register(t16);
Texture2D<float4> history : register(t17);
Texture2D<float4> previousGeometry : register(t18);
cbuffer Trace : register(b4) {
    uint frameId;
    float3 previousEye;
    float4 previousRotation;
    float2 previousScale;
    float2 screenSize;
    float2 gridSize;
};

int2 surfacePixel(int2 cell) {
    return int2((cell + .5) * (screenSize / gridSize));
}

float3 viewSpace(float3 v) {
    float sy = rotation.x, cy = rotation.y, sp = rotation.z, cp = rotation.w;
    return float3(dot(v, float3(cy, 0, -sy)), dot(v, float3(-sy * sp, cp, -cy * sp)),
                  dot(v, float3(sy * cp, sp, cy * cp)));
}
float3 eyePosition(float2 uv, float z) { return float3((uv * float2(2, -2) + float2(-1, 1)) * rayScale, 1) * z; }
#ifdef TRACE_MESH
struct MeshNode { float3 low, high; uint start, count, right; };
struct MeshPoint { float3 position, normal; uint slot; };
StructuredBuffer<MeshNode> nodes : register(t19);
StructuredBuffer<uint> indices : register(t20);
StructuredBuffer<MeshPoint> points : register(t21);

// Same median-split tree and triangle order as Mesh::intersect.
bool intersectMesh(float3 origin, float3 dir, out float distance, out float3 normal, out float3 face) {
    float3 invDir = float3(dir.x == 0 ? 1e30 : rcp(dir.x),
                           dir.y == 0 ? 1e30 : rcp(dir.y),
                           dir.z == 0 ? 1e30 : rcp(dir.z));
    distance = 1e30;
    normal = face = 0;
    uint stack[34];
    uint top = 1;
    stack[0] = 0;
    [loop] while (top > 0) {
        uint index = stack[--top];
        MeshNode node = nodes[index];
        float3 a = (node.low - origin) * invDir;
        float3 b = (node.high - origin) * invDir;
        float3 lo = min(a, b), hi = max(a, b);
        if (max(max(lo.x, lo.y), max(lo.z, 0)) > min(min(hi.x, hi.y), min(hi.z, distance)))
            continue;
        if (node.right != 0) {
            stack[top++] = node.right;
            stack[top++] = index + 1;
            continue;
        }
        [loop] for (uint i = node.start; i < node.start + node.count; ++i) {
            MeshPoint p0 = points[indices[3*i]];
            MeshPoint p1 = points[indices[3*i+1]];
            MeshPoint p2 = points[indices[3*i+2]];
            float3 e = p1.position - p0.position, f = p2.position - p0.position;
            float3 s = origin - p0.position, p = cross(dir, f);
            float det = dot(e, p);
            if (det == 0) continue;
            float u = dot(s, p) / det;
            if (u < 0 || u > 1) continue;
            float3 q = cross(s, e);
            float v = dot(dir, q) / det;
            if (v < 0 || u + v > 1) continue;
            float t = dot(f, q) / det;
            if (t <= 0 || t >= distance) continue;
            distance = t;
            float side = det > 0 ? 1 : -1;
            float3 ns = side * ((1-u-v)*p0.normal + u*p1.normal + v*p2.normal);
            face = normalize(side * cross(e, f));
            normal = dot(ns, dir) < 0 ? normalize(ns) : face;
        }
    }
    return distance < 1e30;
}
#endif

float3 reflectionFresnel(float3 color, float cosine) {
#ifdef TRACE_MESH
    return float3(conductorFresnel(cosine, meshEta.r, meshK.r),
                  conductorFresnel(cosine, meshEta.g, meshK.g),
                  conductorFresnel(cosine, meshEta.b, meshK.b));
#else
    return lerp(color, 1, schlickGrazing(cosine));
#endif
}

// Projected GGX visible normals. Return BRDF * cosine / directional PDF.
float3 sampleReflection(float3 n, float3 wo, float nv, float alpha, float alphaSquared,
                        float3 color, uint seed, out float3 dir) {
    dir = 0;
    const float3 tangent = normalize(cross(abs(n.y) < 0.99 ? float3(0, 1, 0) : float3(1, 0, 0), n));
    const float3 bitangent = cross(n, tangent);
    const float3 localView = float3(dot(wo, tangent), dot(wo, bitangent), nv);
    const float3 stretchedView = normalize(float3(alpha * localView.xy, nv));
    const float stretchXY = dot(stretchedView.xy, stretchedView.xy);
    const float3 diskX =
        stretchXY > 0.0 ? float3(-stretchedView.y, stretchedView.x, 0.0) * rsqrt(stretchXY) : float3(1.0, 0.0, 0.0);
    const float3 diskY = cross(stretchedView, diskX);
    const float diskBlend = 0.5 * (1.0 + stretchedView.z);
    const float smithView = sqrt(alphaSquared + (1.0 - alphaSquared) * nv * nv);

    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16;
    float radius = sqrt(((seed & 65535u) + .5) / 65536.0), phi = 2 * pi * ((seed >> 16) + .5) / 65536.0;
    const float x = radius * cos(phi);
    const float y = lerp(sqrt(saturate(1.0 - x * x)), radius * sin(phi), diskBlend);
    // Heitz 2018: sample a projected disk, then undo the GGX stretch.
    const float3 stretchedNormal = x * diskX + y * diskY + sqrt(saturate(1.0 - x * x - y * y)) * stretchedView;
    const float3 h = normalize(float3(alpha * stretchedNormal.xy, max(0.0, stretchedNormal.z)));
    const float vh = saturate(dot(localView, h));
    const float3 localLight = reflect(-localView, h);
    const float nl = saturate(localLight.z);

    if (nl <= 0)
        return 0;
    dir = localLight.x * tangent + localLight.y * bitangent + localLight.z * n;
    float3 weight = 2 * smithVisibility(nl, nv, alphaSquared) * nl * (nv + smithView)
                  * reflectionFresnel(color, vh);
#ifdef TRACE_MESH
    float4 outgoing = brdfLut.SampleLevel(lutSampler, float2(nv, sqrt(alpha)), 0);
    float2 incident = brdfLut.SampleLevel(lutSampler, float2(nl, sqrt(alpha)), 0).xy;
    float ms = multiscatterBrdf(saturate(incident.x + incident.y), saturate(outgoing.x + outgoing.y), outgoing.w);
    float inversePdf = 2 * (nv + smithView) / ggxDistribution(saturate(h.z), alphaSquared);
    weight += multiscatterTint(color, outgoing.w, 0) * ms * nl * inversePdf;
#endif
    return weight;
}

float3 reflectedDirect(float3 hn, float3 dir, float3 color, float roughness) {
    float clampedRoughness = clamp(roughness, 0.045, 1.0);
    float3 wi = directDirection.xyz;
    float3 halfway = (wi - dir) * rsqrt(max(1e-8, dot(wi - dir, wi - dir)));
    float cosine = saturate(dot(hn, wi));
    float3 f = reflectionFresnel(color, saturate(dot(wi, halfway)));
    float3 l =
        f *
        specularReflectionScale(roughness, cosine, max(.001, dot(hn, -dir)), saturate(dot(hn, halfway))) *
        cosine * directIlluminance.rgb;
    float hitNv = saturate(dot(hn, -dir));
    float4 hitLut = brdfLut.SampleLevel(lutSampler, float2(hitNv, roughness), 0);
    float hitEnergy = saturate(hitLut.x + hitLut.y);
    float3 tint = multiscatterTint(color, hitLut.w, 0);
    float2 incident = brdfLut.SampleLevel(lutSampler, float2(cosine, clampedRoughness), 0).xy;
    l += tint * multiscatterBrdf(saturate(incident.x + incident.y), hitEnergy, hitLut.w)
        * cosine * directIlluminance.rgb;
    return l;
}

// Alpha replaces Split-Sum on SSR hits, or on every sample for full mesh transport.
float4 tracePS(Vertex input) : SV_TARGET {
    int2 pixel = surfacePixel(int2(input.position.xy));
    float4 g = geom.Load(int3(pixel, 0));
    if (g.w <= 0)
        return 0;
    float2 uv = (pixel + .5) / screenSize;
    float3 wo = -viewRay(uv), n = normalize(g.xyz);
    float nv = saturate(dot(wo, n));
    float roughness = sphereRoughness[0].x;
    float3 color = sphereMaterial[0].rgb;
    if (nv <= 0)
        return 0;
    const float clampedRoughness = clamp(roughness, 0.045, 1.0);
    const float alpha = clampedRoughness * clampedRoughness;
    const float alphaSquared = alpha * alpha;
    uint seed = (pixel.x + pixel.y * uint(screenSize.x)) ^ ((frameId + 1) * 0x9e3779b9u);
    float3 p = eyePosition(uv, g.w);
    float3 surface = cameraPosition.xyz - wo * length(p);
    float3 hitPoint, hn;
#ifdef TRACE_MESH
    // Cover half-precision depth error at the rasterized point. Subsequent
    // intersections use full precision and an oriented geometric normal.
    float3 face = n;
    float3 origin = surface + n * (0.0001 + length(p) * nv * 0.0005);
    float3 radiance = 0, throughput = 1;
    [loop] for (uint bounce = 0; bounce < 8; ++bounce) {
        float3 dir;
        throughput *= sampleReflection(n, wo, nv, alpha, alphaSquared, color, seed + bounce * 0x85ebca6bu, dir);
        if (dot(dir, face) <= 0) break;
        float distance;
        if (!intersectMesh(origin, dir, distance, hn, face)) {
            radiance += throughput * sampleSky(dir);
            break;
        }
        origin += distance * dir + face * 0.0001;
        float3 wi = directDirection.xyz;
        if (dot(face, wi) > 0 && dot(hn, wi) > 0) {
            float blocker;
            float3 unusedNormal, unusedFace;
            if ((uint(directIlluminance.w) & 32u) == 0 ||
                !intersectMesh(origin, wi, blocker, unusedNormal, unusedFace))
                radiance += throughput * reflectedDirect(hn, dir, color, roughness);
        }
        n = hn;
        wo = -dir;
        nv = saturate(dot(n, wo));
        if (nv <= 0) break;
    }
    return float4(min(radiance, 65504), 1);
#else
    float3 dir;
    float3 weight = sampleReflection(n, wo, nv, alpha, alphaSquared, color, seed, dir);
    if (dot(dir, dir) == 0) return 0;
    bool found = false;
    hn = hitPoint = 0;
    float3 d = viewSpace(dir);

    float pixelSize = g.w * rayScale.y * 2 / screenSize.y;
    float t = 1.5 * pixelSize;
    float stepSize = pixelSize;
    float prev = t;
    bool behind = false;
    // A ray can emerge from behind a foreground surface. Refine either
    // crossing, then test the depth and facing of the sampled surface.
    [loop] for (int i = 0; i < 48; i++) {
        float3 q = p + t * d;
        if (q.z <= 0.01)
            break;
        float2 st = .5 + q.xy * float2(.5, -.5) / (rayScale * q.z);
        if (any(st <= 0) || any(st >= 1))
            break;
        int2 coord = int2(st * screenSize);
        float z = geom.Load(int3(coord, 0)).w;
        bool wasBehind = behind;
        behind = z > 0 && q.z >= z;
        if (z > 0 && behind != wasBehind) {
            float lo = prev, hi = t;
            [unroll] for (int j = 0; j < 4; j++) {
                float mid = .5 * (lo + hi);
                float3 u = p + d * mid;
                float2 xy = .5 + u.xy * float2(.5, -.5) / (rayScale * u.z);
                float test = geom.Load(int3(int2(xy * screenSize), 0)).w;
                if ((test > 0 && u.z >= test) != wasBehind)
                    hi = mid;
                else
                    lo = mid;
            }
            hi = wasBehind ? lo : hi;
            q = p + hi * d;
            st = .5 + q.xy * float2(.5, -.5) / (rayScale * q.z);
            float4 hit = geom.Load(int3(int2(st * screenSize), 0));
            if (hit.w > 0 && abs(hit.w - q.z) < 2 * pixelSize && dot(hit.xyz, -dir) > 0.01) {
                hn = normalize(hit.xyz);
                hitPoint = surface + hi * dir;
                found = true;
                break;
            }
        }
        prev = t;
        t += stepSize;
        stepSize *= 1.09;
    }
    if (!found) return 0;

    float3 l = reflectedDirect(hn, dir, color, roughness);
    float cosine = saturate(dot(hn, directDirection.xyz));
    float hitNv = saturate(dot(hn, -dir));
    float4 hitLut = brdfLut.SampleLevel(lutSampler, float2(hitNv, roughness), 0);
    float hitEnergy = saturate(hitLut.x + hitLut.y);
    float3 tint = multiscatterTint(color, hitLut.w, 0);
    if ((uint(directIlluminance.w) & 32u) != 0)
        l *= meshVisibility(hitPoint, hn, cosine);
    float smoothness = 1 - roughness * roughness;
    float3 dominant = normalize(lerp(hn, reflect(dir, hn), smoothness * (sqrt(smoothness) + 1 - smoothness)));
    l += sampleSpecularPrefilter(dominant, roughness * 8) * (color * hitLut.x + hitLut.y);
    l += indirectDiffuse.SampleLevel(skySampler, skyUV(toEnvironment(hn)), 0).rgb * (1 - hitEnergy) * tint;
    return float4(min(l * weight, 65504), 1);
#endif
}
struct Result {
    float4 reflection : SV_Target0;
    float4 surface : SV_Target1;
};
Result filterPS(Vertex input) {
    Result result = (Result)0;
    int2 xy = int2(input.position.xy);
    int2 center = surfacePixel(xy);
    float4 g = geom.Load(int3(center, 0));
    if (g.w == 0)
        return result;
    float4 total = 0;
    float sum = 0;
    [unroll] for (int y = -2; y <= 2; y++)[unroll] for (int x = -2; x <= 2; x++) {
        int2 at = xy + int2(x, y);
        if (any(at < 0) || any(at >= int2(gridSize)))
            continue;
        float4 other = geom.Load(int3(surfacePixel(at), 0));
        float w = exp2(-.5 * (x * x + y * y) - 60 * abs(g.w - other.w) - 32 * saturate(1 - dot(g.xyz, other.xyz)));
        total += w * traced.Load(int3(at, 0));
        sum += w;
    }
    result.surface = g;
    result.reflection = total / max(sum, .0001);
    if (frameId == 0)
        return result;
    float2 uv = (center + .5) / screenSize;
    // Reproject the primary surface and reject disocclusions before accumulating.
    float3 world = cameraPosition.xyz + viewRay(uv) * length(eyePosition(uv, g.w));
    float3 delta = world - previousEye;
    float sy = previousRotation.x, cy = previousRotation.y, sp = previousRotation.z, cp = previousRotation.w;
    float3 v = float3(dot(delta, float3(cy, 0, -sy)), dot(delta, float3(-sy * sp, cp, -cy * sp)),
                      dot(delta, float3(sy * cp, sp, cy * cp)));
    if (v.z <= 0.01)
        return result;
    float2 st = .5 + v.xy * float2(.5, -.5) / (previousScale * v.z);
    if (any(st <= 0) || any(st >= 1))
        return result;
    int2 oldPixel = int2(st * gridSize);
    float4 old = previousGeometry.Load(int3(oldPixel, 0));
    if (abs(old.w - v.z) < .006 * v.z && dot(old.xyz, g.xyz) > .96) {
        float4 previous = history.Load(int3(oldPixel, 0));
        float motion = length(cameraPosition.xyz - previousEye);
        float keep = min(frameId / (frameId + 1.0), lerp(.94, .65, saturate(motion * 6)));
        result.reflection = lerp(result.reflection, previous, keep);
    }
    return result;
}
float4 resolvePS(Vertex input) : SV_TARGET {
    int3 coord = int3(int2(input.uv * screenSize), 0);
    if (geom.Load(coord).w == 0)
        discard;
    uint width, height;
    filtered.GetDimensions(width, height);
    float2 gridCoord = clamp(input.uv * gridSize, .5, gridSize - .5);
    float4 r = filtered.SampleLevel(lutSampler, gridCoord / float2(width, height), 0);
    return display(baseColorBuffer.Load(coord) + (1 - r.w) * specBuffer.Load(coord) + r.xyz);
}
