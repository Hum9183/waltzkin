// Compare Smith walks with energy-normalized single scattering.
// Uses the CPU integrator's sampler, not a Blender binary or a baked LUT.
#include "../src/main.cpp"

namespace {
using V = waltzkin::Vec3;
const int paths = 2000000;

DielectricScatter sample(V n, V v, float eta, bool single, std::uint32_t& rng)
{
    // Conditioning on first-hit escape divides the single-scatter density
    // by its integral at this incidence, including reflection and refraction.
    for (int i=0; i<256; ++i) {
        const auto hit = sampleDielectricBoundary(n,v,0.25f,eta,rng);
        if (hit && (!single || hit->microfacetHits == 1)) return *hit;
    }
    throw std::runtime_error("Boundary failed to escape");
}

void measure(float ior, bool single, const DirectLight* light)
{
    std::uint32_t rng = 8132;
    int transmitted = 0, grazing = 0, entered = 0, repeated = 0;
    int bins[6]{};
    int cone[3]{};
    const Sphere s{{},0.72f,{}};
    for (int i=0; i<paths; ++i) {
        // Glass to air at 45 degrees, beyond the smooth critical angle for IOR 1.49.
        const auto flat = sample({0,0,1},unitVector({1,0,1}),1/ior,single,rng);
        if (flat.transmitted) {
            ++transmitted;
            if (-flat.direction.z < 0.5f) ++grazing;
        }
        // Orthographic camera, uniform projected disk. Keep transmission paths only.
        const float u = random01(rng);
        V n{std::sqrt(u),0,std::sqrt(1-u)};
        V view{0,0,1};
        if (light) {
            // Lower row, 70-pixel disk in the default 900px perspective camera.
            const float col = ior<1.4f ? 0.f : ior<1.48f ? 1.f : ior<2.f ? 2.f : 3.f;
            const float az = 2*pi*random01(rng);
            const float radius = 70*std::sqrt(u);
            const float scale = std::tan(25*pi/180)/450;
            const V camera{-2.475f+1.65f*col,1.65f,9};
            const V ray = unitVector({(267-178*col-radius*std::cos(az))*scale,
                                      (-178-radius*std::sin(az))*scale,-1});
            const float dist = intersectSphere(s,camera,ray);
            if (dist<=0) throw std::runtime_error("Camera missed sphere");
            n = unitVector({camera.x+dist*ray.x,camera.y+dist*ray.y,camera.z+dist*ray.z});
            view = {-ray.x,-ray.y,-ray.z};
        }
        V p{n.x*s.radius,n.y*s.radius,n.z*s.radius};
        auto event = sample(n,view,ior,single,rng);
        if (!event.transmitted) continue;
        ++entered;
        for (int bounce=0; ; ++bounce) {
            if (bounce == 4096) throw std::runtime_error("Trapped path");
            const V d = event.direction;
            const float offset = bounce ? 0.0001f : -0.0001f;
            const V origin{p.x+offset*n.x,p.y+offset*n.y,p.z+offset*n.z};
            const float t = intersectSphere(s,origin,d);
            if (t <= 0) throw std::runtime_error("Missed sphere");
            p = {origin.x+t*d.x,origin.y+t*d.y,origin.z+t*d.z};
            n = unitVector({-p.x,-p.y,-p.z});
            event = sample(n,{-d.x,-d.y,-d.z},1/ior,single,rng);
            if (event.transmitted) {
                repeated += bounce > 0;
                const float angle = std::acos(std::clamp(event.direction.z,-1.f,1.f));
                if (light && dot(event.direction,light->direction)>std::cos(5*pi/180))
                    ++cone[std::min(bounce,2)];
                ++bins[std::min(5,int(angle*6/pi))];
                break;
            }
        }
    }
    std::printf("%.3f %s flat_T %.3f flat_T_60_90 %.3f entry %.3f internal %.3f bins",
                ior,single?"normalized":"walk",100.*transmitted/paths,100.*grazing/paths,
                100.*entered/paths,100.*repeated/entered);
    for (int n : bins) std::printf(" %.3f",100.*n/paths);
    if (light) std::printf(" 5deg hits (0/1/2+ reflections) %d %d %d",cone[0],cone[1],cone[2]);
    std::puts("");
}
}

int main(int argc, char** argv)
{
    DirectLight light{};
    if (argc>1 && !light.load(argv[1])) return 2;
    for (float ior : {1.333f,1.458f,1.49f,2.417f})
        for (bool single : {false,true}) measure(ior,single,argc>1 ? &light : nullptr);
}
