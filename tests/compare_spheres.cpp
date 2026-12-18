#define WALTZKIN_COMPARE_SPHERES
#define WALTZKIN_MESH_FURNACE
#include "../src/main.cpp"


namespace {
using waltzkin::Vec3;
constexpr float radius = 3.75f;
struct Face { Vec3 a,b,c; };

Vec3 mid(Vec3 a, Vec3 b) { return unitVector({a.x+b.x,a.y+b.y,a.z+b.z}); }

// Start with a regular octahedron. Every new vertex lies on the analytic sphere.
std::shared_ptr<const waltzkin::Mesh> makeSphere(int level)
{
    std::vector<Face> faces;
    for (float x : {-1.f,1.f}) for (float y : {-1.f,1.f}) for (float z : {-1.f,1.f}) {
        Face f{{x,0,0},{0,y,0},{0,0,z}};
        if (x*y*z<0) std::swap(f.a,f.b);
        faces.push_back(f);
    }
    for (int i=0; i<level; ++i) {
        std::vector<Face> next;
        next.reserve(4*faces.size());
        for (auto f : faces) {
            auto ab=mid(f.a,f.b), bc=mid(f.b,f.c), ca=mid(f.c,f.a);
            next.insert(next.end(),{{f.a,ab,ca},{ab,f.b,bc},{ca,bc,f.c},{ab,bc,ca}});
        }
        faces.swap(next);
    }
    const auto path = std::filesystem::temp_directory_path() /
        ("waltzkin-sphere-"+std::to_string(GetCurrentProcessId())+".ply");
    {
        std::ofstream out(path,std::ios::binary);
        out << "ply\nformat binary_little_endian 1.0\nelement vertex " << 3*faces.size()
            << "\nproperty float x\nproperty float y\nproperty float z\nelement face "
            << faces.size() << "\nproperty list uchar int vertex_indices\nend_header\n";
        static_assert(sizeof(Face)==9*sizeof(float));
        out.write(reinterpret_cast<const char*>(faces.data()),faces.size()*sizeof(Face));
        for (unsigned i=0;i<faces.size();++i) {
            unsigned ids[]{3*i,3*i+1,3*i+2};
            out.put(3).write(reinterpret_cast<const char*>(ids),sizeof(ids));
        }
        if (!out) return {};
    }
    auto mesh=waltzkin::Mesh::load(path,{},radius);
    std::filesystem::remove(path);
    return mesh;
}

struct Sample {
    bool hit{};
    int misses{},roulette{};
    SpherePath path{};
    Vec3 value{1,1,1};
};

Sample evaluate(const EnvironmentLighting& env, const std::vector<Sphere>& scene, Vec3 ray, unsigned seed)
{
    Vec3 n{},p{};
    auto hit=intersectScene(scene,{0,0,9},ray,n,p);
    if (!hit) return {};
    spherePath={};
    meshMiss=meshVisits=meshRoulette=0;
    auto value=traceSurface(env,scene,p,n,n,{-ray.x,-ray.y,-ray.z},*hit,true,8,seed,false,true,waltzkin::MetalScattering::KullaConty)
        .sum(allLightingComponents);
    return {true,meshMiss,meshRoulette,spherePath,value};
}

struct Moment {
    double sum=0,square=0;
    void add(double v) { sum+=v; square+=v*v; }
    double se(double n) const { return std::sqrt(std::max(0.,square-sum*sum/n)/(n*(n-1))); }
};

bool compare(const EnvironmentLighting& env, int level)
{
    Sphere ball{{},radius,{}};
    ball.material.transmission=1;
    ball.material.roughness=0;
    ball.material.ior=1.5f;
    // R: furnace. G: 50% transmittance over one diameter.
    ball.material.absorption.y=std::log(2.f)/(2*radius);
    const std::vector<Sphere> reference{ball};
    ball.mesh=makeSphere(level);
    if (!ball.mesh || ball.mesh->triangleCount()!=(8u<<(2*level))) return false;
    const std::vector<Sphere> scene{ball};
    int hits=0,lost=0,extra=0,misses=0,different=0;
    int killed=0;
    double length=0,green=0,refWhite=0;
    Moment white,delta;
    std::vector<double> angles;
    unsigned sequence=80517;
    for (int i=0;i<262144;++i) {
        float x=(2*random01(sequence)-1)*std::tan(25*pi/180);
        float y=(2*random01(sequence)-1)*std::tan(25*pi/180);
        auto ray=unitVector({x,y,-1});
        unsigned seed=randomBits(sequence);
        auto a=evaluate(env,reference,ray,seed), b=evaluate(env,scene,ray,seed);
        if (!a.hit) { extra+=b.hit; continue; }
        ++hits;
        lost+=!b.hit;
        misses+=b.misses;
        white.add(b.value.x);
        killed+=b.roulette;
        refWhite+=a.value.x;
        green+=a.value.y;
        delta.add(b.value.y-a.value.y);
        if (!b.hit) continue;
        different+=a.path.segments!=b.path.segments;
        if (a.path.segments!=1 || b.path.segments!=1 || a.value.x<=0 || b.value.x<=0) continue;
        auto u=a.path.exit,v=b.path.exit;
        const Vec3 d{u.x-v.x,u.y-v.y,u.z-v.z};
        angles.push_back(360./pi*std::asin(std::min(1.,0.5*std::sqrt(dot(d,d)))));
        length+=std::abs(b.path.length/a.path.length-1);
    }
    if (angles.empty()) return false;
    std::sort(angles.begin(),angles.end());
    const double n=hits;
    printf("RR %d killed %d whiteRef %.7f ",comparisonRouletteStart,killed,refWhite/n);
    printf("%zu hits %d lost %d extra %d miss %d different %d TT %zu median %.5f p95 %.5f length_pct %.6f white %.7f SE %.7f Gref %.7f delta %.7f SE %.7f\n",
        ball.mesh->triangleCount(),hits,lost,extra,misses,different,angles.size(),angles[angles.size()/2],
        angles[angles.size()*95/100],100*length/angles.size(),white.sum/n,white.se(n),green/n,delta.sum/n,delta.se(n));
    return std::isfinite(white.sum+delta.sum+length) && (level<8 ||
        (angles[angles.size()*95/100]<1 && length/angles.size()<0.005 && std::abs(delta.sum/n)<0.002));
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
    for (int start : {8,256,4096}) {
        comparisonRouletteStart=start;
        if (start==4096) {
            if (!compare(env,8)) return 1;
        } else {
            for (int level : {3,5,7,8}) if (!compare(env,level)) return 1;
        }
    }
    return 0;
}
