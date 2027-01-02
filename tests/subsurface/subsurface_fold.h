// Extrude the (X,Z) profile along Y. World position is (-X,Y,-Z).
// The two front-facing panels have different normals. The other panels
// fold back and can block both legs of a connection.
namespace foldTest {
using namespace plane;
constexpr V sun{-.8f,0,-.6f};
struct Panel {
    double start,end,m,b;
    float alpha;
    double norm() const { return std::hypot(1.,m); }
    V local(V v) const {
        return {float((v.x+m*v.z)/norm()),v.y,float((v.z-m*v.x)/norm())};
    }
    V world(V v) const {
        return {float((v.x-m*v.z)/norm()),v.y,float((v.z+m*v.x)/norm())};
    }
    V light() const { return local({.8f,0,.6f}); }
    double slope(double x) const { return ((1+m*m)*x+m*b)/b; }
};

struct Scene {
    Panel faces[2];
    std::shared_ptr<const waltzkin::Mesh> mesh;
    // -1 miss, -2 internal occlusion, -3 external self-shadow.
    int trace(V v,int chosen,float& t) const {
        V normal;
        unsigned slot;
        t=100;
        if (!mesh->intersect({},{-v.x,-v.y,-v.z},t,normal,&slot)) return -1;
        const auto& name=mesh->slots()[slot];
        const int id=name=="p0" ? 0 : name=="p2" ? 1 : -1;
        if (chosen>=0 && chosen!=id) {
            const auto& panel=faces[chosen];
            const double distance=panel.b/(v.z-panel.m*v.x);
            const double x=distance*v.x;
            return distance>t && x>=panel.start && x<=panel.end && std::abs(distance*v.y)<=2 ? -2 : -1;
        }
        if (id<0) return -1;
        const V pos=snee::advance({-t*v.x,-t*v.y,-t*v.z},sun,1.e-5f);
        float farT=100;
        return mesh->intersect(pos,sun,farT,normal) ? -3 : id;
    }
};

Scene make()
{
    const auto file=std::filesystem::temp_directory_path()/
        ("waltzkin-fold-"+std::to_string(GetCurrentProcessId())+".obj");
    {
        std::ofstream f(file);
        const double x[]={-1,.75,.875,1.625,1.875}, z[]={1,1,1.25,1,1.5};
        for (int i=0;i<5;++i)
            for (int y : {-2,2}) f<<"v "<<-x[i]<<" "<<y<<" "<<-z[i]<<"\n";
        for (int i=0;i<4;++i) {
            const int k=2*i+1;
            f<<"usemtl p"<<i<<"\nf "<<k<<" "<<k+1<<" "<<k+3<<" "<<k+2<<"\n";
        }
    }
    auto mesh=waltzkin::Mesh::load(file,{-.4375f,0,-1.25f},std::sqrt(1.4375f*1.4375f+4.0625f));
    std::filesystem::remove(file);
    if (!mesh || mesh->triangleCount()!=8 || mesh->slots().size()!=4)
        throw std::runtime_error("Invalid folded mesh");
    return {{{-1,.75,0,1,0},{.875,1.625,-1./3,37./24,0}},mesh};
}

struct Ref {
    double mean{}, second{}, forward{}, accept{}, internal{}, external{};
};

// In cross section the first hit has increasing X/Z beyond all previous
// peaks. A clear outward ray has X-4Z/3 below every subsequent minimum.
Ref integrate(int order,const Panel& face,int id,double probability)
{
    const auto nodes=integral::quadrature(order);
    const double s=(.8+.6*face.m)/face.norm(),c=(.6-.8*face.m)/face.norm();
    const double depth=face.b/face.norm(),alpha=face.alpha,e=inv;
    const double center=e*s/std::sqrt(1-e*e*s*s);
    const double width=alpha*(1-e*c*std::hypot(1.,center))*(1+center*center);
    const double b=.5*(std::hypot(1.,alpha*s/c)-1);
    const double first=id ? .75*face.b/(1-.75*face.m) : face.start;
    const double last=((id ? -.125 : .875-4*1.25/3)+4*face.b/3)/(1-4*face.m/3);
    const double edge[]={face.start,first,last,face.end};
    Ref out;
    for (int region=0;region<3;++region) {
        const double start=std::atan((face.slope(edge[region])-center)/width);
        const double span=std::atan((face.slope(edge[region+1])-center)/width)-start;
        if (span<=0) continue;
        for (auto [u,wu]:nodes) {
            const double t=std::tan(start+span*u), x=center+width*t;
            const double scale=std::hypot(width,x-center);
            const double limit=std::min((s*x+c)*(s*x+c)/(e*e),1/(e*e*c*c))-1-x*x;
            if (s*x+c<=0 || limit<=0) continue;
            const double range=std::atan(std::min(2/depth,std::sqrt(limit))/scale);
            for (auto [v,wv]:nodes) {
                const double f=std::tan(range*v), y=scale*f;
                const double z=1/std::sqrt(1+x*x+y*y), vl=z*(s*x+c);
                const double hx=x*z-e*s, hy=y*z, hz=z-e*c;
                const double len2=hx*hx+hy*hy+hz*hz;
                const double vh=(1-e*vl)/std::sqrt(len2), lh=(vl-e)/std::sqrt(len2);
                const double den=hx*hx+hy*hy+alpha*alpha*hz*hz;
                const double D=alpha*alpha*len2*len2/(circlePi*den*den);
                const double w=2*wu*span*width*(1+t*t)*wv*scale*range*(1+f*f)*z*z*z;
                const double q=probability*D*lh*vh/(c*(1+b)*len2);
                if (region==0) { out.internal+=w*q; continue; }
                if (region==2) { out.external+=w*q; continue; }
                out.accept+=w*q;
                const double rs=(vh-e*lh)/(vh+e*lh), rp=(e*vh-lh)/(e*vh+lh);
                const double a=.5*(1+std::hypot(1.,alpha*std::hypot(x,y)));
                const auto height=[&](double p) {
                    return std::exp(std::lgamma(a+1)+std::lgamma(1+p)-std::lgamma(a+1+p));
                };
                const double value=D*(1-.5*(rs*rs+rp*rp))*vh*lh/(z*a*len2);
                const double p=phase*std::exp(-depth/z);
                const double term=w*p*value*height(b);
                out.mean+=term;
                out.forward+=term*p/(p+q);
                out.second+=w*p*p*value*value*height(2*b)/(p+q);
            }
        }
    }
    return out;
}

bool check()
{
    auto scene=make();
    constexpr int n=1<<20;
    std::uint32_t walk=325981,light=972353;
    bool ok=true;
    // Test both sides of the inner silhouette and the two shadow edges.
    for (int k=0;k<2;++k) {
        const auto& f=scene.faces[k];
        const double start=k ? .925 : -1.;
        const double end=k ? 139./104 : 13./24;
        for (double edge : {start,end}) for (double dx : {-.0001,.0001}) {
            if (!k && edge==start) continue;
            const double x=edge+dx;
            for (float y : {-1.5f,0.f,1.5f}) {
                const V v=unitVector({float(x),y,float(f.b+f.m*x)});
                float t=0;
                const int expected=x<start ? -2 : x>end ? -3 : k;
                if (scene.trace(v,k,t)!=expected) {
                    printf("Visibility mismatch panel %d x %.8g y %.3g\n",k,x,y);
                    ok=false;
                }
            }
        }
    }
    for (float ra : {.1f,.5f,.9f}) for (float rb : {.1f,.5f,.9f}) {
        scene.faces[0].alpha=ra*ra;
        scene.faces[1].alpha=rb*rb;
        for (double prob : {.1,.5,.9}) {
            const double probs[]={prob,1-prob};
            double sums[2]{},sum2=0;
            int hits[2]{},hidden[2]{},blocked[2]{};
            for (int i=0;i<n;++i) {
                const float z=2*random01(walk)-1, phi=2*pi*random01(walk);
                const float r=std::sqrt(std::max(0.f,1-z*z));
                const V v{r*std::cos(phi),r*std::sin(phi),z};
                float t=0;
                const int hit=z>0 ? scene.trace(v,-1,t) : -1;
                double results[2]{};
                if (hit>=0 && random01(walk)<std::exp(-double(t))) {
                    const auto& f=scene.faces[hit];
                    const auto d=f.local(v);
                    const double p=phase*std::exp(-double(t));
                    const double q=probs[hit]*triangleTest::reversePdf(d,f.light(),f.alpha);
                    results[hit]=response(d,f.light(),f.alpha,walk)*p/(p+q);
                }
                const int k=random01(light)<prob ? 0 : 1;
                const auto& f=scene.faces[k];
                const auto [d,pdf]=propose(f.light(),f.alpha,light);
                const int id=pdf>0 ? scene.trace(f.world(d),k,t) : -1;
                if (id==-2) ++hidden[k];
                if (id==-3) ++blocked[k];
                if (id==k) {
                    ++hits[k];
                    const double p=phase*std::exp(-double(t));
                    results[k]+=response(d,f.light(),f.alpha,light)*p/(p+probs[k]*pdf);
                }
                for (int j=0;j<2;++j) {
                    sums[j]+=results[j];
                }
                sum2+=(results[0]+results[1])*(results[0]+results[1]);
            }
            double mean=0,forward=0,second=0,drift=0,maxZ=0;
            for (int k=0;k<2;++k) {
                const auto low=integrate(128,scene.faces[k],k,probs[k]);
                const auto ref=integrate(256,scene.faces[k],k,probs[k]);
                const auto sq=[](double x){return x*x;};
                const double var=ref.second-sq(ref.forward)-sq(ref.mean-ref.forward);
                drift=std::max({drift,std::abs(low.mean/ref.mean-1),std::abs(low.second/ref.second-1)});
                mean+=ref.mean;
                forward+=ref.forward;
                second+=ref.second;
                const auto rate=[&](int count,double p) {
                    if (p==0) return count==0 ? 0. : 1.e9;
                    return (count-n*p)/std::sqrt(n*p*(1-p));
                };
                const double a=rate(hits[k],ref.accept),b=rate(hidden[k],ref.internal),c=rate(blocked[k],ref.external);
                const double z=(sums[k]/n-ref.mean)*std::sqrt(n/var);
                maxZ=std::max({maxZ,std::abs(a),std::abs(b),std::abs(c),std::abs(z)});
                printf("PANEL %.1f %.1f %.1f %d ref %.8g avg %.8g z %.3g hit %d internal %d external %d scores %.3g %.3g %.3g\n",
                    ra,rb,prob,k,ref.mean,sums[k]/n,z,hits[k],hidden[k],blocked[k],a,b,c);
                ok &= std::isfinite(a+b+c+z);
            }
            const double var=second-forward*forward-(mean-forward)*(mean-forward);
            const double avg=(sums[0]+sums[1])/n,z=(avg-mean)*std::sqrt(n/var);
            printf("FOLD %.1f %.1f %.1f ref %.9g mean %.9g z %.4g var %.8g mc %.8g drift %.3g maxZ %.4g\n",
                ra,rb,prob,mean,avg,z,var,(sum2-n*avg*avg)/(n-1),drift,maxZ);
            ok &= drift<1.e-4 && std::abs(z)<5 && maxZ<5;
        }
    }
    return ok;
}
} // namespace foldTest
