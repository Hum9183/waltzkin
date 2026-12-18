#define WALTZKIN_MESH_FURNACE
#include "../src/main.cpp"

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2 && argc != 3) return 2;
    if (argc == 3) meshBiasScale = static_cast<float>(_wtof(argv[2]));
    if (!(meshBiasScale>0 && std::isfinite(meshBiasScale))) return 2;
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
    Sphere model{{},3.75f,{}};
    model.material.transmission = 1;
    model.material.roughness = 0;
    model.mesh = waltzkin::Mesh::load(argv[1],{},model.radius);
    if (!model.mesh) return 3;
    const std::vector<Sphere> scene{model};
    constexpr int workers = 8, samples = 131072;
    struct Stats {
        int hits=0, misses=0, roulette=0, limit=0, invalid=0;
        double sum[33]{}, square[33]{};
    } stats[workers];
    std::thread threads[workers];
    for (int j=0; j<workers; ++j) threads[j]=std::thread([&,j] {
        auto& m=stats[j];
        std::uint32_t sequence=90210+j;
        for (int i=0; i<samples; ++i) {
            const float x=(2*random01(sequence)-1)*std::tan(25*pi/180);
            const float y=(2*random01(sequence)-1)*std::tan(25*pi/180);
            auto seed=randomBits(sequence);
            const auto ray=unitVector({x,y,-1});
            waltzkin::Vec3 pos{}, n{};
            auto hit=intersectScene(scene,{0,0,9},ray,n,pos);
            if (!hit) continue;
            ++m.hits;
            meshVisits=meshMiss=meshRoulette=0;
            const auto c=traceSurface(env,scene,pos,n,n,{-ray.x,-ray.y,-ray.z},*hit,true,32,
                                      seed,false,true,waltzkin::MetalScattering::KullaConty).sum(allLightingComponents);
            if (!std::isfinite(c.x) || c.x<0 || c.x!=c.y || c.x!=c.z) ++m.invalid;
            m.misses+=meshMiss;
            m.roulette+=meshRoulette;
            if (c.x==0 && !meshMiss && !meshRoulette) ++m.limit;
            // A shorter trace has the identical prefix and contributes zero at the cutoff.
            m.sum[meshVisits]+=c.x;
            m.square[meshVisits]+=double(c.x)*c.x;
        }
    });
    for (auto& t:threads) t.join();
    Stats total;
    for (auto& m:stats) {
        total.hits+=m.hits;
        total.misses+=m.misses;
        total.roulette+=m.roulette;
        total.limit+=m.limit;
        total.invalid+=m.invalid;
    }
    printf("hits %d missed_inside %d roulette %d other_zero %d invalid %d\n",
           total.hits,total.misses,total.roulette,total.limit,total.invalid);
    if (!total.hits || total.invalid) return 4;
    double sum=0, square=0;
    for (int d=1; d<=32; ++d) {
        for (auto& m:stats) { sum+=m.sum[d]; square+=m.square[d]; }
        const double mean=sum/total.hits;
        if ((d&(d-1))==0) printf("depth %d mean %.8f SE %.8f\n",d,mean,
            std::sqrt(std::max(0.,square/total.hits-mean*mean)/(total.hits-1)));
    }
    return 0;
}
