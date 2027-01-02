// Top-down subdivision for a closed homogeneous sphere or triangle mesh.
// Koerner et al. (2016), sections 4-5. The terminal event is one GGX facet.
#ifdef WALTZKIN_SSS_EXIT_TEST
#include "../tests/subsurface/subsurface_distance.h"
#endif

namespace snee {
using V = waltzkin::Vec3;
V sub(V a,V b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
V advance(V a,V b,float t) { return {a.x+t*b.x,a.y+t*b.y,a.z+t*b.z}; }
struct Sampler {
    float rate;
    std::uint32_t stream;
    bool checkVisibility;
    bool lightCap=false;
    std::uint32_t capStream=stream ^ 0x65c27d91u;
#ifdef WALTZKIN_SSS_EXIT_TEST
    struct Collision { V x, weight; float throughput; };
    Collision* audit=nullptr;
    std::uint32_t* exitStates=nullptr;
    V capAdded{},capRemoved{};
    std::array<V,3>* capExtras=nullptr;
    std::uint32_t extraStream=0;
    V added{}, removed{}, retained{};
    // Ordinary exit samples after MIS. A subdivision always adds another
    // collision to a segment that already has one.
    V single{}, consecutive{}, other{};
    // Boundary reflections before/after the single collision, then exit facet.
    std::array<V,8> singlePaths{};
    double distanceMix=0;
#endif
};

float connectionRate(const Sphere& sphere, const DirectLight& light, unsigned active)
{
    const auto& m = sphere.material;
    if (!(active & subsurfaceComponent) || m.thinWalled ||
        m.meanFreePath.x <= 0 || m.ior <= 1 || !roughDielectric(m) || !light.enabled())
        return 0;
    return m.roughness < .3f ? 1.f : m.roughness < .7f ? .5f : .25f;
}

// Keep additional connections independent of the camera and ordinary walk RNGs.
std::optional<Sampler> cameraSampler(const SubsurfaceSettings& settings, const Sphere& sphere,
                                     const DirectLight& light, unsigned active,
                                     std::uint32_t seed, bool checkVisibility)
{
    const bool useSnee = settings.useSnee();
    const bool useCap = settings.useSingleMis() && sphere.mesh;
    if (!useSnee && !useCap) return std::nullopt;
    const float rate = connectionRate(sphere, light, active);
    if (rate == 0) return std::nullopt;
    return Sampler{useSnee ? rate : 0.f, seed ^ 0x73bca452u, checkVisibility, useCap};
}

struct Segment {
    V previous{},last{},previousWeight{},lastWeight{};
    unsigned hits=0;
    float flight=0;
};
constexpr double uniform=1.0/(4*pi);

double probability(float rate,const Sphere& s,V i,float m)
{
    // Distance to the bounding sphere is not a lower bound on mesh depth.
    if (s.mesh) return rate;
    const V v=sub(i,s.center);
    const double depth=std::max(0.f,s.radius-std::sqrt(dot(v,v)));
    return rate*std::exp(-depth/m);
}

// First collision after entry only. Sample a projected GGX about the
// disk sample, truncated at cos(theta) > 1/IOR. Width is not roughness.
constexpr double capWidth2=.25*.25;
double capMass(double e)
{
    return (1-e*e)/(1-e*e+capWidth2*e*e);
}

// Both estimators use the same solid-angle densities. For the added
// connection include spectral survival here, once, without a flight draw.
double capBalance(const Sphere& s,V weight,float m,double t,double c,V* added=nullptr)
{
    const double e=1.f/s.material.ior;
    if (c<=e) return 1;
    const double den=1+(capWidth2-1)*c*c;
    const double q=capWidth2*c/(pi*den*den*capMass(e));
    if (!rgbWalk::enabled) {
        const double p=uniform*std::exp(-t/m);
        if (added) *added=advance({},weight,float(p/(p+q)));
        return p/(p+q);
    }
    const V scale=s.material.meanFreePath;
    const double r=std::exp(-t/scale.x),g=std::exp(-t/scale.y),b=std::exp(-t/scale.z);
    const double p=uniform*rgbWalk::mixture(s.material,weight).eval(r,g,b);
    if (added) {
        const double f=uniform/(p+q);
        *added={float(weight.x*r*f),float(weight.y*g*f),float(weight.z*b*f)};
    }
    return p/(p+q);
}

void connectCap(Sampler& sampler,const Sphere& s,V x,V weight,float m,float alpha,float throughput,
                const DirectLight& light,const std::vector<Sphere>& scene,V& out)
{
#ifdef WALTZKIN_SSS_EXIT_TEST
    if (sampler.audit) *sampler.audit++={x,weight,throughput};
#endif
    auto u=[&] {return random01(sampler.capStream);};
    float axial;
    const float a=u(),b=u(),inv=1/s.material.ior;
    const V l=light.sample(a,b,axial);
    const double h=u()*capMass(inv);
    const double c=1/std::sqrt(1+capWidth2*h/(1-h));
    const double r=std::sqrt(1-c*c),phi=2*pi*u();
    const V axis=unitVector(cross(std::abs(l.y)<.99f?V{0,1,0}:V{1,0,0},l));
    const V d=unitVector(advance(advance(advance({},l,float(c)),axis,float(r*std::cos(phi))),
                                 cross(l,axis),float(r*std::sin(phi))));
    V n;
    float t=std::numeric_limits<float>::infinity();
    if (!s.mesh->intersect(x,d,t,n) || dot(n,l)>=0 || dot(d,l)<=inv) return;
    V attenuation{};
    capBalance(s,weight,m,t,dot(d,l),&attenuation);
    if (!hasEnergy(attenuation)) return;
    const V tangent=unitVector(cross(std::abs(n.y)<.99f?V{0,1,0}:V{1,0,0},n));
    const V bitangent=cross(n,tangent);
    const float z=std::clamp(-dot(n,d),0.f,1.f);
    const double height=std::pow(std::max(1.e-12,1.-u()),
        2.*z/(z+std::sqrt(z*z+alpha*alpha*(1-z*z))));
    const double density=dielectricEscapeDensity({-dot(tangent,d),-dot(bitangent,d),z},
        {dot(tangent,l),dot(bitangent,l),dot(n,l)},alpha,inv,height);
    if (density<=0) return;
    const V vis=sampler.checkVisibility ?
        shadowTransmission(scene,advance(advance(x,d,t),n,-.0001f),l) : V{1,1,1};
    const V rgb=product(attenuation,product(vis,light.illuminanceLux));
    const float factor=float(throughput*density/(inv*inv*sceneUnitLuminance*axial));
    out=advance(out,rgb,factor);
#ifdef WALTZKIN_SSS_EXIT_TEST
    sampler.added=advance(sampler.added,rgb,factor);
    sampler.capAdded=advance(sampler.capAdded,rgb,factor);
#endif
}

// Trace from the interior, avoiding a ray starting exactly on a triangle.
// Both proposals must see the same first boundary, including in concavities.
bool firstBoundary(const Sphere& s,V origin,V direction,float distance)
{
    V normal;
    float hit=std::numeric_limits<float>::infinity();
    return s.mesh->intersect(origin,direction,hit,normal) &&
           std::abs(hit-distance)<=s.radius*2.e-6f;
}

bool clearSegment(const Sphere& s,V i,V j)
{
    const V delta=sub(j,i);
    V normal;
    float limit=1;
    return !s.mesh->intersect(i,delta,limit,normal);
}

// Compare densities in dV(j) dA(k). The light and height samples are shared.
// Common t^-2 cancels. v points from k towards j, n is the outward normal.
double forwardWeight(float rate,const Sphere& s,V i,V k,V n,V v,V l,double r,double t,
                     float m,float alpha,bool sampledExit=false, V startWeight={}, V* connection=nullptr)
{
    const V delta=sub(i,k);
    const double d2=dot(delta,delta);
    const double cv=-dot(n,v), ck=-dot(n,delta);
    if (d2<=0 || cv<=0 || ck<=0 || r<=0 || t<=0 || dot(n,l)<=0) return 1;
    const double eta=s.material.ior;
    const V h=unitVector(advance(l,v,float(eta)));
    const double ch=-dot(n,h), vh=dot(v,h), lh=dot(l,h);
    if (ch<=0 || vh<=0 || lh>=0) return 1;
    const V tangent=cross(n,h);
    const double a2=double(alpha)*alpha;
    const double denom=dot(tangent,tangent)+a2*ch*ch;
    const double jac=eta*eta*vh/((lh+eta*vh)*(lh+eta*vh));
    const double pdfV=ch*a2/(pi*denom*denom)*jac;
    if (s.mesh && !sampledExit &&
        !firstBoundary(s,i,unitVector(sub(k,i)),float(std::sqrt(d2)))) return 1;
    // Distance is exponential from k, rejected beyond the opposite wall.
    const double b=probability(rate,s,i,m)*ck/(d2*std::sqrt(d2))*pdfV;
    if (rgbWalk::enabled)
        return rgbWalk::balance(s.material,startWeight,r,t,uniform*cv/(r*r),b,connection);
    // Only scalar flights can cancel exp(-t/m)/m from both densities.
    const double f=uniform*cv*std::exp(-r/m)/(r*r);
    return b>0 ? f/(f+b) : 1;
}

void connect(Sampler& sampler,const Sphere& s,V i,V attenuation,float m,float alpha,float throughput,
             const DirectLight& light,const std::vector<Sphere>& scene,V& out)
{
    auto u=[&] {return random01(sampler.stream);};
    if (u()>=probability(sampler.rate,s,i,m)) return;
    const float z=2*u()-1, phi=2*pi*u(), radial=std::sqrt(std::max(0.f,1-z*z));
    const V probe{radial*std::cos(phi),radial*std::sin(phi),z};
    V k,n;
    if (s.mesh) {
        float d=std::numeric_limits<float>::infinity();
        if (!s.mesh->intersect(i,probe,d,n)) return;
        k=advance(i,probe,d);
        n={-n.x,-n.y,-n.z}; // intersect returns the ray-facing geometric normal.
    } else {
        const V p=sub(i,s.center);
        const float b=dot(p,probe);
        const float d=std::sqrt(std::max(0.f,b*b+s.radius*s.radius-dot(p,p)))-b;
        if (!(d>0)) return;
        k=advance(i,probe,d);
        n=unitVector(sub(k,s.center));
    }
    float axial;
    const float x=u(), y=u();
    const V l=light.sample(x,y,axial);
    if (dot(n,l)<=0) return;
    const V axis=std::abs(n.y)<.99f ? V{0,1,0} : V{1,0,0};
    const V a=unitVector(cross(axis,n)), c=cross(n,a);
    const float q=u(), slope=alpha*std::sqrt(q/(1-q)), az=2*pi*u();
    const V h=unitVector(advance(advance(n,a,slope*std::cos(az)),c,slope*std::sin(az)));
    const float cosL=dot(l,h), inv=1/s.material.ior;
    if (cosL<=0) return;
    const float scale=inv*cosL-std::sqrt(1-inv*inv*(1-cosL*cosL));
    const V v=unitVector({scale*h.x-inv*l.x,scale*h.y-inv*l.y,scale*h.z-inv*l.z});
    const float cv=-dot(n,v);
    float t;
#ifdef WALTZKIN_SSS_EXIT_TEST
    double distanceWeight=1;
    if (rgbWalk::enabled && sampler.distanceMix>0) {
        const float coin=u(), flight=u();
        const auto sampled=distanceTest::sample(i,k,v,s.material,attenuation,sampler.distanceMix,coin,flight);
        distanceWeight=sampled.weight;
        t=sampled.t;
    } else
#endif
    {
        float reverseM=m;
        if (rgbWalk::enabled)
            reverseM=rgbWalk::mixture(s.material,attenuation).choose(s.material.meanFreePath,u());
        t=-reverseM*std::log1p(-u());
    }
    if (t<=0 || cv<=0 || (!s.mesh && t>=2*s.radius*cv)) return;
    const V j=advance(k,v,t), delta=sub(j,i);
    if (s.mesh && (!clearSegment(s,i,j) || !firstBoundary(s,j,{-v.x,-v.y,-v.z},t))) return;
    const double r=std::sqrt(dot(delta,delta));
    V connection{};
    double w=forwardWeight(sampler.rate,s,i,k,n,v,l,r,t,m,alpha,true,attenuation,&connection);
    if (rgbWalk::enabled) {
        attenuation=connection;
        if (!hasEnergy(attenuation)) return;
        w=1;
    }
    if (w<=0) return;
    const double height=std::pow(std::max(1.e-12,double(u())),
        2.*cv/(cv+std::sqrt(cv*cv+alpha*alpha*std::max(0.f,1-cv*cv))));
    const auto local=[&](V dir) {return V{dot(a,dir),-dot(c,dir),-dot(n,dir)};};
    const double density=dielectricEscapeDensity(local(v),local(l),alpha,inv,height);
    const V vis=sampler.checkVisibility ? shadowTransmission(scene,advance(k,n,.0001f),l) : V{1,1,1};
    const auto rgb=product(product(attenuation,s.material.scatteringAlbedo),product(vis,light.illuminanceLux));
    float factor=float(throughput*w*density/(inv*inv*sceneUnitLuminance*axial));
#ifdef WALTZKIN_SSS_EXIT_TEST
    factor=float(factor*distanceWeight);
#endif
    out=advance(out,rgb,factor);
#ifdef WALTZKIN_SSS_EXIT_TEST
    sampler.added=advance(sampler.added,rgb,factor);
#endif
}
} // namespace snee
