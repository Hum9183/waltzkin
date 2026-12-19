#include "../src/main.cpp"
#include "../src/indirect_lighting.h"
#include <chrono>

// Sakai et al. (2024), Algorithms 1 and 2. One observation per camera ray.
struct Moments {
    double sum{}, mean{}, m2{}, m3{};
    void add(double value, int n) {
        sum += value;
        double delta = 2 * (std::sqrt(value) - 1) - mean;
        double step = delta / n;
        double term = delta * step * (n - 1);
        m3 += term * step * (n - 2) - 3 * step * m2;
        m2 += term;
        mean += step;
    }
};
struct Accumulator {
    Moments rgb[3];
    waltzkin::Vec3 normal{};
    int hits{};
};
struct Features {
    double mean[3], variance[3];
    waltzkin::Vec3 normal;
};

std::vector<ViewportPixel> statistical(const std::vector<Accumulator>& pixels,
                                      const std::vector<ViewportPixel>& raw, int size, int count, bool symmetric) {
    // Two-sided alpha 0.005, df = 2 * count - 2. Only these checkpoints are rendered.
    double critical = count == 8 ? 3.32569581784 : count == 64 ? 2.85730755953 :
                      count == 32 ? 2.91096687437 : 2.81930140907;
    std::vector<Features> features(pixels.size());
    for (size_t i = 0; i < pixels.size(); ++i) {
        auto& f = features[i];
        const auto& n = pixels[i].normal;
        f.normal = {n.x/count, n.y/count, n.z/count};
        for (int c = 0; c < 3; ++c) {
            const auto& m = pixels[i].rgb[c];
            double s2 = m.m2 / (count - 1);
            f.mean[c] = m.mean + (s2 > 0 ? m.m3 / (6.0 * count * count * s2) : 0);
            f.variance[c] = s2 / count;
        }
    }
    auto result = raw;
    std::vector<double> mass(symmetric ? raw.size() : 0);
    for (int passIndex = 0; passIndex <= int(symmetric); ++passIndex) {
        const bool exchange = passIndex == 1;
        renderPixelRanges(raw.size(), [&](size_t begin, size_t end) {
            for (size_t i = begin; i < end; ++i) {
                if (!raw[i].alpha) continue;
                int x = int(i) % size, y = int(i) / size;
                const auto& a = features[i];
                double r = 0, g = 0, b = 0, total = 0;
                for (int v = std::max(0,y-20); v <= std::min(size-1,y+20); ++v) {
                    for (int u = std::max(0,x-20); u <= std::min(size-1,x+20); ++u) {
                        int j = v * size + u;
                        if (!raw[j].alpha) continue;
                        const auto& h = features[j];
                        bool pass = true;
                        for (int c = 0; c < 3; ++c) {
                            double d = a.mean[c] - h.mean[c];
                            if (d*d > critical*critical*(a.variance[c]+h.variance[c])) {
                                pass = false;
                                break;
                            }
                        }
                        if (!pass) continue;
                        auto square = [](double x) { return x*x; };
                        // White first-hit albedo on black. Each RGB channel equals coverage.
                        double dist = (square(x-u)+square(y-v))/100
                            + 3*square((raw[i].alpha-raw[j].alpha)/0.02)
                            + (square(a.normal.x-h.normal.x)+square(a.normal.y-h.normal.y)
                               +square(a.normal.z-h.normal.z))/0.01;
                        double w = std::exp(-0.5*dist);
                        if (exchange) w /= std::max(mass[i],mass[j]);
                        total += w;
                        r += w * raw[j].red;
                        g += w * raw[j].green;
                        b += w * raw[j].blue;
                    }
                }
                if (!exchange && symmetric) {
                    mass[i] = total;
                    continue;
                }
                if (exchange) {
                    // Return unused mass to the center so each row and column sums to one.
                    r += (1-total)*raw[i].red;
                    g += (1-total)*raw[i].green;
                    b += (1-total)*raw[i].blue;
                    total = 1;
                }
                result[i] = {float(r/total),float(g/total),float(b/total),raw[i].alpha};
            }
            return true;
        });
    }
    return result;
}

// Mirrors the normal 16-spp pass. Retain the exact component sums for Beauty.
// Cycle the short Direct sequences across camera blocks for the test statistic
// only. This preserves their mean but does not create independent samples.
struct Half {
    waltzkin::Vec3 terms[componentCount]{};
    float features[5]{}; // coverage (white albedo), normal, depth
};

struct RegularPixel {
    Half halves[2]{};
    waltzkin::Vec3 sums[componentCount]{};
    waltzkin::Vec3 diffuse[4]{}, specular[8]{};

    void sample(Accumulator& p, int i, int run, int start, int count, const Camera& camera,
                const EnvironmentLighting& env, const std::vector<Sphere>& objects) {
        const auto seed = uint32_t(i) ^ (run * 0x278dde6du);
        for (int done = start; done < count; done += 16) {
            unsigned active = 0;
            for (unsigned j = 0; j < sampleLimits.size(); ++j)
                if (done < sampleLimits[j]) active |= 1u << j;
            for (int a = 0; a < 4; ++a) {
                auto cameraRng = seed ^ (0x85ebca6bu * (done + 1u)) ^ (0xc2b2ae35u * (a + 1u));
                const float dx = random01(cameraRng), dy = random01(cameraRng);
                const auto ray = primaryRay(i%renderSize.width, i/renderSize.width, renderSize,
                                            camera, (a%2+dx)/2, (a/2+dy)/2);
                waltzkin::Vec3 normal{}, shading{}, position{};
                // Split the two diagonals of the AA grid, reversing each pass.
                auto& half = halves[(a ^ (a/2) ^ (done/16)) & 1];
                Lighting block{};
                if (auto hit = intersectScene(objects,camera.eye(),ray,normal,position,nullptr,&shading)) {
                    half.features[0] += 1;
                    half.features[1] += normal.x;
                    half.features[2] += normal.y;
                    half.features[3] += normal.z;
                    auto eye = camera.eye();
                    half.features[4] += (position.x-eye.x)*ray.x + (position.y-eye.y)*ray.y + (position.z-eye.z)*ray.z;
                    ++p.hits;
                    p.normal.x += normal.x;
                    p.normal.y += normal.y;
                    p.normal.z += normal.z;
                    auto rng = seed ^ (0x9e3779b9u * (done + a + 1u));
                    block = sampleSurface(env,objects,position,normal,shading,{-ray.x,-ray.y,-ray.z},
                                          *hit,done/4,4,seed,rng,false,true,waltzkin::MetalScattering::KullaConty,active,a,4);
                }
                const int k = done/4+a;
                waltzkin::Vec3 rgb{};
                for (unsigned j = 0; j < componentCount; ++j) {
                    auto value = block.terms[j];
                    half.terms[j].x += value.x;
                    half.terms[j].y += value.y;
                    half.terms[j].z += value.z;
                    sums[j].x += value.x;
                    sums[j].y += value.y;
                    sums[j].z += value.z;
                    if (j == 0) {
                        if (k < 4) diffuse[k] = value;
                        value = diffuse[k%4];
                    } else if (j == 1) {
                        if (k < 8) specular[k] = value;
                        value = specular[k%8];
                    }
                    rgb.x += value.x;
                    rgb.y += value.y;
                    rgb.z += value.z;
                }
                p.rgb[0].add(rgb.x/4,k+1);
                p.rgb[1].add(rgb.y/4,k+1);
                p.rgb[2].add(rgb.z/4,k+1);
            }
        }
    }

    ViewportPixel beauty(int count, int hits) const {
        ViewportPixel out{};
        for (unsigned j = 0; j < componentCount; ++j) {
            int n = std::min(count,sampleLimits[j]);
            out.red += sums[j].x/n;
            out.green += sums[j].y/n;
            out.blue += sums[j].z/n;
        }
        out.alpha = float(hits)/(count/4);
        return out;
    }
};

int wmain(int argc, wchar_t** argv) {
    if (argc != 7 && (argc != 8 || std::wstring(argv[7]) != L"regular")) {
        puts("statbench HDR CSV MESH SIZE RUNS glass|opaque [regular]");
        return 1;
    }
    const bool regular = argc == 8;
    if (regular && (cameraAaSamples != 4 || sampleLimits != SampleLimits{16,32,256,256,256,256})) return 6;
    int size = _wtoi(argv[4]), runs = _wtoi(argv[5]);
    std::wstring mode(argv[6]);
    if (size <= 0 || size > 4096 || runs < 1 || (mode != L"glass" && mode != L"opaque")) return 1;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    environments.resize(1);
    auto& env = environments[0].emplace();
    env.rotation = {0,1,0,1};
    if (!env.sky.load(argv[1],{},1) || !env.direct.load(argv[2])) return 2;
    waltzkin::setGgxEnergyTable(indirect::integrateBrdf(),indirect::lutSize);
    waltzkin::setDielectricAlbedoTable(indirect::integrateDielectricAlbedo(),indirect::lutSize);
    Sphere model{{},3.75f,{}};
    model.material.baseColor = {1,1,1};
    model.material.transmission = mode == L"glass" ? 1.f : 0.f;
    model.material.roughness = .25f;
    model.mesh = waltzkin::Mesh::load(argv[3],{},model.radius);
    if (!model.mesh) return 3;
    std::vector<Sphere> objects{model};
    yaw = pi;
    renderSize = {size,size};
    auto camera = currentCamera();
    auto eye = camera.eye();
    for (int run = 0; run < runs; ++run) {
        std::vector<Accumulator> pixels(size*size);
        std::vector<RegularPixel> state(regular ? pixels.size() : 0);
        int start = 0;
        for (int count : {32,256}) {
            renderPixelRanges(pixels.size(), [&](size_t begin, size_t end) {
                for (size_t i = begin; i < end; ++i) {
                    auto& p = pixels[i];
                    if (regular) {
                        state[i].sample(p,int(i),run,start,count,camera,env,objects);
                        continue;
                    }
                    for (int k = start; k < count; ++k) {
                        uint32_t seed = uint32_t(i) ^ (run * 0x278dde6du) ^ ((k+1)*0x9e3779b9u);
                        auto rng = randomBits(seed);
                        float dx = random01(rng), dy = random01(rng);
                        auto ray = primaryRay(int(i)%size,int(i)/size,renderSize,camera,dx,dy);
                        waltzkin::Vec3 normal{}, shading{}, position{}, rgb{};
                        if (auto hit = intersectScene(objects,eye,ray,normal,position,nullptr,&shading)) {
                            ++p.hits;
                            p.normal.x += normal.x;
                            p.normal.y += normal.y;
                            p.normal.z += normal.z;
                            rgb = sampleSurface(env,objects,position,normal,shading,{-ray.x,-ray.y,-ray.z},
                                *hit,k,1,seed,rng,false,true,waltzkin::MetalScattering::KullaConty).sum(allLightingComponents);
                        }
                        p.rgb[0].add(rgb.x,k+1);
                        p.rgb[1].add(rgb.y,k+1);
                        p.rgb[2].add(rgb.z,k+1);
                    }
                }
                return true;
            });
            start = count;
            std::vector<ViewportPixel> raw(pixels.size());
            for (size_t i = 0; i < pixels.size(); ++i) {
                auto& p = pixels[i];
                if (regular) {
                    raw[i] = state[i].beauty(count,p.hits);
                    continue;
                }
                raw[i] = {float(p.rgb[0].sum/count),float(p.rgb[1].sum/count),
                          float(p.rgb[2].sum/count),float(p.hits)/count};
            }
            auto name = (regular ? "regular_" : "stat_") + std::filesystem::path(mode).string() + "_" + std::to_string(size)
                        + "_" + std::to_string(run) + "_" + std::to_string(count);
            auto save = [&](const char* ext, const auto& image) {
                std::ofstream f(name+ext,std::ios::binary);
                f.write((const char*)image.data(),image.size()*sizeof(ViewportPixel));
                if (!f) std::exit(4);
            };
            if (regular) {
                std::ofstream out(name+".halves",std::ios::binary);
                for (const auto& pixel : state) {
                    for (const auto& half : pixel.halves) {
                        float row[8]{};
                        for (unsigned j = 0; j < componentCount; ++j) {
                            int n = std::min(count,sampleLimits[j])/2;
                            row[0] += half.terms[j].x/n;
                            row[1] += half.terms[j].y/n;
                            row[2] += half.terms[j].z/n;
                        }
                        for (int j = 0; j < 5; ++j) row[j+3] = half.features[j]/(count/8);
                        out.write(reinterpret_cast<const char*>(row),sizeof(row));
                    }
                }
                if (!out) return 7;
            }
            save(".raw",raw);
            using Clock = std::chrono::steady_clock;
            auto oidn = raw;
            auto tic = Clock::now();
            if (!denoiseHdr(std::filesystem::current_path(),renderSize,oidn)) return 5;
            auto mid = Clock::now();
            auto filtered = statistical(pixels,raw,size,regular ? count/4 : count,false);
            auto end = Clock::now();
            auto symmetric = statistical(pixels,raw,size,regular ? count/4 : count,true);
            auto finish = Clock::now();
            save(".sym",symmetric);
            save(".oidn",oidn);
            save(".stat",filtered);
            double a = std::chrono::duration<double,std::milli>(mid-tic).count();
            double b = std::chrono::duration<double,std::milli>(end-mid).count();
            double c = std::chrono::duration<double,std::milli>(finish-end).count();
            std::ofstream(name+".time") << a << " " << b << " " << c;
            printf("%s %.2f %.2f\n",name.c_str(),a,b);
            fflush(stdout);
        }
    }
}
