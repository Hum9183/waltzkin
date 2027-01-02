// Multi-face single scattering. Project onto slopes (x,y)=(Vx,Vy)/Vz.
// Two adjacent triangles cover the square. A third may occlude part or all
// of the positive diagonal half. A separate opaque mesh clips y>0.
namespace faceTest {
using namespace plane;
using Mesh=waltzkin::Mesh;
using Weights=std::array<double,3>;
struct Scene {
    int count;
    double cut;
    bool shadow;
    std::shared_ptr<const Mesh> faces, blocker;
    double depth(int id) const { return id==2 ? .5 : 1.; }
    int hit(V v,bool testShadow=true) const {
        float t=10;
        V n;
        unsigned slot;
        if (!faces->intersect({0,0,1},{-v.x,-v.y,-v.z},t,n,&slot)) return -1;
        const int id=faces->slots()[slot]=="near" ? 2 : faces->slots()[slot]=="positive" ? 1 : 0;
        if (shadow && testShadow) {
            float farT=10;
            if (blocker->intersect({-v.x*t,-v.y*t,1-v.z*t},{-.8f,0,-.6f},farT,n)) return -2;
        }
        return id;
    }
};

Scene make(double cut,bool shadow)
{
    const auto path=std::filesystem::temp_directory_path()/
        ("waltzkin-faces-"+std::to_string(GetCurrentProcessId())+".obj");
    {
        std::ofstream f(path);
        f<<"v 1 1 0\nv -1 1 0\nv 1 -1 0\nv -1 -1 0\n"
           "usemtl negative\nf 1 2 3\nusemtl positive\nf 2 4 3\n";
        if (cut<2) {
            const double edge=(1-cut)/2;
            f<<"v -0.5 -0.5 0.5\nv "<<edge<<" -0.5 0.5\nv -0.5 "<<edge<<" 0.5\nusemtl near\nf 5 6 7\n";
        }
    }
    const float h=cut<2 ? .25f : 0.f;
    auto faces=Mesh::load(path,{0,0,h},std::sqrt(2+h*h));
    {
        std::ofstream f(path);
        f<<"v -4 -4 0\nv 4 -4 0\nv 4 0 0\nv -4 0 0\nf 1 2 3 4\n";
    }
    auto blocker=Mesh::load(path,{0,-2,-.25f},std::sqrt(20.f));
    std::filesystem::remove(path);
    const int count=cut<2 ? 3 : 2;
    if (!faces || !blocker || int(faces->slots().size())!=count ||
        int(faces->triangleCount())!=count) throw std::runtime_error("Invalid test mesh");
    return {count,cut,shadow,faces,blocker};
}

struct Reference {
    Weights mean{}, second{};
    double total{}, ordinary{}, mis{}, hit{};
};

// Split the projected domain analytically at both diagonals and shadow edge.
// No mesh queries, VNDF sampling or renderer BSDF calls in the reference.
Reference integrate(int order,const Scene& scene,double alpha,const Weights& prob)
{
    const auto nodes=integral::quadrature(order);
    constexpr double s=.8,c=.6,e=inv;
    const double center=e*s/std::sqrt(1-e*e*s*s);
    const double width=alpha*(1-e*c*std::hypot(1.,center))*(1+center*center);
    const double b=.5*(std::hypot(1.,alpha*s/c)-1);
    Reference out;
    double forward=0;
    for (double left : {-1.,-.5,0.,.5}) {
        const double start=std::atan((left-center)/width);
        const double span=std::atan((left+.5-center)/width)-start;
        for (auto [u,wu]:nodes) {
            const double t=std::tan(start+span*u), x=center+width*t;
            const double scale=std::hypot(width,x-center);
            const double extent=std::sqrt(std::max(0.,(s*x+c)*(s*x+c)/(e*e)-1-x*x));
            if (s*x+c<=0 || extent==0) continue;
            for (int i=0;i<scene.count;++i) {
                const double lo=std::max({-1.,-extent,i==0 ? -1. : (i==1 ? -x : scene.cut-x)});
                const double hi=std::min({scene.shadow ? 0. : 1.,extent,i==0 ? -x : (i==1 ? scene.cut-x : 1.)});
                if (hi<=lo) continue;
                const double from=std::atan(lo/scale), range=std::atan(hi/scale)-from;
                for (auto [v,wv]:nodes) {
                    const double f=std::tan(from+range*v), y=scale*f;
                    const double z=1/std::sqrt(1+x*x+y*y), vl=z*(s*x+c);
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
                    const double w=wu*span*width*(1+t*t)*wv*scale*range*(1+f*f)*z*z*z;
                    const double p=phase*std::exp(-scene.depth(i)/z);
                    const double pdf=D*lh*vh/(c*(1+b)*len2), q=prob[i]*pdf;
                    const double first=w*p*value*height(b), second=w*p*value*value*height(2*b);
                    out.mean[i]+=first;
                    out.second[i]+=second*p/(p+q);
                    out.total+=first;
                    out.hit+=w*q;
                    out.ordinary+=second;
                    out.mis+=second*p/(p+q);
                    forward+=first*p/(p+q);
                }
            }
        }
    }
    out.ordinary-=out.total*out.total;
    out.mis-=forward*forward+(out.total-forward)*(out.total-forward);
    return out;
}

bool check()
{
    constexpr V l{.8f,0,.6f};
    constexpr int n=1<<19;
    std::uint32_t walk=87201, light=135007;
    bool ok=true;
    for (double cut : {2.,.5,0.}) for (bool shadow : {false,true}) {
        const auto scene=make(cut,shadow);
        for (float rough : {.1f,.5f,.9f}) {
            const float alpha=rough*rough;
            const int count=scene.count;
            // Independent pilot approximates visible proposal mass per face.
            Weights guided{};
            std::uint32_t pilot=41372;
            constexpr int size=4096;
            for (int i=0;i<size;++i) {
                const auto [v,q]=propose(l,alpha,pilot);
                const int id=q>0 ? scene.hit(v) : -1;
                if (id>=0) ++guided[id];
            }
            const double sum=guided[0]+guided[1]+guided[2];
            for (int i=0;i<count;++i) guided[i]=sum ? .1/count+.9*guided[i]/sum : 1./count;
            for (int mode=0;mode<4;++mode) {
                Weights prob{};
                for (int i=0;i<count;++i)
                    // Mode 3 samples a common direction. No discrete choice.
                    prob[i]=mode==3 ? 1. : mode==0 ? 1./count : mode==1 ? guided[i] :
                            (i==0 ? .9 : .1/(count-1));
                const auto low=integrate(64,scene,alpha,prob), ref=integrate(128,scene,alpha,prob);
                Weights result{};
                int hits=0, hidden=0, blocked=0;
                double total=0,square=0;
                for (int j=0;j<n;++j) {
                    const float z=2*random01(walk)-1, phi=2*pi*random01(walk);
                    const float r=std::sqrt(std::max(0.f,1-z*z));
                    const V d{r*std::cos(phi),r*std::sin(phi),z};
                    const int id=z>0 ? scene.hit(d) : -1;
                    double value=0;
                    if (id>=0) {
                        const double T=std::exp(-scene.depth(id)/z), p=phase*T;
                        if (random01(walk)<T) {
                            const double q=prob[id]*triangleTest::reversePdf(d,l,alpha);
                            value=response(d,l,alpha,walk)*p/(p+q);
                            result[id]+=value;
                        }
                    }
                    const double u=mode==3 ? 0. : random01(light);
                    const int chosen=u<prob[0] ? 0 : (count==2 || u<prob[0]+prob[1] ? 1 : 2);
                    const auto [v,pdf]=propose(l,alpha,light);
                    double extra=0;
                    if (pdf>0) {
                        const int first=scene.hit(v);
                        if (first>=0 && (mode==3 || first==chosen)) {
                            const double p=phase*std::exp(-scene.depth(first)/v.z);
                            extra=response(v,l,alpha,light)*p/(p+prob[first]*pdf);
                            result[first]+=extra;
                            ++hits;
                        } else if (first==-2) ++blocked;
                        else if (chosen==1 && first==2) ++hidden;
                    }
                    total+=value+extra;
                    square+=(value+extra)*(value+extra);
                }
                const double avg=total/n, var=(square-n*avg*avg)/(n-1);
                const double z=(avg-ref.total)*std::sqrt(n/ref.mis);
                const double zh=(double(hits)/n-ref.hit)*std::sqrt(n/(ref.hit*(1-ref.hit)));
                const double drift=std::abs(low.total/ref.total-1), change=std::abs(low.mis/ref.mis-1);
                ok &= drift<.0001 && change<.001 && std::abs(z)<5 && std::abs(zh)<5 &&
                      (cut!=0 || result[1]==0) && (shadow ? blocked>0 : blocked==0) &&
                      (count==2 || mode==3 ? hidden==0 : hidden>0);
                // The sum of second moments bounds the per-face variance.
                double maxFace=0;
                for (int k=0;k<count;++k) {
                    const double err=std::abs(result[k]/n-ref.mean[k]);
                    if (ref.second[k]>0) maxFace=std::max(maxFace,err*std::sqrt(n/ref.second[k]));
                    else ok &= err==0;
                }
                ok &= maxFace<5;
                printf("FACES %.1f %d %.1f %d prob %.5f %.5f %.5f ref %.9g mean %.9g z %.4g hit %.6g zh %.4g hidden %d blocked %d drift %.3g change %.3g var %.8g mc %.8g gain %.6g face %.4g\n",
                    cut,int(shadow),rough,mode,prob[0],prob[1],prob[2],ref.total,avg,z,double(hits)/n,zh,
                    hidden,blocked,drift,change,ref.mis,var,ref.ordinary/(2*ref.mis),maxFace);
            }
        }
    }
    return ok;
}
} // namespace faceTest
