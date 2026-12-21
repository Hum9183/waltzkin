// Test only. Mix exponential free flights at each collision. The usual
// walk applies albedo once on collision, never on reaching the boundary.
namespace rgbWalk {
thread_local bool enabled = false;

float sample(const waltzkin::Material& material, float boundary, waltzkin::Vec3& weight,
             std::uint32_t& rng)
{
    const auto m = material.meanFreePath;
    const auto a = material.scatteringAlbedo;
    double pr = double(weight.x)*a.x, pg = double(weight.y)*a.y, pb = double(weight.z)*a.z;
    if (pr+pg+pb == 0) pr = pg = pb = 1;
    const double sum = pr+pg+pb;
    const double choice = random01(rng)*sum;
    const float scale = choice < pr ? m.x : choice < pr+pg ? m.y : m.z;
    const float flight = -scale*std::log(1.f-random01(rng));
    const double t = std::min(flight,boundary);
    // A surface hit is a discrete event with probability T, not sigma_t*T.
    const auto pdf = [&](double length) {
        const double transmittance = std::exp(-t/length);
        return flight < boundary ? transmittance/length : transmittance;
    };
    const double r=pdf(m.x), g=pdf(m.y), b=pdf(m.z);
    const double norm = sum/(pr*r+pg*g+pb*b);
    weight = {float(weight.x*r*norm), float(weight.y*g*norm), float(weight.z*b*norm)};
    return flight;
}
}
