#include "../src/brdf.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <stdexcept>

namespace {
using namespace waltzkin;
constexpr double pi = 3.141592653589793;
constexpr int bands = 4, sectors = 6, cells = bands * sectors;
constexpr int batches = 32, samples = 262144;
constexpr float f0 = 0.95f;
constexpr Vec3 normal{0,0,1};
struct Random {
    std::mt19937 engine;
    double operator()() { return (engine() + 0.5) / 4294967296.0; }
};

struct Result {
    double single = 0, multi = 0, reverse = 0;
};
using Histogram = std::array<Result, cells>;

int bin(double z, double phi)
{
    return std::min(bands-1, int(z*bands))*sectors +
           std::min(sectors-1, int(std::abs(phi)*sectors/pi));
}

// Independent escape estimator. White edge tint gives |eta| = 1.
// Keep the azimuth in the original tangent frame through every collision.
void escape(double viewCos, double alpha, Random& rng, Histogram& hist)
{
    const double n = (1.0-f0)/(1.0+f0);
    const std::complex<double> eta(n, std::sqrt(1-n*n));
    double z = viewCos, phi = 0, logHeight = 0, weight = 1;
    for (int order = 0; order < 512; ++order) {
        const double t = std::sqrt(std::max(0.,1-z*z));
        const double root = std::hypot(z,alpha*t);
        const double area = z < 0 ? 0.5*alpha*alpha*t*t/(root-z) : 0.5*(root+z);
        if (area > 0) logHeight += std::log(rng())*z/area;
        if (area == 0 || logHeight >= 0) {
            auto& cell = hist[bin(-z,std::remainder(phi+pi,2*pi))];
            (order == 1 ? cell.single : cell.multi) += weight;
            return;
        }

        // Projected disk in the frame where the current direction is (t,0,z).
        const double vz = z/root, vx = alpha*t/root;
        const double radius = std::sqrt(rng()), angle = 2*pi*rng();
        const double a = radius*std::cos(angle);
        const double b = ((1-vz)*std::sqrt(1-a*a)+(1+vz)*radius*std::sin(angle))/2;
        const double c = std::sqrt(std::max(0.,1-a*a-b*b));
        const double x = alpha*(c*vx-b*vz), y = alpha*a, h = c*vz+b*vx;
        const double inv = 1/std::sqrt(x*x+y*y+h*h);
        const double cosI = (t*x+z*h)*inv;
        const auto q = std::sqrt(eta*eta-1.+cosI*cosI);
        const auto p = eta*eta*cosI;
        weight *= 0.5*(std::norm((cosI-q)/(cosI+q))+std::norm((p-q)/(p+q)));
        phi += std::atan2(-2*cosI*y*inv,t-2*cosI*x*inv);
        z = std::clamp(z-2*cosI*h*inv,-1.,1.);
    }
    throw std::runtime_error("Unfinished microsurface path");
}

struct Stats {
    double sum = 0, squares = 0;
    void add(double x) {
        if (!std::isfinite(x)) throw std::runtime_error("Non-finite estimate");
        sum += x;
        squares += x*x;
    }
    double mean() const { return sum/batches; }
    double se() const {
        return std::sqrt(std::max(0.,squares/batches-mean()*mean())/(batches-1));
    }
};

bool check(float roughness, float viewCos)
{
    Material m;
    m.metallic = 1;
    m.roughness = roughness;
    m.baseColor = {f0,f0,f0};
    m.conductor = conductorIorFromColors(m.baseColor);
    const Vec3 v{std::sqrt(1-viewCos*viewCos),0,viewCos};
    std::array<std::array<Stats,cells>,3> delta{};
    std::array<Stats,3> totals{};
    double single = 0, multi = 0;
    for (unsigned batch = 0; batch < batches; ++batch) {
        Random reference{std::mt19937(31000+batch)}, integration{std::mt19937(42000+batch)};
        Histogram ref{}, eval{};
        for (int i = 0; i < samples; ++i) {
            escape(viewCos,double(roughness)*roughness,reference,ref);
            const double z = std::sqrt(integration()), phi = pi*integration();
            const double t = std::sqrt(1-z*z);
            const Vec3 l{float(t*std::cos(phi)),float(t*std::sin(phi)),float(z)};
            auto& cell = eval[bin(z,phi)];
            // No energy table in this standalone test. The default mode gives single scattering only.
            const double s = evaluateSpecularBrdf(m,normal,l,v).x;
            const double reverseSingle = evaluateSpecularBrdf(m,normal,v,l).x;
            if (std::abs(s-reverseSingle)>1e-5*(1+s)) throw std::runtime_error("Single reciprocity");
            cell.single += pi*s;
            cell.multi += pi*(evaluateSpecularBrdf(m,normal,l,v,MetalScattering::Smith,integration.engine()).x-s);
            cell.reverse += pi*(evaluateSpecularBrdf(m,normal,v,l,MetalScattering::Smith,integration.engine()).x-reverseSingle);
        }
        double sum[3]{};
        for (int i=0; i<cells; ++i) {
            const double d[]{eval[i].single-ref[i].single,eval[i].multi-ref[i].multi,
                             eval[i].multi-eval[i].reverse};
            for (int k=0;k<3;++k) {
                delta[k][i].add(d[k]/samples);
                sum[k] += d[k]/samples;
            }
            single += eval[i].single/(samples*batches);
            multi += eval[i].multi/(samples*batches);
        }
        for (int k=0;k<3;++k) totals[k].add(sum[k]);
    }
    std::printf("r %.2f NoV %.2f single %.6f multi %.6f\n",roughness,viewCos,single,multi);
    bool ok = true;
    for (int k=0;k<3;++k) {
        double maxZ=0,maxDiff=0;
        for (const auto& d : delta[k]) {
            maxDiff = std::max(maxDiff,std::abs(d.mean()));
            maxZ = std::max(maxZ,std::abs(d.mean())/std::max(1e-12,d.se()));
        }
        const auto& s = totals[k];
        std::printf("  %s maxAbs %.7f maxZ %.3f totalDelta %+.7f SE %.7f\n",
                    k==0?"single":k==1?"multi":"swap",maxDiff,maxZ,s.mean(),s.se());
        ok &= maxZ < 5 && std::abs(s.mean()) < 5*s.se()+1e-8 && maxDiff < 0.002;
    }
    return ok;
}

// Fixed directions check reciprocity of the BRDF itself, without cosine weights.
bool checkPairs(float roughness)
{
    Material m;
    m.metallic = 1;
    m.roughness = roughness;
    m.baseColor = {f0,f0,f0};
    m.conductor = conductorIorFromColors(m.baseColor);
    double maxZ = 0, maxRelative = 0;
    for (const auto pair : {std::array<float,2>{0.15f,0.5f}, {0.15f,0.95f}, {0.5f,0.95f}}) {
        for (double phi : {0.,pi/2,pi}) {
            const Vec3 v{std::sqrt(1-pair[0]*pair[0]),0,pair[0]};
            const float t = std::sqrt(1-pair[1]*pair[1]);
            const Vec3 l{float(t*std::cos(phi)),float(t*std::sin(phi)),pair[1]};
            Stats delta, mean;
            const double s = evaluateSpecularBrdf(m,normal,l,v).x;
            for (unsigned batch=0; batch<batches; ++batch) {
                std::mt19937 seed(53000+batch);
                double a=0, b=0;
                constexpr int count = 32768;
                for (int i=0; i<count; ++i) {
                    a += evaluateSpecularBrdf(m,normal,l,v,MetalScattering::Smith,seed()).x;
                    b += evaluateSpecularBrdf(m,normal,v,l,MetalScattering::Smith,seed()).x;
                }
                delta.add((a-b)/count);
                mean.add((a+b)/(2*count));
            }
            if (mean.mean() <= s || delta.se() <= 0) return false;
            maxZ = std::max(maxZ,std::abs(delta.mean())/delta.se());
            maxRelative = std::max(maxRelative,std::abs(delta.mean())/mean.mean());
            std::printf("pair %.2f %.2f %.2f %.0f BRDF %.7f delta %+.7f SE %.7f\n",
                        roughness,pair[0],pair[1],phi*180/pi,mean.mean(),delta.mean(),delta.se());
        }
    }
    std::printf("pair maxZ %.3f maxRelative %.6f\n",maxZ,maxRelative);
    return maxZ < 5 && maxRelative < 0.02;
}
}

int main()
{
    bool ok = true;
    for (float r : {0.9f,0.5f}) {
        ok &= checkPairs(r);
        for (float c : {0.15f,0.5f,0.95f}) ok &= check(r,c);
    }
    return ok ? 0 : 1;
}
