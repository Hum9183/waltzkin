// Exercise the actual CPU sphere integrator without starting the desktop UI.
#include "../src/main.cpp"

int main()
{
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
    std::uint32_t rng = 42;
    bool pass = true;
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
                                false,false,false,allLightingComponents,color);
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
