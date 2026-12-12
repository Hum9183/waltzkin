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

float conductorFresnel(float cosine, float n, float k)
{
    if (n == 1.0f && k == 0.0f) return 0.0f;
    if (cosine == 0.0f) return 1.0f;
    const float c2 = cosine * cosine;
    const float s2 = 1.0f - c2;
    const float n2 = n * n;
    const float k2 = k * k;
    const float t = n2 - k2 - s2;
    const float a2b2 = sqrt(t * t + 4.0f * n2 * k2);
    const float a = sqrt(clamp(0.5f * (a2b2 + t), 0.0f, a2b2));
    const float s = a2b2 + c2;
    const float crossTerm = 2.0f * a * cosine;
    const float rs = (s - crossTerm) / (s + crossTerm);
    const float p = c2 * a2b2 + s2 * s2;
    const float rp = rs * (p - crossTerm * s2) / (p + crossTerm * s2);
    return clamp(0.5f * (rs + rp), 0.0f, 1.0f);
}

// Gulbrandsen 2014, equations 4–6.
float approximateConductorFresnel(float cosine, float n, float k)
{
    const float c2 = cosine * cosine;
    const float nk2 = n * n + k * k;
    const float crossTerm = 2.0f * n * cosine;
    const float s = nk2 + c2;
    const float p = nk2 * c2 + 1.0f;
    return clamp(0.5f * ((s - crossTerm) / (s + crossTerm) +
                         (p - crossTerm) / (p + crossTerm)), 0.0f, 1.0f);
}

// Preserve the two debug components: F0 * (1 - grazing) and grazing.
float dielectricGrazing(float fresnel, float f0)
{
    return clamp((fresnel - f0) / (1.0f - f0), 0.0f, 1.0f);
}

// Average Fresnel and energy compensation from Kulla/Conty and Hill.
float multiscatterFromAverageFresnel(float averageFresnel, float averageEnergy)
{
    return averageFresnel * averageFresnel * averageEnergy /
           (1.0f - averageFresnel * (1.0f - averageEnergy));
}

float multiscatterFresnel(float f0, float averageEnergy)
{
    return multiscatterFromAverageFresnel(f0 + (1.0f - f0) / 21.0f, averageEnergy);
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

float specularReflectionScale(float perceptualRoughness, float nDotI, float nDotO, float nDotH)
{
    const float roughness = clamp(perceptualRoughness, 0.045f, 1.0f);
    const float alpha = roughness * roughness;
    const float alphaSquared = alpha * alpha;
    return ggxDistribution(nDotH, alphaSquared) * smithVisibility(nDotI, nDotO, alphaSquared);
}

#endif
