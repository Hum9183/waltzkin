#pragma once

#include "brdf.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// Belcour, Bati and Barla (2020). See docs/research/metal-fresnel.md.
// The constant basis has coefficient F0. Store only the other three curves.
namespace belcour {
using waltzkin::Vec3;
constexpr int resolution = 1000;
using Table = std::array<Vec3, resolution>;

inline Table generate()
{
    // The leading right singular vector is the dominant eigenvector of A^T A.
    // Applying it implicitly avoids an SVD dependency and a second dense matrix.
    using Row = std::array<double, resolution>;
    std::vector<Row> curves(1000);
    for (int i = 0; i < 1000; ++i) {
        const double eta = i == 0 ? 1.1 : 1.01 + 1.99*i/989;
        const double r = i < 990 ? std::pow((eta-1)/(eta+1),2) : (i-989)*0.099998+0.00001;
        const double n = i < 990 ? eta : (1-r)/(1+r);
        const double k2 = i < 990 ? 0 : 1-n*n;
        for (int j = 0; j < resolution; ++j) {
            const double c = double(j)/(resolution-1), s2 = 1-c*c;
            const double t = n*n-k2-s2;
            const double d = std::sqrt(t*t+4*n*n*k2);
            const double cross = 2*c*std::sqrt(std::max(0.,(d+t)/2));
            const double rs = (d+c*c-cross)/(d+c*c+cross);
            const double p = c*c*d+s2*s2;
            const double rp = rs*(p-cross*s2)/(p+cross*s2);
            curves[i][j] = (0.5*(rs+rp)-r)/(1-r);
        }
    }
    const auto dominant = [&](const Row* orthogonal) {
        Row v{};
        v.fill(1);
        const auto dot = [](const Row& a, const Row& b) {
            double sum = 0;
            for (int j = 0; j < resolution; ++j) sum += a[j]*b[j];
            return sum;
        };
        for (int step = 0; step < 48; ++step) {
            Row next{};
            for (const auto& row : curves) {
                const double scale = dot(row,v);
                for (int j = 0; j < resolution; ++j) next[j] += scale*row[j];
            }
            if (orthogonal) {
                const double projection = dot(next,*orthogonal)/dot(*orthogonal,*orthogonal);
                for (int j = 0; j < resolution; ++j) next[j] -= projection*(*orthogonal)[j];
            }
            const double norm = std::sqrt(dot(next,next));
            double delta = 0;
            for (int j = 0; j < resolution; ++j) {
                next[j] /= norm;
                delta = std::max(delta,std::abs(v[j]-next[j]));
            }
            v = next;
            if (delta < 1e-11) break;
        }
        double peak = 0;
        for (double a : v) if (std::abs(a)>std::abs(peak)) peak = a;
        for (double& a : v) a /= peak;
        return v;
    };
    const auto first = dominant(nullptr);
    for (auto& row : curves)
        for (int j = 0; j < resolution; ++j) row[j] -= std::abs(first[j]);
    const auto second = dominant(nullptr);
    const auto third = dominant(&second);
    Table result{};
    for (int i = 0; i < resolution; ++i)
        result[i] = {float(std::abs(first[i])),float(second[i]),float(third[i])};
    result.front() = {1,0,0};
    result.back() = {};
    return result;
}

inline const Table& table()
{
    static const Table data = generate();
    return data;
}

inline Vec3 sample(float cosine)
{
    const float x = std::clamp(cosine,0.f,1.f)*(resolution-1);
    const int i = std::min(int(x),resolution-2);
    const auto& data = table();
    const auto a = data[i], b = data[i+1];
    return {a.x+(x-i)*(b.x-a.x),a.y+(x-i)*(b.y-a.y),a.z+(x-i)*(b.z-a.z)};
}

inline Vec3 average()
{
    static const auto integral = [] {
        Vec3 value{};
        for (int i = 0; i < 1024; ++i) {
            const float c = (i+0.5f)/1024, weight = 2*c/1024;
            const auto b = sample(c);
            value.x += weight*b.x;
            value.y += weight*b.y;
            value.z += weight*b.z;
        }
        return value;
    }();
    return integral;
}

// Two critical cosines from the decomposition, independent of the material.
inline Vec3 coefficients(float f0, float n, float k)
{
    if (f0 <= 0 || f0 >= 1) return {};
    constexpr int i = 128, j = 432;
    const auto a = table()[i], b = table()[j];
    const float u = 1-f0;
    const float d = waltzkin::exactConductorFresnel(float(i)/(resolution-1),n,k)-f0-u*a.x;
    const float e = waltzkin::exactConductorFresnel(float(j)/(resolution-1),n,k)-f0-u*b.x;
    const float det = a.y*b.z-b.y*a.z;
    return {u,(d*b.z-e*a.z)/det,(a.y*e-b.y*d)/det};
}
} // namespace belcour
