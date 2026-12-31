// Compare convex meshes at matched central thickness. Included by glass_furnace.cpp.
namespace exitShapes {
using V = waltzkin::Vec3;

// Extrude a regular polygon along Y. Its front and back faces are at +/- h,
// so changing the number of sides preserves the normal and chord at (0,0).
Sphere rod(float h, int sides)
{
    const auto file = std::filesystem::temp_directory_path() /
        ("waltzkin-rod-" + std::to_string(GetCurrentProcessId()) + ".obj");
    const double radius = h/std::cos(integral::circlePi/sides);
    std::ofstream out(file);
    out.precision(12);
    for (int y : {-1, 1}) {
        for (int i=0; i<sides; ++i) {
            const double angle = (2*i-1)*integral::circlePi/sides;
            out << "v " << radius*std::sin(angle) << " " << y << " " << radius*std::cos(angle) << "\n";
        }
        out << "v 0 " << y << " 0\n";
    }
    const int cap = sides+1;
    for (int i=1; i<=sides; ++i) {
        const int j = i%sides+1;
        out << "f " << i << " " << j << " " << j+cap << " " << i+cap << "\n"
            << "f " << cap << " " << j << " " << i << "\n"
            << "f " << 2*cap << " " << i+cap << " " << j+cap << "\n";
    }
    out.close();
    Sphere shape{{},float(std::sqrt(1+radius*radius)),{}};
    if (out) shape.mesh = waltzkin::Mesh::load(file,{},shape.radius);
    std::filesystem::remove(file);
    return shape;
}

// Select the incident light by the direction that reached a unit white sky.
// All meshes are convex. No separate disk, direct estimator or denoising.
constexpr int count = 1<<19;
constexpr double cone = .8660254037844386;
struct Result {
    double y{}, sss{}, clear{};
};
constexpr const char* names[] = {"white","back","oblique","front","wide"};
using LightingCases = std::array<Result,std::size(names)>;

bool compare(const EnvironmentLighting& env, const Sphere& shape, float h, int sides, float offset)
{
    const V eye{offset*h,0,2}, ray{0,0,-1}, wo{0,0,1};
    float t = std::numeric_limits<float>::infinity();
    V normal{}, back{};
    if (!shape.mesh->intersect(eye,ray,t,normal)) return false;
    const V p{eye.x,0,2-t};
    float chord = std::numeric_limits<float>::infinity();
    if (!shape.mesh->intersect({p.x,0,p.z-.00001f},ray,chord,back)) return false;
    chord += .00001f;
    if (std::abs(chord-2*p.z) > 1.e-5f ||
        (offset==0 && (normal.z<.99999f || std::abs(chord-2*h)>1.e-5f))) return false;
    std::vector<std::array<LightingCases,2>> paths(count);
    renderPixelRanges(paths.size(),[&](size_t begin,size_t end) {
        rgbWalk::Scope shared(true);
        for (size_t i=begin; i<end; ++i) for (int mode=0; mode<2; ++mode) {
            setTestExit(mode ? ExitTest::DiffuseOnTransmission : ExitTest::Physical);
            std::uint32_t rng = 0x9e3779b9u*unsigned(i+1);
            spherePath = {};
            const auto s = traceSurface(env,{},p,normal,normal,wo,shape,false,2,rng,false,true,
                                        MetalScattering::KullaConty);
            const auto d = spherePath.exit;
            const Result value{lightRate::luminance(s.sum(allLightingComponents)),
                               lightRate::luminance(s.terms[subsurfaceTerm]),
                               lightRate::luminance(s.terms[transmissionTerm])};
            auto& v = paths[i][mode];
            v[0] = value;
            if (d.z < -cone) v[1] = value;
            if (cone*d.x-.5*d.z > cone) v[2] = value;
            if (d.z > cone) v[3] = value;
            if (d.z < -std::sqrt(.5)) v[4] = value;
        }
        setTestExit(ExitTest::Physical);
        return true;
    });
    for (size_t k=0; k<std::size(names); ++k) {
        double a=0, b=0, s=0, clear=0, square=0, squareA=0;
        for (const auto& pair : paths) {
            const auto& x = pair[0][k];
            const auto& y = pair[1][k];
            if (x.clear!=y.clear || !(x.y>=0 && y.y>=0) ||
                std::abs((x.y-y.y)-(x.sss-y.sss))>1.e-6 || (k==0 && x.y!=y.y)) return false;
            a+=x.y; b+=y.y; s+=x.sss; clear+=x.clear;
            square+=(x.y-y.y)*(x.y-y.y);
            squareA+=x.y*x.y;
        }
        a/=count; b/=count;
        const double delta=b-a;
        const double se=std::sqrt(std::max(0.,square/count-delta*delta)/(count-1));
        const double seA=std::sqrt(std::max(0.,squareA/count-a*a)/(count-1));
        if (!(a>0 && b>0 && std::isfinite(a+b+se))) return false;
        std::printf("SHAPE %.2f %d %.2f %.5f %s %.8g %.8g %.8g %.8g %.8g %.8g %.5f\n",
                    20*h,sides,offset,10*chord,names[k],a,b,se,s/count,clear/count,seA,normal.z);
    }
    std::fflush(stdout);
    return true;
}

bool measure(const EnvironmentLighting& env)
{
    assetsDirectory = std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets()) return false;
    const int index = materialIndex("subsurface.skin-10");
    if (index<0) return false;
    for (float h : {.075f,.13f}) for (int sides : {0,4,96,192,384,768,1536}) {
        auto shape = sides ? rod(h,sides) : furnaceCube(false,h);
        if (!shape.mesh || (sides && shape.mesh->triangleCount()!=size_t(4*sides))) return false;
        shape.material = materialLibrary[index].value;
        for (float offset : {0.f,.8f})
            if (!compare(env,shape,h,sides,offset)) return false;
    }
    return true;
}
}
