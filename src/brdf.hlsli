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

float evaluateDiffuseChannel(float baseColor, float metallic, float ior, float grazing)
{
    const float f0 = (1.0f - metallic) * dielectricF0(ior) + metallic * baseColor;
    const float fresnel = f0 + (1.0f - f0) * grazing;
    return (1.0f - fresnel) * (1.0f - metallic) * baseColor / pi;
}

float evaluateChannel(float baseColor, float metallic, float ior, float grazing, float specularScale)
{
    const float f0 = (1.0f - metallic) * dielectricF0(ior) + metallic * baseColor;
    const float fresnel = f0 + (1.0f - f0) * grazing;
    return evaluateDiffuseChannel(baseColor, metallic, ior, grazing) + specularScale * fresnel;
}

float3 evaluateStandardBrdf(float3 baseColor, float metallic, float perceptualRoughness, float ior,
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

    const float m = 1.0f - iDotH;
    const float grazing = m * m * m * m * m;
    const float3 result = {
        evaluateChannel(baseColor.x, metallic, ior, grazing, specularScale),
        evaluateChannel(baseColor.y, metallic, ior, grazing, specularScale),
        evaluateChannel(baseColor.z, metallic, ior, grazing, specularScale)
    };
    return result;
}

#endif
