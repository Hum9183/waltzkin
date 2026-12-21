// Mix exponential free flights at each collision. The usual
// walk applies albedo once on collision, never on reaching the boundary.
namespace rgbWalk {
thread_local bool enabled = false;

// Each worker reads only its render job's snapshot, including recursive hits.
struct Scope {
    bool saved=enabled;
    explicit Scope(bool active) { enabled=active; }
    ~Scope() { enabled=saved; }
};

using V = waltzkin::Vec3;
struct Mixture {
    double r,g,b;
    double eval(double x,double y,double z) const { return r*x+g*y+b*z; }
    float choose(V m,double u) const { return u<r ? m.x : u<r+g ? m.y : m.z; }
};

Mixture mixture(const waltzkin::Material& material,V weight)
{
    const auto a = material.scatteringAlbedo;
    double pr = double(weight.x)*a.x, pg = double(weight.y)*a.y, pb = double(weight.z)*a.z;
    if (pr+pg+pb == 0) pr = pg = pb = 1;
    const double sum = pr+pg+pb;
    return {pr/sum,pg/sum,pb/sum};
}

// Compare both proposals before cancelling any channel-specific extinction.
// The second flight uses the mixture AFTER the collision at j.
double balance(const waltzkin::Material& material,V weight,double r,double t,
               double forward,double backward,V* connection)
{
    const auto q=mixture(material,weight);
    const auto m=material.meanFreePath, a=material.scatteringAlbedo;
    const double fr=std::exp(-r/m.x)/m.x, fg=std::exp(-r/m.y)/m.y, fb=std::exp(-r/m.z)/m.z;
    const double tr=std::exp(-t/m.x), tg=std::exp(-t/m.y), tb=std::exp(-t/m.z);
    const double collision=q.eval(fr,fg,fb);
    const double norm=q.eval(fr*a.x,fg*a.y,fb*a.z);
    if (!(norm>0)) return 1;
    const double boundary=q.eval(fr*a.x*tr,fg*a.y*tg,fb*a.z*tb)/norm;
    const double reverse=q.eval(tr/m.x,tg/m.y,tb/m.z);
    const double f=forward*collision*boundary;
    const double total=f+backward*reverse;
    if (!(total>0)) return 1;
    if (connection) {
        // Fold the channel likelihood ratio into the forward balance weight.
        *connection={float(weight.x*forward*fr*tr/total),float(weight.y*forward*fg*tg/total),
                     float(weight.z*forward*fb*tb/total)};
    }
    return f/total;
}

float sample(const waltzkin::Material& material, float boundary, V& weight, std::uint32_t& rng)
{
    const auto m=material.meanFreePath;
    const auto q=mixture(material,weight);
    const float scale=q.choose(m,random01(rng));
    const float flight = -scale*std::log(1.f-random01(rng));
    const double t = std::min(flight,boundary);
    // A surface hit is a discrete event with probability T, not sigma_t*T.
    const auto pdf = [&](double length) {
        const double transmittance = std::exp(-t/length);
        return flight < boundary ? transmittance/length : transmittance;
    };
    const double r=pdf(m.x), g=pdf(m.y), b=pdf(m.z);
    const double norm = 1/q.eval(r,g,b);
    weight = {float(weight.x*r*norm), float(weight.y*g*norm), float(weight.z*b*norm)};
    return flight;
}
}
