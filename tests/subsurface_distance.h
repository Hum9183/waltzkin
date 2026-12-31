// Test-only change of measure for the light-side flight of an RGB connection.
// The existing forward/reverse MIS partition stays fixed in both estimators.
namespace distanceTest {
using V = waltzkin::Vec3;

struct Flight {
    float t;
    double weight;
};

Flight sample(V i, V k, V v, const waltzkin::Material& material,
              V attenuation, double beta, float coin, float u)
{
    const auto mix = rgbWalk::mixture(material, attenuation);
    const V m = material.meanFreePath;
    const auto exponential = [&](double channel) {
        return -mix.choose(m, channel) * std::log1p(-u);
    };
    // Project in double precision. Subtracting squared lengths loses the
    // perpendicular distance precisely where the peak is narrowest.
    const double x = double(i.x)-k.x, y = double(i.y)-k.y, z = double(i.z)-k.z;
    const double vv = double(v.x)*v.x + double(v.y)*v.y + double(v.z)*v.z;
    const double t0 = (x*v.x + y*v.y + z*v.z)/vv;
    const auto square = [](double a) { return a*a; };
    const double h2 = (square(x-t0*v.x) + square(y-t0*v.y) + square(z-t0*v.z))/vv;
    if (t0 <= 0 || t0*t0 <= h2)
        return {exponential(coin), 1};

    const double h = std::max(1.e-6, std::sqrt(h2));
    const double theta = std::atan(t0/h), span = std::acos(-1.)/2 + theta;
    // Reuse the RGB selector, remapping the exponential branch to [0,1).
    const float t = coin < beta ? float(t0 + h*std::tan(u*span-theta))
                                : exponential((coin-beta)/(1-beta));
    const auto pdf = [t](double length) { return std::exp(-t/length)/length; };
    const double p = mix.eval(pdf(m.x), pdf(m.y), pdf(m.z));
    const double q = h / (span*(h*h + square(t-t0)));
    return {t, p / ((1-beta)*p + beta*q)};
}
} // namespace distanceTest
