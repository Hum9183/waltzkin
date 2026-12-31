// Radial SSS response to a normally incident pencil beam. Included by glass_furnace.cpp.
namespace profile {
constexpr int batches = 128, samples = 1 << 18;
// Optical radii, in mean free paths. Keep the tail for conservation checks.
constexpr double edges[] = {.01, .05, .1, .25, .5, 1., 2., 3., 5., 8., 10., 15., 20.};
constexpr size_t bins = std::size(edges) + 1;
// Angular spatial frequencies (radians per mean free path).
constexpr double frequencies[] = {.25, .5, 1., 2., 4., 8.};
struct Batch {
    double flux[2][bins]{};
    double spectrum[std::size(frequencies)]{};
    double spec = 0, leak = 0;
    void tally(double radius, double energy, bool single)
    {
        const auto index = std::upper_bound(std::begin(edges),std::end(edges),radius) - edges;
        flux[single ? 0 : 1][index] += energy;
        // Isotropy allows analytical averaging of the azimuth.
        for (size_t k=0; k<std::size(frequencies); ++k)
            spectrum[k] += energy * _j0(frequencies[k]*radius);
    }
};

// Independent forward walk. Infinite plane at z=0, z>0 inside, double precision.
// Sample the scattering distance, absorb continuously, and split the boundary
// deterministically. No mesh, ray offset, renderer RNG, BSDF or path weights.
void reference(Batch& result, int batch)
{
    std::mt19937_64 engine(740000 + batch);
    std::uniform_real_distribution<double> uniform(0,1);
    std::exponential_distribution<double> scattering(.9);
    for (int i=0; i<samples; ++i) {
        double x=0, y=0, z=scattering(engine);
        result.spec += .04;
        double weight = .96 * std::exp(-.1*z);
        for (int bounce=1; ; ++bounce) {
            if (weight < .05) {
                if (uniform(engine) >= weight/.05) break;
                weight = .05;
            }
            const double mu = 2*uniform(engine)-1;
            const double phi = 6.283185307179586 * uniform(engine);
            const double sine = std::sqrt(1-mu*mu);
            const double dx = sine*std::cos(phi), dy = sine*std::sin(phi);
            const double d = scattering(engine);
            const double next = z + d*mu;
            if (next < 0) {
                const double cos2 = 1 - 2.25*sine*sine;
                if (cos2 > 0) {
                    const double a = -mu, b = std::sqrt(cos2);
                    const double rs = (1.5*a-b)/(1.5*a+b);
                    const double rp = (a-1.5*b)/(a+1.5*b);
                    const double f = (rs*rs+rp*rp)/2;
                    const double t = z/a;
                    result.tally(std::hypot(x+t*dx,y+t*dy),
                                 weight * (1-f) * std::exp(-.1*t), bounce==1);
                    weight *= f;
                }
            }
            // Mirror the remainder of a crossing step. Its full length is d.
            z = std::abs(next);
            x += d*dx;
            y += d*dy;
            weight *= std::exp(-.1*d);
        }
    }
}

bool measure(const EnvironmentLighting& env)
{
    auto cube = furnaceCube();
    if (!cube.mesh) return false;
    auto& m = cube.material;
    m.roughness = 0;
    m.ior = 1.5f;
    m.scatteringAlbedo = {.9f,.9f,.9f};
    constexpr waltzkin::Vec3 n{0,0,1};
    std::printf("PROFILE %d %d",batches,samples);
    for (double r : edges) std::printf(" %.6g",r);
    std::puts("");
    std::printf("FREQUENCIES");
    for (double k : frequencies) std::printf(" %.6g",k);
    std::puts("");
    const float radius = cube.radius;
    for (int id : {0,32,64,128,-128}) {
        // Negative ID is a test-only control at fixed optical depth. With a
        // mesh and an empty scene the radius sets only the offset and the
        // near-plane roundoff guard in walkSubsurface. Do not resize the BVH.
        cube.radius = id < 0 ? radius*.25f : radius;
        const int depth = std::abs(id);
        const double shift = 1. - (1.f - cube.radius*1.e-6f);
        std::printf("OFFSET %d %.12g\n", id, shift*depth);
        std::array<Batch,batches> data{};
        const float length = depth ? 1.f/depth : 1.f;
        m.meanFreePath = {length,length,length};
        lut::parallel(batches,[&](int b) {
            auto& row = data[b];
            if (!depth) return reference(row,b);
            rgbWalk::Scope shared(false);
            // Pair the three mesh scales. The forward simulation is independent.
            std::mt19937 seeds(730000+b);
            for (int i=0; i<samples; ++i) {
                std::uint32_t rng = seeds();
                spherePath = {};
                const auto light = traceSurface(env,{},n,n,n,n,cube,false,2,rng,false,true,
                                                MetalScattering::KullaConty);
                const auto p = spherePath.exitPosition;
                if (p.z < .99999f) {
                    row.leak += light.sum(allLightingComponents).x;
                    continue;
                }
                row.spec += light.terms[3].x;
                row.tally(std::hypot(double(p.x),double(p.y))*depth,
                          light.terms[subsurfaceTerm].x,spherePath.volumeHits==1);
            }
        });
        // Per-batch values allow uncertainty estimates for sums and ratios.
        for (const auto& row : data) {
            std::printf("RADIAL %d %.12g %.12g",id,row.spec/samples,row.leak/samples);
            for (const auto& order : row.flux)
                for (double sum : order) std::printf(" %.12g",sum/samples);
            for (double sum : row.spectrum) std::printf(" %.12g",sum/samples);
            std::puts("");
        }
        std::fflush(stdout);
    }
    return true;
}
}
