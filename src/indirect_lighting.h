#pragma once
#include "environment.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace indirect {
constexpr int width = 256, height = 128, levels = 9, lutSize = 64;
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
    static constexpr int baseWidth = 1024;
    std::vector<std::vector<Vec3>> images;
public:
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

inline std::vector<Vec3> convolve(const SourceMips& env, float roughness, bool diffuse)
{
    constexpr int count = 256;
    const float alpha = roughness * roughness;
    std::vector<Sample> samples;
    float total = 0;
    for (unsigned i = 0; i < count; ++i) {
        const float u = (i + 0.5f) / count;
        const float phi = 2*pi*radicalInverse(i);
        const float z = diffuse ? std::sqrt(1-u)
            : std::sqrt((1-u)/(1+(alpha*alpha-1)*u));
        const float r = std::sqrt(1-z*z);
        const float weight = diffuse ? 1.0f : 2*z*z-1;
        if (weight <= 0) continue;
        const float spread = diffuse ? r : 2*z*r;
        const float a2 = alpha*alpha;
        const float denominator = (1-z*z)+a2*z*z;
        const float pdf = diffuse ? z/pi : a2/(4*pi*denominator*denominator);
        samples.push_back({{spread*std::cos(phi), spread*std::sin(phi),
                            diffuse ? z : weight}, weight, 1.0f/(count*pdf)});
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

inline std::vector<float> integrateBrdf()
{
    constexpr unsigned count = 256;
    std::vector<float> lut(lutSize*lutSize*4);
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
            }
        }
    }
    return lut;
}
}
