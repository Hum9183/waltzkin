#include "brdf.hlsli"
Texture2D sky : register(t0);
Texture2D sphere : register(t1);
SamplerState skySampler : register(s0);
Texture2D indirectDiffuse : register(t2);
Texture2DArray indirectSpecular : register(t3);
Texture2D brdfLut : register(t4);
SamplerState lutSampler : register(s1);
cbuffer View : register(b0) {
    float4 rotation;
    float exposure;
    float showSphere;
    float softClip;
    float knee;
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
float2 skyUV(float3 dir) {
    float2 uv = float2(0.5 + atan2(dir.x,dir.z)/6.283185307,
                       acos(clamp(dir.y,-1,1))/3.141592654);
    return uv;
}
float3 sampleSky(float3 dir) {
    return sky.SampleLevel(skySampler, skyUV(dir), 0).rgb;
}
float3 viewRay(float2 uv) {
    float2 p = uv * float2(2,-2) + float2(-1,1);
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
        if (overlay.a > 0.5) return display(overlay.rgb);
    }
    return display(sampleSky(viewRay(input.uv)));
}

cbuffer Scene : register(b1) {
    float4 cameraPosition;
    float4 directDirection;
    float4 directIlluminance;
    float4 sphereGeometry[12];
    float4 sphereMaterial[12];
    float4 sphereRoughness[12];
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
    [unroll] for (uint i = 0; i < 12; ++i) {
        if (i != selected && sphereDistance(ray, sphereGeometry[i]) < outlineDistance) discard;
    }
    return float4(1, 0.55, 0.10, 1);
}

struct MeshVertex {
    float4 position : SV_POSITION;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    nointerpolation uint id : TEXCOORD2;
    nointerpolation float4 material : TEXCOORD3;
    nointerpolation float2 surface : TEXCOORD4;
};

MeshVertex sphereVS(float3 normal : POSITION, uint id : SV_InstanceID) {
    MeshVertex output;
    output.world = sphereGeometry[id].xyz + sphereGeometry[id].w * normal;
    output.normal = normal;
    output.id = id;
    output.material = sphereMaterial[id];
    output.surface = sphereRoughness[id].xy;
    float sy = rotation.x, cy = rotation.y, sp = rotation.z, cp = rotation.w;
    float3 delta = output.world - cameraPosition.xyz;
    float3 p = float3(dot(delta,float3(cy,0,-sy)),
                      dot(delta,float3(-sy*sp,cp,-cy*sp)),
                      dot(delta,float3(sy*cp,sp,cy*cp)));
    output.position = float4(p.xy, p.z * (100.0/99.99) - (1.0/99.99), p.z);
    return output;
}

float4 spherePS(MeshVertex input) : SV_TARGET {
    float3 n = normalize(input.normal);
    float3 wo = normalize(cameraPosition.xyz - input.world);
    float4 material = input.material;
    float roughness = input.surface.x;
    float ior = input.surface.y;
    uint mask = (uint)directIlluminance.w;
    float3 direct = 0;
    float3 wi = directDirection.xyz;
    float cosine = saturate(dot(n,wi));
    float nv = saturate(dot(n,wo));
    if ((mask & 3u) != 0 && cosine > 0 && nv > 0) {
        bool blocked = false;
        [unroll] for (uint i = 0; i < 12; ++i) {
            if (i == input.id) continue;
            float3 delta = sphereGeometry[i].xyz - input.world;
            float along = dot(delta,wi);
            blocked = blocked || (along > 0 && dot(delta,delta)-along*along
                                  < sphereGeometry[i].w*sphereGeometry[i].w);
        }
        if (!blocked) {
            float m = 1 - saturate(dot(wi, normalize(wi + wo)));
            float grazing = m*m*m*m*m;
            float3 diffuseBrdf = float3(evaluateDiffuseChannel(material.r, material.w, ior, grazing),
                                        evaluateDiffuseChannel(material.g, material.w, ior, grazing),
                                        evaluateDiffuseChannel(material.b, material.w, ior, grazing));
            float3 brdf = (mask & 1u) != 0 ? diffuseBrdf : 0;
            if ((mask & 2u) != 0) {
                float alpha = clamp(roughness, 0.045, 1);
                alpha *= alpha;
                float alphaSquared = alpha * alpha;
                float nh = saturate(dot(n, normalize(wi + wo)));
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
                float3 f0 = lerp(dielectricF0(ior), material.rgb, material.w);
                uint fresnelMask = debugMask & 7u;
                float3 f = ((fresnelMask & 1u) != 0 ? (1-grazing)*f0 : 0)
                         + ((fresnelMask & 2u) != 0 ? grazing : 0);
                if (fresnelMask == 0) f = 1.0;
                brdf += scale * f;
            }
            direct = brdf * directIlluminance.rgb * cosine;
        }
    }
    if ((mask & 12u) == 0) return display(direct);
    float3 f0 = lerp(dielectricF0(ior),material.rgb,material.w);
    float3 lut = brdfLut.SampleLevel(lutSampler,float2(nv,roughness),0).rgb;
    float3 response = f0 * lut.x + lut.y;
    float3 diffuse = indirectDiffuse.SampleLevel(skySampler,skyUV(n),0).rgb
                   * material.rgb * (1-material.w) * (1-f0) * (1-lut.z);
    if ((mask & 4u) != 0) direct += diffuse;
    if ((mask & 8u) == 0) return display(direct);
    float2 uv = skyUV(reflect(-wo,n));
    float level = roughness * 8;
    float low = floor(level);
    float3 sharp = low == 0 ? sampleSky(reflect(-wo,n))
        : indirectSpecular.SampleLevel(skySampler,float3(uv,low-1),0).rgb;
    float3 blurred = indirectSpecular.SampleLevel(skySampler,float3(uv,min(low,7)),0).rgb;
    return display(direct + lerp(sharp,blurred,frac(level))*response);
}
