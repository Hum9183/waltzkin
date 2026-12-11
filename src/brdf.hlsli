#ifndef WALTZKIN_BRDF_HLSLI
#define WALTZKIN_BRDF_HLSLI

static const float pi = 3.14159265358979323846f;

float ggxDistribution(float nDotH, float alphaSquared)
{
    const float cosSquared = nDotH * nDotH;
    const float denominator = (1.0f - cosSquared) + alphaSquared * cosSquared;
    return alphaSquared / (pi * denominator * denominator);
}

// Height-correlated Smith G divided by 4 * (N dot wi) * (N dot wo).
float smithVisibility(float nDotI, float nDotO, float alphaSquared)
{
    const float i = sqrt(alphaSquared + (1.0f - alphaSquared) * nDotI * nDotI);
    const float o = sqrt(alphaSquared + (1.0f - alphaSquared) * nDotO * nDotO);
    return 0.5f / (nDotO * i + nDotI * o);
}

float dielectricF0(float ior)
{
    const float ratio = (ior - 1.0f) / (ior + 1.0f);
    return ratio * ratio;
}

// Unpolarized Fresnel reflectance at an air–dielectric interface.
float dielectricFresnel(float cosine, float ior)
{
    if (ior == 1.0f) return 0.0f;
    const float sinTransmittedSquared = (1.0f - cosine * cosine) / (ior * ior);
    if (sinTransmittedSquared >= 1.0f) return 1.0f;
    const float transmitted = sqrt(1.0f - sinTransmittedSquared);
    const float rs = (cosine - ior * transmitted) / (cosine + ior * transmitted);
    const float rp = (ior * cosine - transmitted) / (ior * cosine + transmitted);
    return 0.5f * (rs * rs + rp * rp);
}

float schlickGrazing(float cosine)
{
    const float m = 1.0f - cosine;
    return m * m * m * m * m;
}

// Preserve the two debug components: F0 * (1 - grazing) and grazing.
float dielectricGrazing(float fresnel, float f0)
{
    return clamp((fresnel - f0) / (1.0f - f0), 0.0f, 1.0f);
}

// Average Fresnel and energy compensation from Kulla/Conty and Hill.
float multiscatterFresnel(float f0, float averageEnergy)
{
    const float averageFresnel = f0 + (1.0f - f0) / 21.0f;
    return averageFresnel * averageFresnel * averageEnergy /
           (1.0f - averageFresnel * (1.0f - averageEnergy));
}

// Kulla–Conty compensation for energy lost by single-scatter GGX.
float multiscatterBrdf(float incidentEnergy, float outgoingEnergy, float averageEnergy)
{
    const float missing = 1.0f - averageEnergy;
    return missing > 0.0001f
        ? (1.0f - incidentEnergy) * (1.0f - outgoingEnergy) / (pi * missing)
        : 0.0f;
}

// Kelemen–Szirmay-Kalos, Eq. 8. The inputs are directional albedos of the
// specular layer and its cosine-weighted hemispherical average.
float layeredDiffuseWeight(float incidentAlbedo, float outgoingAlbedo, float averageAlbedo)
{
    const float remaining = 1.0f - averageAlbedo;
    return remaining > 0.0001f
        ? (1.0f - incidentAlbedo) * (1.0f - outgoingAlbedo) / (pi * remaining)
        : 0.0f;
}

float materialFresnelChannel(float baseColor, float metallic, float dielectric, float conductorGrazing)
{
    return (1.0f - metallic) * dielectric +
           metallic * (baseColor + (1.0f - baseColor) * conductorGrazing);
}

float3 evaluateSingleScatterSpecular(float3 baseColor, float metallic, float perceptualRoughness, float ior,
                            float3 normal, float3 wi, float3 wo)
{
    const float nDotI = clamp(dot(normal, wi), 0.0f, 1.0f);
    const float nDotO = clamp(dot(normal, wo), 0.0f, 1.0f);
    if (nDotI == 0.0f || nDotO == 0.0f) {
        const float3 zero = {0.0f, 0.0f, 0.0f};
        return zero;
    }

    const float3 sum = {wi.x + wo.x, wi.y + wo.y, wi.z + wo.z};
    const float inverseLength = 1.0f / sqrt(dot(sum, sum));
    const float3 h = {sum.x * inverseLength, sum.y * inverseLength, sum.z * inverseLength};
    const float nDotH = clamp(dot(normal, h), 0.0f, 1.0f);
    const float iDotH = clamp(dot(wi, h), 0.0f, 1.0f);

    const float roughness = clamp(perceptualRoughness, 0.045f, 1.0f);
    const float alpha = roughness * roughness;
    const float alphaSquared = alpha * alpha;
    const float specularScale = ggxDistribution(nDotH, alphaSquared)
                              * smithVisibility(nDotI, nDotO, alphaSquared);

    const float dielectric = dielectricFresnel(iDotH, ior);
    const float grazing = schlickGrazing(iDotH);
    const float3 result = {
        specularScale * materialFresnelChannel(baseColor.x, metallic, dielectric, grazing),
        specularScale * materialFresnelChannel(baseColor.y, metallic, dielectric, grazing),
        specularScale * materialFresnelChannel(baseColor.z, metallic, dielectric, grazing)
    };
    return result;
}

#endif
