// Exercise the actual CPU sphere integrator without starting the desktop UI.
#include "../src/main.cpp"

namespace {
constexpr int bands = 4;
constexpr int trials = 1 << 20;

struct TransmissionCounts {
    int total = 0;
    int pairs[bands][bands]{};
};

// Equal projected solid angle: sin^2(theta) is uniform under cosine sampling.
bool measureBoundary(float eta, float alpha, std::uint32_t rng, TransmissionCounts& counts)
{
    for (int i = 0; i < trials; ++i) {
        const float u = random01(rng);
        const waltzkin::Vec3 view{std::sqrt(u), 0, std::sqrt(1-u)};
        const auto hit = sampleDielectricBoundary({0,0,1}, view, alpha, eta, rng);
        if (!hit) return false;
        const auto d = hit->direction;
        const float length2 = dot(d,d);
        if (!std::isfinite(length2) || std::abs(length2-1) > 1e-4f ||
            (hit->transmitted ? d.z > 0 : d.z < 0)) return false;
        if (!hit->transmitted) continue;
        ++counts.total;
        const int in = static_cast<int>(u * bands);
        const int out = std::clamp(static_cast<int>((1-d.z*d.z) * bands), 0, bands-1);
        ++counts.pairs[in][out];
    }
    return true;
}

bool checkAbsorption(const EnvironmentLighting& env)
{
    if (!loadMaterials("../assets/builtin/materials/dielectric.json") ||
        !loadMaterials("../assets/builtin/materials/metal.json") ||
        !loadMaterials("../assets/builtin/materials/glass.json")) return false;
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || model->spheres->size() != 12) return false;
    if (model->preset().id != "standard" || model->presets.size() != 4 ||
        !selectPreset(*model, "metal") || !selectPreset(*model, "glass") ||
        !selectPreset(*model, "colored_glass")) return false;
    // Linear transmittance at one scene unit, in preset column order.
    constexpr double colors[4][3] = {
        {0.22,0.86,0.42}, {0.95,0.52,0.12}, {0.15,0.44,0.92}, {0.90,0.14,0.09}
    };
    std::uint32_t sequence = 821;
    constexpr int samplesPerAngle = 32768;
    for (int row = 0; row < 3; ++row) {
        const auto& spheres = *model->spheres;
        Sphere clear = spheres[4*row];
        clear.center = {};
        clear.material.absorption = {};
        int escaped = 0, reflected = 0;
        double maxError = 0, maxSpread = 0;
        double oblique[4][3]{};
        for (int i = 0; i < 2*samplesPerAngle; ++i) {
            const auto seed = randomBits(sequence);
            const float c = i%2 ? 1.f : 0.6f;
            auto evaluate = [&](const Sphere& sphere) {
                auto state = seed;
                Lighting result{};
                traceDielectric(env, {}, {0,0,sphere.radius}, {0,0,1},
                                {std::sqrt(1-c*c),0,c}, sphere, 1, state,
                                false,false,waltzkin::MetalScattering::KullaConty,allLightingComponents,result);
                return result.terms[transmissionTerm];
            };
            const auto white = evaluate(clear);
            if (!std::isfinite(white.x) || white.x < 0 || white.x != white.y || white.x != white.z)
                return false;
            if (white.x == 0) continue;
            ++escaped;
            double lo = 1e30, hi = 0;
            double ratios[4][3]{};
            for (int col = 0; col < 4; ++col) {
                Sphere sphere = spheres[4*row+col];
                sphere.center = {};
                const auto rgb = evaluate(sphere);
                const double values[]{rgb.x, rgb.y, rgb.z};
                for (int k = 0; k < 3; ++k) {
                    const double t = values[k]/white.x;
                    if (!(t >= 0 && t <= 1)) return false;
                    ratios[col][k] = t;
                    if (row == 0 && c < 1) oblique[col][k] += values[k];
                    // Ignore underflow when inverting very dark channels.
                    if (t < 1e-20) continue;
                    const double length = std::log(t)/std::log(colors[col][k]);
                    lo = std::min(lo,length);
                    hi = std::max(hi,length);
                }
            }
            if (!(hi > 0 && lo <= hi)) return false;
            maxSpread = std::max(maxSpread, hi-lo);
            if (row == 0) {
                // Infer the discrete chord count without replaying random choices.
                const double chord = 2 * clear.radius * std::sqrt(1-(1-double(c)*c)/2.25);
                const double chords = std::round(hi/chord);
                if (chords < 1) return false;
                if (chords > 1) ++reflected;
                for (int col = 0; col < 4; ++col)
                    for (int k = 0; k < 3; ++k)
                        maxError = std::max(maxError,
                            std::abs(ratios[col][k]-std::pow(colors[col][k],chords*chord)));
            }
        }
        std::printf("Colored Glass rough %.2f escaped %d distance spread %.8g\n",
                    clear.material.roughness, escaped, maxSpread);
        if (row == 0) {
            // Sum the infinite series of internally reflected paths under white light.
            constexpr double c = 0.6, n = 1.5;
            const double ct = std::sqrt(1-(1-c*c)/(n*n));
            const double rs = (c-n*ct)/(c+n*ct), rp = (n*c-ct)/(n*c+ct);
            const double f = (rs*rs+rp*rp)/2;
            double meanError = 0;
            for (int col = 0; col < 4; ++col) {
                for (int k = 0; k < 3; ++k) {
                    const double t = std::pow(colors[col][k],2*clear.radius*ct);
                    const double expected = (1-f)*(1-f)*t/(1-f*t);
                    meanError = std::max(meanError, std::abs(oblique[col][k]/samplesPerAngle-expected));
                }
            }
            std::printf("Smooth internal reflections %d max error %.8g oblique mean error %.8g\n",
                        reflected, maxError, meanError);
            if (meanError > 0.005) return false;
        }
        if (escaped < 1000 || (!row && !reflected) || maxError > 1e-6 || maxSpread > 1e-4)
            return false;
    }
    return true;
}

bool checkReciprocity(float ior, float rough)
{
    TransmissionCounts air, glass;
    const float alpha = rough * rough;
    if (!measureBoundary(ior, alpha, 123456789u, air) ||
        !measureBoundary(1/ior, alpha, 39748261u, glass)) {
        std::printf("Invalid boundary sample: IOR %.3f rough %.2f\n", ior, rough);
        return false;
    }
    const double scale = double(ior)*ior;
    auto compare = [&](int forward, int reverse, int in, int out) {
        const double p = double(forward)/trials, q = double(reverse)/trials;
        const double se = std::sqrt((p*(1-p) + scale*scale*q*(1-q))/trials);
        // Six standard errors plus a small allowance for sparsely populated bins.
        if (std::abs(p-scale*q) <= 6*se + 6*scale/trials) return true;
        std::printf("Reciprocity failed: bands %d -> %d, air %.7f scaled glass %.7f SE %.7f\n",
                    in, out, p, scale*q, se);
        return false;
    };
    std::printf("IOR %.3f rough %.2f air %.6f scaled glass %.6f\n",
                ior, rough, double(air.total)/trials, scale*glass.total/trials);
    bool pass = compare(air.total, glass.total, -1, -1);
    for (int i = 0; i < bands; ++i)
        for (int j = 0; j < bands; ++j)
            pass &= compare(air.pairs[i][j], glass.pairs[j][i], i, j);
    return pass;
}
}

int main()
{
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    EnvironmentLighting env{};
    env.rotation = {0,1,0,1};
    const auto path = std::filesystem::temp_directory_path() /
        ("waltzkin-furnace-" + std::to_string(GetCurrentProcessId()) + ".hdr");
    {
        std::ofstream file(path, std::ios::binary);
        file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
        const unsigned char row[]{2,2,0,8,136,128,136,128,136,128,136,129};
        for (int i=0; i<4; ++i) file.write(reinterpret_cast<const char*>(row),sizeof(row));
    }
    const bool loaded = env.sky.load(path, {}, 1);
    std::filesystem::remove(path);
    if (!loaded) return 2;
    if (!checkAbsorption(env)) {
        std::puts("Colored Glass absorption failed");
        return 1;
    }
    std::uint32_t rng = 42;
    bool pass = true;
    for (float ior : {1.5f, 2.417f}) {
        const float f0 = (ior-1)/(ior+1);
        pass &= std::abs(waltzkin::dielectricFresnelValue(1,ior) - f0*f0) < 1e-6f;
        pass &= waltzkin::dielectricFresnelValue(0.5f,1/ior) == 1;
        for (float rough : {0.f,0.25f,0.5f,0.9f})
            pass &= checkReciprocity(ior, rough);
    }
    for (float ior : {1.333f,1.458f,1.49f,2.417f}) {
        for (float rough : {0.f,0.25f,0.5f}) {
            Sphere s{{},0.72f,{}};
            s.material.transmission = 1;
            s.material.ior = ior;
            s.material.roughness = rough;
            double sum = 0, energySquares = 0, diff = 0, squares = 0;
            constexpr int count = 262144;
            for (int i=0; i<count; ++i) {
                const float c = std::sqrt(1-random01(rng));
                const waltzkin::Vec3 view{std::sqrt(1-c*c),0,c};
                Lighting color{};
                traceDielectric(env,{}, {0,0,s.radius},{0,0,1},view,s,1,rng,
                                false,false,waltzkin::MetalScattering::KullaConty,allLightingComponents,color);
                const double energy = color.terms[3].x + color.terms[transmissionTerm].x;
                sum += energy;
                energySquares += energy*energy;
                if (!rough) continue;
                // Integrate the exit-light estimator over the exterior hemisphere
                // and compare against the same walk's actual escape event.
                const float z = random01(rng), phi = 2*pi*random01(rng);
                const float r = std::sqrt(1-z*z);
                DielectricLightSample light{{r*std::cos(phi),r*std::sin(phi),-z}};
                const auto hit = sampleDielectricBoundary({0,0,1},view,rough*rough,1/ior,rng,&light);
                const double error = 2*pi*light.escapeDensity - (hit && hit->transmitted);
                diff += error;
                squares += error*error;
            }
            const double se = std::sqrt((squares-diff*diff/count)/(count*(count-1.0)));
            const double energySE = std::sqrt((energySquares-sum*sum/count)/(count*(count-1.0)));
            std::printf("IOR %.3f rough %.2f furnace %.6f SE %.6f exit delta %.6f SE %.6f\n",
                        ior,rough,sum/count,energySE,diff/count,se);
            pass &= std::isfinite(energySE) && std::isfinite(se) &&
                    std::abs(sum/count-1)<5*energySE+0.001 && std::abs(diff/count)<5*se+0.001;
        }
    }
    return pass ? 0 : 1;
}
