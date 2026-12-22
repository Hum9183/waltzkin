// Conditional single scattering under an infinite plane. +Z points into the
// medium. L travels into the medium, V points from the exit to the volume point.
namespace plane {
using V = waltzkin::Vec3;
using integral::circlePi;
constexpr float inv=1.f/1.3f;
constexpr double phase=1/(4*circlePi);

struct Moments { double mean{}, second{}, reverseSecond{}; };

// Integrate over interior directions, never sampling or inverting a facet.
// Average Smith height analytically. The ordinary ray survives its free flight
// with probability T, so its second moment contains T, not T squared.
Moments reference(int count,double angle,double alpha,double tau)
{
    const auto nodes=integral::quadrature(count);
    const double e=inv, c=std::cos(angle), s=std::sin(angle);
    const double center=std::asin(e*s), width=alpha*(std::cos(center)-e*c);
    const double lo=std::max(0.,angle-std::acos(e));
    const double hi=std::min(std::acos(e*c),angle+std::acos(e));
    const double b=.5*(std::hypot(1.,alpha*s/c)-1);
    Moments m;
    // Stretch both angular axes near the peak of the refracted lobe.
    for (double end : {lo,hi}) for (auto [u,wu]:nodes) {
        const double range=std::atan((end-center)/width);
        const double t=std::tan(range*u), theta=center+width*t;
        const double z=std::cos(theta), r=std::sin(theta);
        if (r<=0 || z<=e*c) continue;
        const double limit=s==0 ? circlePi : std::acos(std::clamp((e-c*z)/(s*r),-1.,1.));
        const double scale=std::hypot(width,theta-center)/r;
        const double bound=std::atan(limit/scale);
        const double a=.5*(1+std::hypot(1.,alpha*r/z));
        const auto height=[&](double p) {
            return std::exp(std::lgamma(a+1)+std::lgamma(1+p)-std::lgamma(a+1+p));
        };
        const double h1=height(b), h2=height(2*b);
        const double measure=2*wu*std::abs(range)*width*(1+t*t)*r*std::exp(-tau/z);
        for (auto [v,wv]:nodes) {
            const double f=std::tan(bound*v), phi=scale*f;
            const double x=r*std::cos(phi)-e*s, y=r*std::sin(phi), h=z-e*c;
            const double len2=x*x+y*y+h*h;
            const double vl=z*c+r*s*std::cos(phi);
            const double vh=(1-e*vl)/std::sqrt(len2), lh=(vl-e)/std::sqrt(len2);
            if (lh<=0) continue;
            const double rs=(vh-e*lh)/(vh+e*lh), rp=(e*vh-lh)/(e*vh+lh);
            const double den=x*x+y*y+alpha*alpha*h*h;
            const double D=alpha*alpha*len2*len2/(circlePi*den*den);
            const double value=D*(1-.5*(rs*rs+rp*rp))*vh*lh/(z*a*len2);
            const double w=measure*wv*scale*bound*(1+f*f)*phase;
            m.mean+=w*value*h1;
            m.second+=w*value*value*h2;
            // Direction PDF from the light-side VNDF in interior solid angle.
            // One additional T because this proposal integrates survival.
            const double pdf=D*lh*vh/(c*(1+b)*len2);
            m.reverseSecond+=w*value*value*h2*phase*std::exp(-tau/z)/pdf;
        }
    }
    return m;
}

// Sample a visible GGX facet from outside (spherical cap), then refract.
// No exit point search is necessary on the plane. Report density per sr of V.
struct Proposal { V v; double pdf; };
Proposal propose(V l,float alpha,std::uint32_t& rng)
{
    const auto stretched=unitVector({alpha*l.x,alpha*l.y,l.z});
    const float z=1-(1-random01(rng))*(1+stretched.z);
    const float r=std::sqrt(std::max(0.f,1-z*z)), phi=2*pi*random01(rng);
    const auto h=unitVector({alpha*(stretched.x+r*std::cos(phi)),
                             alpha*r*std::sin(phi),stretched.z+z});
    const double lh=dot(l,h);
    if (lh<=0 || h.z<=0) return {};
    const double e=inv, a2=double(alpha)*alpha;
    const double vh=std::sqrt(1-e*e*(1-lh*lh)), k=vh-e*lh;
    const auto v=unitVector({float(e*l.x+k*h.x),float(k*h.y),float(e*l.z+k*h.z)});
    const double area=.5*(l.z+std::hypot(l.z,alpha*l.x));
    const double d=h.x*h.x+h.y*h.y+a2*h.z*h.z;
    const double pdf=a2*lh/(circlePi*d*d*area)*vh/(k*k);
    return {v,pdf};
}

double response(V v,V l,float alpha,std::uint32_t& rng)
{
    const double a2=double(alpha)*alpha, e=inv;
    const double height=std::pow(std::max(1.e-12,double(random01(rng))),
        2.*v.z/(v.z+std::sqrt(v.z*v.z+a2*std::max(0.f,1-v.z*v.z))));
    const double density=dielectricEscapeDensity(v,{-l.x,0,-l.z},alpha,inv,height);
    return density/(e*e);
}

double reverse(V l,float alpha,double tau,std::uint32_t& rng)
{
    const auto [v,pdf]=propose(l,alpha,rng);
    if (pdf<=0) return 0;
    return phase*std::exp(-tau/v.z)*response(v,l,alpha,rng)/pdf;
}

bool check()
{
    bool ok=true;
    std::uint32_t rng=514237;
    constexpr int n=1<<20;
    for (float rough : {.1f,.5f,.9f}) for (int degrees : {0,60,85}) for (double tau : {.1,1.,3.}) {
        const double angle=degrees*circlePi/180;
        const V l{float(std::sin(angle)),0,float(std::cos(angle))};
        const float alpha=rough*rough;
        const auto low=reference(256,angle,alpha,tau), ref=reference(512,angle,alpha,tau);
        const double ordinary=ref.second-ref.mean*ref.mean;
        const double predicted=ref.reverseSecond-ref.mean*ref.mean;
        const double lowVar=low.reverseSecond-low.mean*low.mean;
        const double change=std::abs(lowVar/predicted-1);
        Moments m;
        for (int i=0;i<n;++i) {
            const double x=reverse(l,alpha,tau,rng);
            m.mean+=x;
            m.second+=x*x;
        }
        m.mean/=n;
        const double var=(m.second-n*m.mean*m.mean)/(n-1);
        const double drift=std::abs(low.mean-ref.mean);
        const double drift2=std::abs(low.second/ref.second-1);
        const double se=std::sqrt(predicted/n);
        printf("PLANE %.1f %d %.1f ref %.9g mean %.9g drift %.4g drift2 %.4g z %.4g ordinary %.8g reverseMC %.8g reverse %.8g ratio %.7g change %.4g\n",
               rough,degrees,tau,ref.mean,m.mean,drift/ref.mean,drift2,(m.mean-ref.mean)/se,ordinary,var,predicted,ordinary/predicted,change);
        ok &= predicted>0 && change<.01 && ordinary>0 && var>0 && drift<1.e-4*ref.mean && drift2<1.e-4 &&
              std::abs(m.mean-ref.mean)<5*se+drift;
    }
    return ok;
}
} // namespace plane
