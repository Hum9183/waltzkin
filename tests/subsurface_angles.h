// Legendre moments of the exit direction for a fixed start on the +Z axis.
namespace integral {
constexpr float offsetRadius=.5f;
constexpr int degree=48;
using Moments=std::array<double,degree+1>;

void accumulateMoment(Moments& sum, double x, double w)
{
    double prev=0, p=w;
    for (int l=0;l<=degree;++l) {
        sum[l]+=p;
        const double next=((2*l+1)*x*p-l*prev)/(l+1);
        prev=p;
        p=next;
    }
}

// Radius R of j and distance d from i. The logarithmic distance coordinate
// cancels 1/d in the joint density R exp(-d/m)/(2 a m d).
Moments firstFlight(const Rule& nodes, double R, double m)
{
    Moments result{};
    const double a=offsetRadius, lo=std::abs(R-a), width=std::log((R+a)/lo);
    for (auto [x,w]:nodes) {
        const double d=lo*std::exp(width*x);
        accumulateMoment(result,(R*R+a*a-d*d)/(2*R*a),w*width*R*std::exp(-d/m)/(2*a*m));
    }
    return result;
}

// Average over the facet directions at fixed incidence, keeping the two
// components of the external direction in the ray/normal plane.
struct Exit { double along, across, weight; };
Moments angularReference(Case test, int n)
{
    const Rule nodes=quadrature(n);
    const Rule facets=quadrature(n/2);
    std::vector<Moments> rows(3*n);
    lut::parallel(3*n,[&](int row) {
        const double split=std::asin(1./test.eta);
        const double cuts[]={0,std::asin(double(offsetRadius)),split,circlePi/2};
        const double lo=cuts[row/n], hi=cuts[row/n+1];
        const auto [x,w]=nodes[row%n];
        const double u=std::sin(x*circlePi/2);
        const double angle=lo+u*u*(hi-lo), c=std::cos(angle), p=std::sin(angle);
        const double jacobian=circlePi/2*std::sin(x*circlePi);
        std::vector<Exit> exits;
        escape(facets,angle,test.eta,double(test.roughness)*test.roughness,
               [&](double u,double v,double weight){exits.push_back({u,v,weight});});
        // Integrate along the chord. Break at R=a to resolve the logarithm.
        const double end=circlePi/2-angle;
        const double mid=p<offsetRadius ? std::acos(p/offsetRadius) : 0;
        for (int part=0;part<2;++part) {
            const double start=part ? mid : 0, stop=part ? end : mid;
            if (start>=stop) continue;
            for (auto [v,wv]:nodes) {
                const double theta=mid+(part ? 1 : -1)*(stop-start)*v*v;
                const double R=p/std::cos(theta), mu=std::sin(theta);
                const auto first=firstFlight(nodes,R,test.m);
                Moments last{};
                const double plus=std::exp(-(c-R*mu)/test.m);
                const double minus=std::exp(-(c+R*mu)/test.m);
                for (auto e:exits) {
                    const double base=e.across*std::cos(theta);
                    accumulateMoment(last,base+mu*e.along,plus*e.weight);
                    accumulateMoment(last,base-mu*e.along,minus*e.weight);
                }
                const double weight=w*jacobian*(hi-lo)*c*wv*(stop-start)*v;
                for (int l=0;l<=degree;++l) rows[row][l]+=weight*first[l]*last[l];
            }
        }
    });
    Moments total{};
    for (const auto& row:rows)
        for (int l=0;l<=degree;++l) total[l]+=row[l];
    return total;
}

double disk(const Moments& moments, double angle, int limit)
{
    Moments axis{}, cap{};
    accumulateMoment(axis,std::cos(angle),1);
    const double cosRadius=std::cos(.265*circlePi/180);
    for (auto [x,w]:quadrature(26))
        accumulateMoment(cap,cosRadius+x*(1-cosRadius),2*w/(1+cosRadius));
    double sum=0;
    for (int l=0;l<=limit;++l) sum+=(2*l+1)*axis[l]*moments[l]*cap[l];
    return sum/(4*circlePi);
}

bool angles()
{
    bool ok=true;
    for (float rough:{.1f,.5f,.9f}) {
        const Case test{1.5f,rough,.25f,false};
        const auto coarse=angularReference(test,120), fine=angularReference(test,152);
        for (int i=0;i<=4;++i) {
            const double angle=i*circlePi/4;
            const double ref=disk(fine,angle,degree), low=disk(coarse,angle,degree);
            const double truncated=disk(fine,angle,degree*3/4);
            printf("rough %.2f angle %d coarse %.9g truncated %.9g reference %.9g\n",
                   rough,i*45,low,truncated,ref);
            const double drift=std::max(std::abs(ref-low),std::abs(ref-truncated));
            ok &= ref>0 && drift<.001*ref;
            ok &= compare(test,ref,drift,rough<.2f ? 512 : 128,91201+1024*i,offsetRadius,angle);
        }
    }
    return ok;
}
} // namespace integral
