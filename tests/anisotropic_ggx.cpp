#include "../src/indirect_lighting.h"
#include <cstdio>
#include <cstring>
#include <utility>

namespace shader {
using float3 = waltzkin::Vec3;
using std::clamp;
using std::sqrt;
#include "../src/brdf.hlsli"
}

namespace {
using waltzkin::Vec3;
constexpr double pi = 3.141592653589793;
constexpr unsigned samples = 1u << 18;

struct Integral {
    double escape = 0;     // Mass of the reflection PDF above the horizon.
    double energy = 0;     // Unit Fresnel, single scattering only.
    double moment = 0;     // Signed second moment to detect an axis swap.
    double pdfError = 0;   // Integral of the absolute reflection PDF difference.
};

// Independent midpoint quadrature in incident solid angle. Double precision,
// unnormalized halfway vector, Smith lambda instead of the shader visibility.
Integral integrate(Vec3 v, double a, double b, int steps)
{
    const auto lambda = [=](double x, double y, double z) {
        return (std::sqrt(1 + (a*a*x*x + b*b*y*y)/(z*z)) - 1)*0.5;
    };
    const double lv = lambda(v.x,v.y,v.z);
    const double angle = pi/(2*steps);
    Integral sum;
    for (int j = 0; j < 2*steps; ++j) {
        const double phi = (j+0.5)*2*angle;
        const double tx = std::cos(phi), ty = std::sin(phi);
        for (int i = 0; i < steps; ++i) {
            const double theta = (i+0.5)*angle;
            const double s = std::sin(theta), z = std::cos(theta);
            const double x = tx*s, y = ty*s;
            const double u = v.x+x, w = v.y+y, t = v.z+z;
            const double f = (u*u+w*w+t*t)/(u*u/(a*a)+w*w/(b*b)+t*t);
            const double d = f*f/(pi*a*b);
            const double base = d*s*angle*angle*2/(4*v.z);
            const double energy = base/(1+lv+lambda(x,y,z));
            const double mass = base/(1+lv);
            sum.escape += mass;
            sum.energy += energy;
            sum.moment += energy*(x*x-y*y);
            // The NDF cancels from f*cos/pdf. Check the density separately.
            const double length = std::sqrt(u*u+w*w+t*t);
            const Vec3 h{float(u/length),float(w/length),float(t/length)};
            const float ndf = shader::anisotropicGgxDistribution(h,float(a),float(b));
            const float pdf = shader::anisotropicGgxReflectionPdf(ndf,v,float(a),float(b));
            sum.pdfError += std::abs(pdf*s*angle*angle*2 - mass);
        }
    }
    return sum;
}

bool check(Vec3 v, float a, float b)
{
    const auto coarse = integrate(v,a,b,512);
    const auto ref = integrate(v,a,b,1024);
    Integral sum;
    for (unsigned i = 0; i < samples; ++i) {
        const auto m = waltzkin::sampleVisibleGgx(v,a,b,(i+0.5f)/samples,
                                                 2*indirect::pi*indirect::radicalInverse(i));
        const float twice = 2*(m.x*v.x + m.y*v.y + m.z*v.z);
        const Vec3 l{twice*m.x-v.x, twice*m.y-v.y, twice*m.z-v.z};
        if (!(twice > 0 && m.z >= 0)) return false;
        if (l.z <= 0) continue; // Count this trial as zero, never resample.
        const float d = shader::anisotropicGgxDistribution(m,a,b);
        const float vis = shader::anisotropicSmithVisibility(l,v,a,b);
        const float pdf = shader::anisotropicGgxReflectionPdf(d,v,a,b);
        const double weight = d*vis*l.z/pdf;
        if (!(weight >= 0 && weight <= 1.00001)) return false;
        sum.escape += 1;
        sum.energy += weight;
        sum.moment += weight*(l.x*l.x-l.y*l.y);
    }
    const auto error = [](double count, double expected) { return std::abs(count/samples-expected); };
    const double grid = std::max({std::abs(coarse.energy-ref.energy), std::abs(coarse.escape-ref.escape),
                                  std::abs(coarse.moment-ref.moment)});
    const double de = error(sum.energy,ref.energy), dp = error(sum.escape,ref.escape);
    const double dm = error(sum.moment,ref.moment);
    std::printf("%.2f %.2f  %.3f %.3f %.3f  %.7f %.7f  %.8f %.8f %.8f %.8f %.8f\n",
                a,b,v.x,v.y,v.z,ref.energy,sum.energy/samples,de,dp,dm,grid,ref.pdfError);
    return grid < 0.0002 && de < 0.0003 && dp < 0.0005 && dm < 0.0003 &&
           ref.energy <= 1.0001 && ref.pdfError < 0.000001;
}

bool checkSymmetry()
{
    float iso = 0, reciprocal = 0, rotation = 0;
    const auto relative = [](float x, float y) {
        return std::abs(x-y)/std::max(x,y);
    };
    const auto rotate = [](Vec3 v) { return Vec3{-v.y,v.x,v.z}; };
    const auto direction = [](double theta, double phi) {
        return Vec3{float(std::sin(theta)*std::cos(phi)), float(std::sin(theta)*std::sin(phi)),
                    float(std::cos(theta))};
    };
    for (int j = 0; j < 128; ++j) {
        const Vec3 v = direction(j*pi/256,0.34);
        for (int i = 0; i < 256; ++i) {
            const Vec3 l = direction(i*pi/512,i*2.4);
            const Vec3 s{v.x+l.x,v.y+l.y,v.z+l.z};
            const float len = std::sqrt(s.x*s.x+s.y*s.y+s.z*s.z);
            const Vec3 m{s.x/len,s.y/len,s.z/len};
            const auto scale = [](Vec3 h, Vec3 light, Vec3 view, float a, float b) {
                return shader::anisotropicGgxDistribution(h,a,b) *
                       shader::anisotropicSmithVisibility(light,view,a,b);
            };
            const float value = scale(m,l,v,0.05f,0.5f);
            const float old = shader::ggxDistribution(m.z,0.0625f)*shader::smithVisibility(l.z,v.z,0.0625f);
            if (!(value > 0 && old > 0)) return false;
            iso = std::max(iso,relative(old,scale(m,l,v,0.25f,0.25f)));
            reciprocal = std::max(reciprocal,relative(value,scale(m,v,l,0.05f,0.5f)));
            rotation = std::max(rotation,relative(value,scale(rotate(m),rotate(l),rotate(v),0.5f,0.05f)));
        }
    }
    std::printf("Relative max: isotropic %.8g, reciprocity %.8g, rotation %.8g\n",iso,reciprocal,rotation);
    return iso < 1e-5 && reciprocal < 1e-6 && rotation < 1e-6;
}
} // namespace

#include "scratch_patch.h"

int main(int argc, char** argv)
{
    if (argc == 2 && std::strcmp(argv[1],"--scratches") == 0) return scratch::render();
    if (argc != 1) return 2;
    bool ok = checkSymmetry();
    std::puts("aT   aB    Vx    Vy    Vz     integral  VNDF       abs(Y)     abs(P)     abs(M)     grid       PDF L1");
    for (auto [a,b] : {std::pair{0.25f,0.25f}, {0.05f,0.5f}, {0.5f,0.05f}, {0.35f,0.9f}}) {
        for (Vec3 v : {Vec3{0,0,1}, {0.8f,0,0.6f}, {0.48f,0.64f,0.6f}, {0.96f,0,0.28f}})
            if (!check(v,a,b)) ok = false;
    }
    std::puts(ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
