// Fixed volume point at (0,0,1). Parameterize exits by (-x,-y,0).
namespace triangleTest {
using namespace plane;
struct Triangle {
    double left, right;
    bool contains(V v) const {
        return v.z>0 && v.x>=left*v.z && v.x+std::abs(v.y)<=right*v.z;
    }
};

struct Reference {
    double mean{}, ordinary{}, reverseVar{}, combined{}, acceptance{};
};

// Area quadrature independent of the directional sampler. Integrate Smith
// height analytically. The two balance terms have independent samples.
Reference integrate(int count,Triangle face,double angle,double alpha,double tau)
{
    const auto nodes=integral::quadrature(count);
    const double e=inv, s=std::sin(angle), c=std::cos(angle);
    const double center=e*s/std::sqrt(1-e*e*s*s);
    const double width=alpha*(1-e*c*std::hypot(1.,center))*(1+center*center);
    const double lo=std::atan((face.left-center)/width);
    const double range=std::atan((face.right-center)/width)-lo;
    const double b=.5*(std::hypot(1.,alpha*s/c)-1);
    Reference m;
    double forwardMean=0;
    for (auto [u,wu]:nodes) {
        const double t=std::tan(lo+range*u), x=center+width*t;
        const double scale=std::hypot(width,x-center);
        const double bound=std::atan((face.right-x)/scale);
        for (auto [v,wv]:nodes) {
            const double f=std::tan(bound*v), y=scale*f;
            const double z=1/std::sqrt(1+x*x+y*y), vl=z*(s*x+c);
            if (z<=e*c || vl<=e) continue;
            const double hx=x*z-e*s, hy=y*z, hz=z-e*c;
            const double len2=hx*hx+hy*hy+hz*hz;
            const double vh=(1-e*vl)/std::sqrt(len2), lh=(vl-e)/std::sqrt(len2);
            const double rs=(vh-e*lh)/(vh+e*lh), rp=(e*vh-lh)/(e*vh+lh);
            const double den=hx*hx+hy*hy+alpha*alpha*hz*hz;
            const double D=alpha*alpha*len2*len2/(circlePi*den*den);
            const double a=.5*(1+std::hypot(1.,alpha*std::hypot(x,y)));
            const auto height=[&](double p) {
                return std::exp(std::lgamma(a+1)+std::lgamma(1+p)-std::lgamma(a+1+p));
            };
            const double value=D*(1-.5*(rs*rs+rp*rp))*vh*lh/(z*a*len2);
            const double areaWeight=2*wu*range*width*(1+t*t)*wv*scale*bound*(1+f*f);
            const double w=areaWeight*z*z*z;
            const double p=phase*std::exp(-tau/z), q=D*lh*vh/(c*(1+b)*len2);
            const double first=w*p*value*height(b), second=w*p*value*value*height(2*b);
            m.mean+=first;
            m.acceptance+=w*q;
            m.ordinary+=second;
            m.reverseVar+=second*p/q;
            forwardMean+=first*p/(p+q);
            m.combined+=second*p/(p+q);
        }
    }
    m.ordinary-=m.mean*m.mean;
    m.reverseVar-=m.mean*m.mean;
    m.combined-=forwardMean*forwardMean+(m.mean-forwardMean)*(m.mean-forwardMean);
    return m;
}

// Reconstruct the competing density for an ordinary walk that hit the face.
double reversePdf(V v,V l,double alpha)
{
    const double x=v.x-double(inv)*l.x, y=v.y, z=v.z-double(inv)*l.z;
    if (z<=0) return 0;
    const double den=x*x+y*y+alpha*alpha*z*z;
    const double area=.5*(l.z+std::hypot(l.z,alpha*l.x));
    return alpha*alpha*std::max(0.,x*l.x+z*l.z)*(x*v.x+y*v.y+z*v.z)/(circlePi*den*den*area);
}

struct Sample { double raw{}, weighted{}; };
Sample ordinary(Triangle face,V l,float alpha,double tau,std::uint32_t& rng)
{
    const float z=2*random01(rng)-1, phi=2*pi*random01(rng);
    const float r=std::sqrt(std::max(0.f,1-z*z));
    const V v{r*std::cos(phi),r*std::sin(phi),z};
    if (!face.contains(v)) return {};
    const double T=std::exp(-tau/z);
    if (random01(rng)>=T) return {};
    const double value=response(v,l,alpha,rng), p=phase*T;
    return {value,value*p/(p+reversePdf(v,l,alpha))};
}

bool check()
{
    bool ok=true;
    constexpr int n=1<<20;
    std::uint32_t walk=712837, light=923723;
    for (float rough : {.1f,.5f,.9f}) for (int degrees : {0,60,85}) {
        const double angle=degrees*circlePi/180, sine=inv*std::sin(angle);
        const double center=sine/std::sqrt(1-sine*sine);
        const V l{float(std::sin(angle)),0,float(std::cos(angle))};
        const float alpha=rough*rough;
        for (double offset : {-.15,0.,.02,.15}) {
            const Triangle face{center+offset,center+offset+.35};
            constexpr double tau=1;
            const auto low=integrate(128,face,angle,alpha,tau), ref=integrate(256,face,angle,alpha,tau);
            int hits=0;
            double sums[3]{}, sum2=0;
            for (int i=0;i<n;++i) {
                const auto a=ordinary(face,l,alpha,tau,walk);
                const auto [v,q]=propose(l,alpha,light);
                double raw=0, mis=a.weighted;
                if (q>0 && face.contains(v)) {
                    ++hits;
                    const double p=phase*std::exp(-tau/v.z);
                    const double value=response(v,l,alpha,light);
                    raw=value*p/q;
                    mis+=value*p/(p+q);
                }
                sums[0]+=a.raw;
                sums[1]+=raw;
                sums[2]+=mis;
                sum2+=mis*mis;
            }
            const double vars[]={ref.ordinary,ref.reverseVar,ref.combined};
            const double drift=std::abs(low.mean/ref.mean-1);
            const double driftVar=std::max({std::abs(low.ordinary/ref.ordinary-1),
                std::abs(low.reverseVar/ref.reverseVar-1),std::abs(low.combined/ref.combined-1)});
            const double rate=double(hits)/n;
            const double zHit=(rate-ref.acceptance)*std::sqrt(n/(ref.acceptance*(1-ref.acceptance)));
            ok &= drift<1e-4 && driftVar<.001 && std::abs(zHit)<5;
            printf("TRI %.1f %d %.2f hit %.7g zHit %.3g drift %.3g varDrift %.3g ref %.9g",
                   rough,degrees,offset,rate,zHit,drift,driftVar,ref.mean);
            for (int j=0;j<3;++j) {
                const double mean=sums[j]/n, z=(mean-ref.mean)*std::sqrt(n/vars[j]);
                printf(" mean %.9g var %.8g z %.4g",mean,vars[j],z);
                ok &= vars[j]>0 && std::abs(z)<5;
            }
            printf(" misVarMC %.7g gain %.6g\n",(sum2-sums[2]*sums[2]/n)/(n-1),ref.ordinary/(2*ref.combined));
        }
    }
    return ok;
}
} // namespace triangleTest
