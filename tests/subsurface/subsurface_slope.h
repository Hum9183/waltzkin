// Structured bounding volume hierarchy on the two planes of the fold.
// Bounds are rectangles in panel coordinates. Each leaf holds two triangles.
namespace slopeTest {
using namespace plane;
using foldTest::Scene;
using foldTest::Panel;
constexpr int side=16, count=4*side*side;
struct Point { double x,y,z; };
Point slope(const Panel& f,double u,double v)
{
    const double x=f.slope(f.start+u*(f.end-f.start));
    const double y=(4*v-2)*f.norm()/f.b;
    const double z=1/std::sqrt(1+x*x+y*y);
    const V l=f.light();
    // Homogeneous slope coordinates stretched to unit GGX. Vertices
    // outside the upper hemisphere are clamped for scoring only.
    return {x*z-inv*l.x,y*z,f.alpha*std::max(1.e-7,z-inv*l.z)};
}

// Projected solid angle of the spherical polygon divided by pi.
double edge(Point a,Point b)
{
    const double x=a.y*b.z-a.z*b.y,y=a.z*b.x-a.x*b.z,z=a.x*b.y-a.y*b.x;
    const double r=std::sqrt(x*x+y*y+z*z);
    return r==0 ? 0 : z*std::atan2(r,a.x*b.x+a.y*b.y+a.z*b.z)/r;
}

// Group four coplanar bounds at a time. Split large angular footprints
// before approximating their slope image by straight edges.
struct Box {
    int panel,x,y,size;
    Box child(int k) const {
        const int half=size/2;
        return {panel,x+half*(k%2),y+half*(k/2),half};
    }
    int base() const { return 2*((panel*side+y)*side+x); }
    int branch(int id) const {
        if (size==1) return id%2;
        return (id/2%side>=x+size/2)+2*(id/(2*side)%side>=y+size/2);
    }
    std::array<double,2> mass(const Scene& scene) const {
        const auto& f=scene.faces[panel];
        const double u=double(x)/side,v=double(y)/side,w=double(size)/side;
        const auto a=slope(f,u,v),b=slope(f,u+w,v),c=slope(f,u,v+w),d=slope(f,u+w,v+w);
        const double diag=edge(b,c);
        return {std::abs(edge(a,b)+diag+edge(c,a))/(2*circlePi),
                std::abs(edge(b,d)+edge(d,c)-diag)/(2*circlePi)};
    }
};

int index(const Panel& f,int k,V v,float t)
{
    const double u=std::clamp((t*v.x-f.start)/(f.end-f.start),0.,1.)*side;
    const double w=std::clamp((t*v.y+2)/4.,0.,1.)*side;
    const int x=std::min(side-1,int(u)),y=std::min(side-1,int(w));
    return Box{k,x,y,1}.base()+int(u-x+w-y>1);
}

struct Selection { int id; double probability; };
struct Guide {
    const Scene& scene;
    int mode;
    std::array<double,count> pdf{},cdf{};
    Guide(const Scene& s,int m):scene(s),mode(m) {
        if (mode!=1) return;
        double sum=0;
        for (int i=0;i<count;i+=2) {
            const Box b{i/(count/2),i/2%side,i/(2*side)%side,1};
            const auto p=b.mass(scene);
            pdf[i]=p[0]; pdf[i+1]=p[1];
            sum+=p[0]+p[1];
        }
        double total=0;
        for (int i=0;i<count;++i) {
            pdf[i]=sum>0 ? .95*pdf[i]/sum+.05/count : 1./count;
            cdf[i]=total+=pdf[i];
        }
    }
    // Remap a single variate along the chosen path. For an ordinary hit,
    // follow the same branches in reverse-PDF evaluation without a draw.
    Selection select(double u,int target=-1) const {
        if (mode==3) return {target>=0 ? target : int(u*2)*(count/2),.5};
        if (mode==0) return {target>=0 ? target : int(u*count),1./count};
        if (mode==1) {
            const int i=target>=0 ? target : int(std::upper_bound(cdf.begin(),cdf.end()-1,u)-cdf.begin());
            return {i,pdf[i]};
        }
        if (mode==4) {
            double mass[2]{};
            for (int k=0;k<2;++k) for (int i=0;i<16;++i) {
                const auto p=Box{k,i%4*(side/4),i/4*(side/4),side/4}.mass(scene);
                mass[k]+=p[0]+p[1];
            }
            const double sum=mass[0]+mass[1];
            const double p=sum>0 ? .025+.95*mass[0]/sum : .5;
            const int k=target>=0 ? target/(count/2) : int(u>=p);
            return {target>=0 ? target : k*(count/2),k ? 1-p : p};
        }
        const bool uniform=u<.05 && target<0;
        if (uniform) target=int(u*count/.05);
        else u=(u-.05)/.95;
        double probability=1;
        Box b{-1,0,0,side};
        for (;;) {
            const bool root=b.panel<0,leaf=b.size==1;
            const int n=root ? 32 : leaf ? 2 : 4;
            double weights[32],sum=0;
            // Flatten the first two quadtree levels to evaluate the 32
            // coarse bounds only once per query.
            const auto top=[](int i) {
                return Box{i/16,(i%4)*side/4,(i/4%4)*side/4,side/4};
            };
            if (leaf) {
                const auto p=b.mass(scene);
                weights[0]=p[0]; weights[1]=p[1];
                sum=p[0]+p[1];
            } else for (int j=0;j<n;++j) {
                const auto p=(root ? top(j) : b.child(j)).mass(scene);
                sum+=weights[j]=p[0]+p[1];
            }
            if (!(sum>0)) {
                for (int j=0;j<n;++j) weights[j]=1;
                sum=n;
            }
            int k=0;
            if (target>=0) k=root ? (target/(2*side)/(side/4))*4+target/2%side/(side/4) : b.branch(target);
            else {
                u*=sum;
                while (k<n-1 && u>=weights[k]) u-=weights[k++];
                u/=weights[k];
            }
            probability*=weights[k]/sum;
            if (leaf) return {b.base()+k,.95*probability+.05/count};
            b=root ? top(k) : b.child(k);
        }
    }
};

#include "subsurface_inside.h"

bool check(bool inside=false)
{
    auto scene=foldTest::make();
    constexpr int n=1<<18;
    bool ok=true;
    for (const auto rough : {std::pair{.1f,.1f},std::pair{.1f,.5f},std::pair{.5f,.1f},
                             std::pair{.5f,.5f},std::pair{.9f,.9f}}) {
        scene.faces[0].alpha=rough.first*rough.first;
        scene.faces[1].alpha=rough.second*rough.second;
        const auto a=foldTest::integrate(256,scene.faces[0],0,.5);
        const auto b=foldTest::integrate(256,scene.faces[1],1,.5);
        const double ref=a.mean+b.mean;
        for (int test=0;test<(inside ? 4 : 5);++test) {
            const int mode=inside ? (test==3 ? 4 : 2) : test;
            const bool conditional=inside && (test==1 || test==2);
            long long attempts=0;
            int rounded=0;
            const auto begin=std::chrono::steady_clock::now();
            double checksum=0;
            constexpr int queries=1024;
            std::uint32_t seed=451399;
            for (int i=0;i<queries;++i) {
                Guide cold(scene,mode);
                checksum+=cold.select(random01(seed)).probability;
            }
            ok &= checksum>0;
            const double us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/queries;
            Guide guide(scene,mode);
            double mass=0,massB=0;
            for (int i=0;i<count;++i) {
                const auto sel=guide.select(0,i);
                ok &= sel.id==i && sel.probability>0;
                if (mode>=3 && i%(count/2)) continue;
                mass+=sel.probability;
                if (i>=count/2) massB+=sel.probability;
            }
            ok &= std::abs(mass-1)<1e-10;
            std::uint32_t walk=356781,light=934723;
            int matched=0,accepted=0;
            double total=0,square=0,termB=0;
            int drawnB=0;
            const auto start=std::chrono::steady_clock::now();
            for (int j=0;j<n;++j) {
                const float z=2*random01(walk)-1,phi=2*pi*random01(walk);
                const float r=std::sqrt(std::max(0.f,1-z*z));
                const V v{r*std::cos(phi),r*std::sin(phi),z};
                float t=0;
                const int id=z>0 ? scene.trace(v,-1,t) : -1;
                double value=0;
                if (id>=0 && random01(walk)<std::exp(-double(t))) {
                    const auto& f=scene.faces[id];
                    const V d=f.local(v);
                    const auto sel=guide.select(0,index(f,id,v,t));
                    const double q=sel.probability*(conditional ? Inside(f,sel.id,test==1).pdf(d)
                                                                 : triangleTest::reversePdf(d,f.light(),f.alpha));
                    const double p=phase*std::exp(-double(t));
                    value=response(d,f.light(),f.alpha,walk)*p/(p+q);
                    if (id) termB+=value;
                }
                const auto sel=guide.select(random01(light));
                if (j<64) ok &= sel.probability==guide.select(0,sel.id).probability;
                const int k=sel.id/(count/2);
                drawnB+=k;
                const auto& f=scene.faces[k];
                const auto [d,pdf]=conditional ? Inside(f,sel.id,test==1).draw(light,attempts)
                                               : propose(f.light(),f.alpha,light);
                const V world=f.world(d);
                const double distance=f.b/(world.z-f.m*world.x);
                if (conditional) {
                    // Check containment in barycentric coordinates after
                    // float world/local conversion, including edge rounding.
                    const double x=((distance*world.x-f.start)/(f.end-f.start))*side-sel.id/2%side;
                    const double y=(distance*world.y+2)*side/4-sel.id/(2*side)%side;
                    const double margin=sel.id%2 ? std::min({1-x,1-y,x+y-1}) : std::min({x,y,1-x-y});
                    if (margin<0) ++rounded;
                    ok &= margin>=-1.e-5 && pdf>0 && std::isfinite(pdf);
                    const auto local=f.local(world);
                    const double other=Inside(f,sel.id,test==1).pdf(local);
                    ok &= std::abs(other/pdf-1)<.001;
                }
                if (conditional || (pdf>0 && distance>0 && distance*world.x>=f.start && distance*world.x<=f.end &&
                    std::abs(distance*world.y)<=2 && (mode>=3 || index(f,k,world,float(distance))==sel.id))) {
                    ++matched;
                    if (scene.trace(world,k,t)==k) {
                        ++accepted;
                        const double p=phase*std::exp(-double(t));
                        const double extra=response(d,f.light(),f.alpha,light)*p/(p+sel.probability*pdf);
                        value+=extra;
                        if (k) termB+=extra;
                    }
                }
                total+=value;
                square+=value*value;
            }
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            const double mean=total/n,var=(square-n*mean*mean)/(n-1);
            const double z=(mean-ref)*std::sqrt(n/var);
            const double zB=(drawnB-n*massB)/std::sqrt(n*massB*(1-massB));
            printf("SLOPE %.1f %.1f %d B %.6g matched %d accepted %d ref %.8g mean %.8g z %.4g var %.7g ms %.4g cold %.4g avgB %.8g zB %.4g\n",
                rough.first,rough.second,mode,massB,matched,accepted,ref,mean,z,var,ms,us,termB/n,zB);
            if (inside) printf("INSIDE %d attempts %.6g rounded %d\n",test,double(attempts)/n,rounded);
            ok &= std::abs(z)<5 && std::abs(zB)<5;
        }
    }
    return ok;
}
} // namespace slopeTest
