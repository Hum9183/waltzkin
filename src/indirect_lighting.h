#pragma once
#include "environment.h"
#include "belcour.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace indirect {
constexpr int width = 256, height = 128, levels = 9, lutSize = 64;
constexpr int specularLobeCounts[]{1, 2, 4, 8};
constexpr float pi = 3.14159265358979323846f;
using waltzkin::Vec3;

inline float radicalInverse(unsigned bits)
{
    bits = (bits << 16) | (bits >> 16);
    bits = ((bits & 0x55555555u) << 1) | ((bits & 0xaaaaaaaau) >> 1);
    bits = ((bits & 0x33333333u) << 2) | ((bits & 0xccccccccu) >> 2);
    bits = ((bits & 0x0f0f0f0fu) << 4) | ((bits & 0xf0f0f0f0u) >> 4);
    bits = ((bits & 0x00ff00ffu) << 8) | ((bits & 0xff00ff00u) >> 8);
    return bits * (1.0f / 4294967296.0f);
}

struct Sample { Vec3 direction; float weight; float solidAngle; };

class SourceMips {
    std::vector<std::vector<Vec3>> images;
public:
    static constexpr int baseWidth = 1024;
    const std::vector<std::vector<Vec3>>& mipLevels() const { return images; }

    explicit SourceMips(const Environment& env)
    {
        int w = baseWidth;
        images.emplace_back(w*w/2);
        const int scale = Environment::width / w;
        for (int y = 0; y < w/2; ++y) {
            for (int x = 0; x < w; ++x) {
                auto& out = images[0][y*w+x];
                for (int dy = 0; dy < scale; ++dy) {
                    for (int dx = 0; dx < scale; ++dx) {
                        const auto c = env.data()[(y*scale+dy)*Environment::width+x*scale+dx];
                        out.x += c.x/(scale*scale);
                        out.y += c.y/(scale*scale);
                        out.z += c.z/(scale*scale);
                    }
                }
            }
        }
        for (w /= 2; w >= 2; w /= 2) {
            images.emplace_back(w*w/2);
            const auto& source = images[images.size()-2];
            auto& dest = images.back();
            for (int y = 0; y < w/2; ++y) {
                for (int x = 0; x < w; ++x) {
                    const int i = 4*y*w+2*x;
                    const auto a = source[i], b = source[i+1];
                    const auto c = source[i+2*w], d = source[i+2*w+1];
                    dest[y*w+x] = {(a.x+b.x+c.x+d.x)*0.25f,
                                   (a.y+b.y+c.y+d.y)*0.25f,
                                   (a.z+b.z+c.z+d.z)*0.25f};
                }
            }
        }
    }

    Vec3 sample(Vec3 direction, float solidAngle) const
    {
        const float u = 0.5f + std::atan2(direction.x,direction.z)/(2*pi);
        const float v = std::acos(std::clamp(direction.y,-1.0f,1.0f))/pi;
        const float latitudeScale = std::max(0.02f, std::sqrt(std::max(0.0f,1-direction.y*direction.y)));
        const float texelAngle = 4*pi*pi*latitudeScale/(baseWidth*baseWidth);
        const int last = static_cast<int>(images.size())-1;
        const float mip = std::clamp(0.5f*std::log2(solidAngle/texelAngle),0.0f,float(last));
        const auto blend = [](Vec3 a, Vec3 b, float t) {
            return Vec3{a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t};
        };
        const auto fetch = [&](int level) {
            const int w = baseWidth >> level, h = w/2;
            const float x = u*w-0.5f, y = std::clamp(v*h-0.5f,0.0f,float(h-1));
            const int l = static_cast<int>(std::floor(x)), top = static_cast<int>(y);
            const int a = (l+w)%w, b = (a+1)%w, bottom = std::min(top+1,h-1);
            const auto& image = images[level];
            return blend(blend(image[top*w+a],image[top*w+b],x-l),
                         blend(image[bottom*w+a],image[bottom*w+b],x-l),y-top);
        };
        const int level = static_cast<int>(mip);
        return blend(fetch(level),fetch(std::min(level+1,last)),mip-level);
    }
};

inline std::vector<Vec3> convolveDiffuse(const Environment& env)
{
    // Bin the source with exact latitude-band solid angles. The cosine kernel
    // varies slowly enough to evaluate at the center of each angular bin.
    constexpr int sourceWidth = 128, sourceHeight = sourceWidth / 2;
    constexpr int scale = Environment::width / sourceWidth;
    struct Bin { Vec3 direction, radianceOverPi; };
    std::vector<Bin> bins(sourceWidth * sourceHeight);
    for (int y = 0; y < Environment::height; ++y) {
        const double theta = static_cast<double>(pi) * y / Environment::height;
        const double nextTheta = static_cast<double>(pi) * (y + 1) / Environment::height;
        const float solidAngleOverPi = static_cast<float>(2.0 * (std::cos(theta) - std::cos(nextTheta)) /
                                                          Environment::width);
        const auto* row = env.data() + y * Environment::width;
        auto* binRow = bins.data() + (y / scale) * sourceWidth;
        for (int x = 0; x < Environment::width; ++x) {
            auto& radiance = binRow[x / scale].radianceOverPi;
            radiance.x += row[x].x * solidAngleOverPi;
            radiance.y += row[x].y * solidAngleOverPi;
            radiance.z += row[x].z * solidAngleOverPi;
        }
    }
    const auto direction = [](int x, int y, int w, int h) {
        const float theta = pi * (y + 0.5f) / h;
        const float phi = 2.0f * pi * ((x + 0.5f) / w - 0.5f);
        const float radial = std::sin(theta);
        return Vec3{radial * std::sin(phi), std::cos(theta), radial * std::cos(phi)};
    };
    for (int y = 0; y < sourceHeight; ++y) {
        for (int x = 0; x < sourceWidth; ++x) {
            bins[y * sourceWidth + x].direction = direction(x, y, sourceWidth, sourceHeight);
        }
    }
    std::vector<Vec3> image(width * height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto n = direction(x, y, width, height);
            auto& sum = image[y * width + x];
            for (const auto& bin : bins) {
                const auto d = bin.direction;
                const float cosine = std::max(0.0f, n.x*d.x + n.y*d.y + n.z*d.z);
                sum.x += bin.radianceOverPi.x * cosine;
                sum.y += bin.radianceOverPi.y * cosine;
                sum.z += bin.radianceOverPi.z * cosine;
            }
        }
    }
    return image;
}

inline std::vector<Vec3> convolveSpecular(const SourceMips& env, float roughness)
{
    constexpr int count = 256;
    const float alpha = roughness * roughness;
    std::vector<Sample> samples;
    float total = 0;
    for (unsigned i = 0; i < count; ++i) {
        const float u = (i + 0.5f) / count;
        const float phi = 2*pi*radicalInverse(i);
        const float z = std::sqrt((1-u)/(1+(alpha*alpha-1)*u));
        const float r = std::sqrt(1-z*z);
        const float weight = 2*z*z-1;
        if (weight <= 0) continue;
        const float spread = 2*z*r;
        const float a2 = alpha*alpha;
        const float denominator = (1-z*z)+a2*z*z;
        const float pdf = a2/(4*pi*denominator*denominator);
        samples.push_back({{spread*std::cos(phi), spread*std::sin(phi), weight}, weight, 1.0f/(count*pdf)});
        total += weight;
    }
    std::vector<Vec3> image(width * height);
    for (int y = 0; y < height; ++y) {
        const float theta = pi*(y+0.5f)/height;
        const float st = std::sin(theta), ct = std::cos(theta);
        for (int x = 0; x < width; ++x) {
            const float phi = 2*pi*((x+0.5f)/width-0.5f);
            const float sp = std::sin(phi), cp = std::cos(phi);
            auto& sum = image[y*width+x];
            for (const auto& sample : samples) {
                const auto d = sample.direction;
                const auto c = env.sample({cp*d.x-sp*ct*d.y+sp*st*d.z,
                                           st*d.y+ct*d.z,
                                           -sp*d.x-cp*ct*d.y+cp*st*d.z}, sample.solidAngle);
                const float w = sample.weight / total;
                sum.x += c.x*w;
                sum.y += c.y*w;
                sum.z += c.z*w;
            }
        }
    }
    return image;
}

inline std::vector<float> integrateDielectricAlbedo()
{
    constexpr unsigned count = 1024;
    constexpr int iorCount = waltzkin::dielectricAlbedoIorCount;
    constexpr int sliceSize = 2 * lutSize * lutSize;
    std::vector<float> lut(sliceSize * iorCount);
    for (int y = 0; y < lutSize; ++y) {
        const float roughness = std::max(0.045f, (y + 0.5f) / lutSize);
        const float alpha = roughness * roughness;
        const float a2 = alpha * alpha;
        std::array<float, iorCount> average{};
        for (int x = 0; x < lutSize; ++x) {
            const float nv = (x + 0.5f) / lutSize;
            const Vec3 view{std::sqrt(1.0f - nv * nv), 0, nv};
            const float gv = std::sqrt(a2 + (1.0f - a2) * nv * nv);
            std::array<float, iorCount> albedo{};
            for (unsigned i = 0; i < count; ++i) {
                const auto h = waltzkin::sampleVisibleGgx(view, alpha, (i + 0.5f) / count,
                                                        2.0f * pi * radicalInverse(i));
                const float vh = std::clamp(view.x * h.x + nv * h.z, 0.0f, 1.0f);
                const float nl = 2.0f * vh * h.z - nv;
                if (nl <= 0.0f) continue;
                const float gl = std::sqrt(a2 + (1.0f - a2) * nl * nl);
                // VNDF sampling cancels D and one visibility factor.
                const float weight = nl * (nv + gv) / ((nv * gl + nl * gv) * count);
                for (int slice = 1; slice < iorCount; ++slice) {
                    albedo[slice] += weight * waltzkin::dielectricFresnelValue(vh, 1.0f + slice * 0.125f);
                }
            }
            for (int slice = 0; slice < iorCount; ++slice) {
                const float energy = std::clamp(albedo[slice], 0.0f, 1.0f);
                lut[slice * sliceSize + 2 * (y * lutSize + x)] = energy;
                average[slice] += 2.0f * nv * energy / lutSize;
            }
        }
        for (int slice = 0; slice < iorCount; ++slice) {
            for (int x = 0; x < lutSize; ++x) {
                lut[slice * sliceSize + 2 * (y * lutSize + x) + 1] = average[slice];
            }
        }
    }
    return lut;
}

inline std::vector<float> integrateBrdf(std::vector<float>* metal = nullptr)
{
    constexpr unsigned count = 256;
    std::vector<float> lut(lutSize*lutSize*4);
    if (metal) metal->assign(lut.size(), 0);
    // Cosine-weighted mean of the Schlick term used by the diffuse BRDF.
    float diffuseGrazing[lutSize]{};
    for (int x = 0; x < lutSize; ++x) {
        const float nv = (x+0.5f)/lutSize;
        const float vx = std::sqrt(1-nv*nv);
        for (unsigned i = 0; i < count; ++i) {
            const float u = (i+0.5f)/count;
            const float nl = std::sqrt(1-u);
            const float lx = std::sqrt(u)*std::cos(2*pi*radicalInverse(i));
            const float vh = std::sqrt(std::clamp(0.5f*(1+vx*lx+nv*nl),0.0f,1.0f));
            const float m = 1-vh;
            diffuseGrazing[x] += (m*m*m*m*m)/count;
        }
    }
    for (int y = 0; y < lutSize; ++y) {
        const float r = (y+0.5f)/lutSize;
        const float a2 = r*r*r*r;
        for (int x = 0; x < lutSize; ++x) {
            const float nv = (x+0.5f)/lutSize;
            const float vx = std::sqrt(1-nv*nv);
            auto* result = &lut[4*(y*lutSize+x)];
            result[2] = diffuseGrazing[x];
            for (unsigned i = 0; i < count; ++i) {
                const float u = (i+0.5f)/count;
                const float nh = std::sqrt((1-u)/(1+(a2-1)*u));
                const float hx = std::sqrt(1-nh*nh)*std::cos(2*pi*radicalInverse(i));
                const float vh = vx*hx + nv*nh;
                const float nl = 2*vh*nh - nv;
                if (vh <= 0 || nl <= 0) continue;
                const float gv = std::sqrt(a2+(1-a2)*nv*nv);
                const float gl = std::sqrt(a2+(1-a2)*nl*nl);
                const float weight = 2*nl*vh/(nh*(nv*gl+nl*gv)*count);
                const float m = 1-vh;
                const float f = m*m*m*m*m;
                result[0] += (1-f)*weight;
                result[1] += f*weight;
                if (metal) {
                    const auto basis = belcour::sample(vh);
                    auto* dst = &(*metal)[4*(y*lutSize+x)];
                    dst[0] += weight*basis.x;
                    dst[1] += weight*basis.y;
                    dst[2] += weight*basis.z;
                }
            }
        }
        float averageEnergy = 0.0f;
        for (int x = 0; x < lutSize; ++x) {
            const auto* result = &lut[4*(y*lutSize+x)];
            const float nv = (x+0.5f)/lutSize;
            averageEnergy += 2.0f * nv * std::clamp(result[0] + result[1], 0.0f, 1.0f) / lutSize;
        }
        for (int x = 0; x < lutSize; ++x) lut[4*(y*lutSize+x)+3] = averageEnergy;
    }
    return lut;
}

// Fit a small set of round lobes to the cosine-weighted GGX response for each view angle.
// Inspired by Kautz and McCool (GI 2000); use the existing GGX-filtered maps as the lobe basis.
template<int lobeCount>
inline std::array<std::vector<float>, lobeCount * 2> fitSpecularLobes(std::vector<float>* metal)
{
    constexpr unsigned sampleCount = 512;
    const auto dot = [](Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; };
    const auto normalize = [&dot](Vec3 v) {
        const float length = std::sqrt(dot(v, v));
        return length > 0 ? Vec3{v.x/length, v.y/length, v.z/length} : Vec3{0, 0, 1};
    };
    struct WeightedDirection { Vec3 direction; float base, grazing; Vec3 basis; };
    struct Cluster { Vec3 sum{}; float base = 0, grazing = 0; Vec3 basis{}; };
    std::array<std::vector<float>, lobeCount * 2> layers;
    for (auto& layer : layers) layer.resize(lutSize * lutSize * 4);

    for (int i = 0; i < lobeCount; ++i) metal[i].resize(lutSize * lutSize * 4);
    // Match the mean cosine of each fitted lobe to that of the radial GGX filter.
    std::array<float, levels> filterSpread{};
    for (int level = 1; level < levels; ++level) {
        const float r = static_cast<float>(level) / (levels - 1);
        const float a2 = r*r*r*r;
        float weightedSpread = 0, total = 0;
        for (unsigned i = 0; i < sampleCount; ++i) {
            const float u = (i + 0.5f) / sampleCount;
            const float nl = 2 * (1-u) / (1+(a2-1)*u) - 1;
            if (nl > 0) {
                weightedSpread += nl * (1-nl);
                total += nl;
            }
        }
        filterSpread[level] = weightedSpread / total;
    }

    for (int y = 0; y < lutSize; ++y) {
        const float r = std::max(0.045f, (y + 0.5f) / lutSize);
        const float a2 = r*r*r*r;
        std::array<Vec3, sampleCount> halfVectors;
        for (unsigned i = 0; i < sampleCount; ++i) {
            const float u = (i + 0.5f) / sampleCount;
            const float nh = std::sqrt((1-u)/(1+(a2-1)*u));
            const float radial = std::sqrt(1-nh*nh);
            const float phi = 2*pi*radicalInverse(i);
            halfVectors[i] = {radial*std::cos(phi), radial*std::sin(phi), nh};
        }
        for (int x = 0; x < lutSize; ++x) {
            const float nv = (x + 0.5f) / lutSize;
            const Vec3 view{std::sqrt(1-nv*nv), 0, nv};
            const float gv = std::sqrt(a2+(1-a2)*nv*nv);
            std::vector<WeightedDirection> samples;
            samples.reserve(sampleCount);
            for (const auto h : halfVectors) {
                const float vh = dot(view, h);
                const Vec3 light{2*vh*h.x-view.x, 2*vh*h.y, 2*vh*h.z-nv};
                if (vh <= 0 || light.z <= 0) continue;
                const float gl = std::sqrt(a2+(1-a2)*light.z*light.z);
                const float weight = 2*light.z*vh/(h.z*(nv*gl+light.z*gv)*sampleCount);
                const float m = 1-vh;
                const float f = m*m*m*m*m;
                samples.push_back({light, weight*(1-f), weight*f, belcour::sample(vh)});
            }

            // Start from stable, labelled offsets so adjacent LUT cells can be interpolated.
            const float offset = std::min(0.6f, 2*r*r);
            const Vec3 mirror{-view.x, 0, nv};
            const Vec3 alongView{nv, 0, view.x};
            std::array<Vec3, lobeCount> centers;
            for (int i = 0; i < lobeCount; ++i) {
                const float angle = 2*pi*i/lobeCount;
                const float along = offset * std::cos(angle);
                const float across = offset * std::sin(angle);
                centers[i] = normalize({mirror.x + along*alongView.x, across,
                                        mirror.z + along*alongView.z});
            }
            std::array<Cluster, lobeCount> clusters;
            constexpr int fitIterations = lobeCount == 1 ? 1 : 8;
            // Small lobes are sensitive to samples jumping across cluster boundaries.
            const float blendWidth = 0.18f * offset * offset;
            for (int iteration = 0; iteration < fitIterations; ++iteration) {
                clusters = {};
                for (const auto& sample : samples) {
                    const auto accumulate = [&sample, finalPass = iteration+1 == fitIterations](Cluster& cluster, float share) {
                        const float weight = share * (sample.base + sample.grazing);
                        cluster.sum.x += sample.direction.x * weight;
                        cluster.sum.y += sample.direction.y * weight;
                        cluster.sum.z += sample.direction.z * weight;
                        cluster.base += sample.base * share;
                        cluster.grazing += sample.grazing * share;
                        if (finalPass) {
                            cluster.basis.x += weight*sample.basis.x;
                            cluster.basis.y += weight*sample.basis.y;
                            cluster.basis.z += weight*sample.basis.z;
                        }
                    };
                    if constexpr (lobeCount >= 8) {
                        std::array<float, lobeCount> scores;
                        for (int i = 0; i < lobeCount; ++i) scores[i] = dot(sample.direction, centers[i]);
                        const float best = *std::max_element(scores.begin(), scores.end());
                        float totalShare = 0.0f;
                        for (auto& score : scores) {
                            const float share = std::max(0.0f, 1.0f - (best - score) / blendWidth);
                            score = share * share;
                            totalShare += score;
                        }
                        for (int i = 0; i < lobeCount; ++i) accumulate(clusters[i], scores[i] / totalShare);
                    } else {
                        int closest = 0;
                        for (int i = 1; i < lobeCount; ++i) {
                            if (dot(sample.direction, centers[i]) > dot(sample.direction, centers[closest])) closest = i;
                        }
                        accumulate(clusters[closest], 1.0f);
                    }
                }
                for (int i = 0; i < lobeCount; ++i) {
                    if (clusters[i].base + clusters[i].grazing > 0) centers[i] = normalize(clusters[i].sum);
                }
            }
            for (int i = 0; i < lobeCount; ++i) {
                const auto& cluster = clusters[i];
                const float weight = cluster.base + cluster.grazing;
                const float spread = weight > 0 ? std::max(0.0f, 1-dot(centers[i], cluster.sum)/weight) : 0;
                const auto next = std::lower_bound(filterSpread.begin()+1, filterSpread.end(), spread);
                float level = levels - 1;
                if (next != filterSpread.end()) {
                    const float lower = *(next-1);
                    level = static_cast<float>(next-filterSpread.begin()-1) + (spread-lower)/(*next-lower);
                }
                const int index = 4*(y*lutSize+x);
                auto* shape = &layers[i*2][index];
                auto* energy = &layers[i*2+1][index];
                shape[0] = centers[i].x;
                shape[1] = centers[i].y;
                shape[2] = centers[i].z;
                shape[3] = level;
                energy[0] = cluster.base;
                energy[1] = cluster.grazing;
                auto* dst = &metal[i][index];
                dst[0] = cluster.basis.x;
                dst[1] = cluster.basis.y;
                dst[2] = cluster.basis.z;
            }
        }
    }
    return layers;
}
}
