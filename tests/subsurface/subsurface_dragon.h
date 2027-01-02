// Fixed-point diagnostic only. Keep triangle IDs in CPU BVH order.
namespace dragonSearch {
using V=waltzkin::Vec3;
using snee::advance;
using snee::sub;
using Clock=std::chrono::steady_clock;
using Point=slopeTest::Point;
constexpr double eta=plane::inv;
double len(V v) { return std::sqrt(double(dot(v,v))); }
V mid(V a,V b) { return advance(a,sub(b,a),.5f); }
struct Tri { V a,b,c; };
struct Rank {
    double score;
    unsigned id;
    bool operator<(const Rank& r) const { return score>r.score || (score==r.score && id<r.id); }
};
struct Query {
    const Sphere& obj;
    const std::vector<waltzkin::Mesh::RasterVertex>& verts;
    V x,l;
    double m,alpha;
    Tri tri(unsigned i) const { return {verts[3*i].position,verts[3*i+1].position,verts[3*i+2].position}; }
    // Use the winding-independent plane normal pointing towards the exit.
    V normal(unsigned i) const {
        const auto n=verts[3*i].geometric;
        return dot(n,sub(verts[3*i].position,x))>0 ? n : sub({},n);
    }
    struct SlopeTriangle {
        Point a,b,g;
        bool containsPeak() const {
            const double ab=a.x*b.y-a.y*b.x,bg=b.x*g.y-b.y*g.x,ga=g.x*a.y-g.y*a.x;
            return std::min({ab,bg,ga})>=0 || std::max({ab,bg,ga})<=0;
        }
        double mass() const {
            return std::abs(slopeTest::edge(a,b)+slopeTest::edge(b,g)+slopeTest::edge(g,a))/(2*integral::circlePi);
        }
    };
    SlopeTriangle slopes(unsigned i) const {
        const auto n=normal(i);
        const auto t=tri(i);
        const auto u=unitVector(cross(n,std::abs(n.y)<.99f?V{0,1,0}:V{1,0,0}));
        const auto v=cross(n,u);
        const auto slope=[&](V p) {
            const auto h=advance(unitVector(sub(p,x)),l,-float(eta));
            return Point{dot(h,u),dot(h,v),alpha*std::max(1.e-7,double(dot(h,n)))};
        };
        return {slope(t.a),slope(t.b),slope(t.c)};
    }
    double score(unsigned i) const {
        const auto n=normal(i);
        const double c=dot(n,l);
        if (c<=0) return 0;
        const auto t=tri(i);
        const auto center=advance(t.a,sub(mid(t.b,t.c),t.a),2.f/3);
        const double d=len(sub(center,x));
        const double mass=slopes(i).mass();
        return mass*c*std::exp(-d/m);
    }
    // Best first by shortest possible optical distance. No visibility oracle.
    std::vector<Rank> search(unsigned budget,unsigned& visited,bool distanceOnly,std::vector<unsigned>* order=nullptr) const {
        std::vector<Rank> result;
        const auto& tree=obj.mesh->hierarchy();
        visited=0;
        const auto leaf=[&](unsigned i) {
            ++visited;
            if (order) order->push_back(i);
            const auto a=tri(i);
            const double s=distanceOnly ? (dot(normal(i),l)>0 ? 1./len(sub(advance(a.a,sub(mid(a.b,a.c),a.a),2.f/3),x)) : 0.) : score(i);
            if (s>0) result.push_back({s,i});
        };
        if (!budget) {
            for (unsigned i=0;i<tree[0].count;++i) leaf(i);
        } else {
            std::priority_queue<std::pair<float,unsigned>> queue;
            const auto push=[&](unsigned i) {
                const auto& b=tree[i];
                const V nearest{std::clamp(x.x,b.low.x,b.high.x),std::clamp(x.y,b.low.y,b.high.y),
                             std::clamp(x.z,b.low.z,b.high.z)};
                const V delta=sub(x,nearest);
                queue.emplace(-dot(delta,delta),i);
            };
            push(0);
            while (!queue.empty() && visited<budget) {
                const auto i=queue.top().second;
                queue.pop();
                const auto& b=tree[i];
                if (b.right) { push(i+1); push(b.right); }
                else for (unsigned j=0;j<b.count;++j) leaf(b.start+j);
            }
        }
        const auto keep=std::min<size_t>(128,result.size());
        std::partial_sort(result.begin(),result.begin()+keep,result.end());
        result.resize(keep);
        return result;
    }

    int visibility(unsigned i) const {
        const auto a=tri(i);
        const auto c=advance(a.a,sub(mid(a.b,a.c),a.a),2.f/3);
        const auto d=sub(c,x);
        if (!snee::firstBoundary(obj,x,unitVector(d),float(len(d)))) return 1;
        V normal;
        float t=100;
        return obj.mesh->intersect(advance(c,l,.0001f),l,t,normal) ? 2 : 0;
    }

    // Independent area integration. Refine near the smooth lobe, using
    // a bounding ball around each patch. Evaluate the actual first-facet
    // response and both visibility segments at the integration points.
    struct Observer {
        virtual void record(unsigned id,V d,double dist,double mean,double second,double flightMass)=0;
    };
    Observer* observer=nullptr;
    double integrate(unsigned id,Tri t,V n,V peak,double width,double step,int depth,double area) const {
        const V center=advance(t.a,sub(mid(t.b,t.c),t.a),2.f/3);
        const double dist=len(center);
        const double radius=std::max({len(sub(t.a,center)),len(sub(t.b,center)),len(sub(t.c,center))});
        const double axial=std::max(0.f,dot(peak,center));
        const double gap=len(advance(center,peak,-float(axial)));
        if (depth<15 && radius>step*(width*dist+std::max(0.,gap-radius))) {
            const auto a=mid(t.b,t.c),b=mid(t.a,t.c),c=mid(t.a,t.b);
            const auto part=[&](Tri q){return integrate(id,q,n,peak,width,step,depth+1,area*.25);};
            return part({t.a,b,c})+part({t.b,c,a})+part({t.c,a,b})+part({a,b,c});
        }
        const auto v=unitVector(center);
        const double z=dot(v,n), c=dot(l,n), vl=dot(v,l);
        if (z<=eta*c || vl<=eta) return 0;
        const V h=advance(v,l,-float(eta));
        const double h2=dot(h,h);
        const double vh=(1-eta*vl)/std::sqrt(h2),lh=(vl-eta)/std::sqrt(h2);
        const V tangent=cross(h,n);
        const double den=dot(tangent,tangent)+alpha*alpha*dot(h,n)*dot(h,n);
        const double D=alpha*alpha*h2*h2/(integral::circlePi*den*den);
        const double rs=(vh-eta*lh)/(vh+eta*lh),rp=(eta*vh-lh)/(eta*vh+lh);
        const auto shape=[&](double u){return .5*(1+std::sqrt(1+alpha*alpha*(1/(u*u)-1)));};
        const double a=shape(z),b=shape(c);
        const double beta=std::exp(std::lgamma(a)+std::lgamma(b)-std::lgamma(a+b));
        const double value=plane::phase*std::exp(-dist/m)*area/(dist*dist)*D*
                           (1-.5*(rs*rs+rp*rp))*vh*lh*beta/h2;
        if (value<1.e-15 || !snee::firstBoundary(obj,x,v,float(dist))) return 0;
        V normal;
        float farT=100;
        if (obj.mesh->intersect(advance(advance(x,center,1),l,.0001f),l,farT,normal)) return 0;
        if (observer) {
            const double beta2=std::exp(std::lgamma(a)+std::lgamma(2*b-1)-std::lgamma(a+2*b-1));
            const double amplitude=D*(1-.5*(rs*rs+rp*rp))*vh*lh/(z*a*h2);
            observer->record(id,v,dist,value,value*amplitude*beta2/beta,
                             plane::phase*std::exp(-dist/m)*area*z/(dist*dist));
        }
        return value;
    }
    double reference(unsigned i,double step) const {
        const auto n=normal(i);
        const double c=dot(n,l);
        if (c<=0) return 0;
        const auto t=tri(i);
        const double k=std::sqrt(1-eta*eta*(1-c*c))-eta*c;
        const auto peak=advance(advance({},l,float(eta)),n,float(k));
        // Work relative to the scatter point and conserve area across
        // subdivisions, even when world coordinates dwarf a leaf.
        const double area=.5*len(cross(sub(t.b,t.a),sub(t.c,t.a)));
        return integrate(i,{sub(t.a,x),sub(t.b,x),sub(t.c,x)},n,peak,alpha*k,step,0,area);
    }
};

enum class Mode { Search, Mis, Split, Mass, Peak, Coverage, CoveragePeak, Random, Pixels, PixelsRepeat, Replay, Far, Sweep, Sharp, Outliers, Mixture };
#include "subsurface_dragon_mis.h"
#include "subsurface_dragon_split.h"
#include "subsurface_dragon_coverage.h"
#include "subsurface_dragon_random.h"
#include "subsurface_dragon_pixels.h"

bool check(const std::string& id,Mode mode=Mode::Search)
{
    assetsDirectory=std::filesystem::current_path().parent_path()/"assets";
    if (!loadAssetSets() || !loadEnvironmentPresets()) return false;
    const auto model=std::find_if(assetSets.begin(),assetSets.end(),[](const auto& s){return s.id=="dragon";});
    const auto it=std::find_if(environmentPresets.begin(),environmentPresets.end(),[&](const auto& p){return p.id==id;});
    const int skin=materialIndex("subsurface.skin-10");
    if (model==assetSets.end() || model->spheres->empty() || it==environmentPresets.end() || skin<0) return false;
    const auto& obj=model->spheres->front();
    EnvironmentLighting env;
    if (!obj.mesh || !env.direct.load(assetsDirectory/it->lightData)) return false;
    const float y=it->yawDegrees*pi/180,p=it->pitchDegrees*pi/180;
    env.rotation={std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
    const auto l=env.rotation.toWorld(env.direct.direction);
    const auto m=materialLibrary[skin].value.meanFreePath.y;
    std::vector<waltzkin::Mesh::RasterVertex> verts;
    obj.mesh->appendRasterVertices(verts,0);
    const auto& tree=obj.mesh->hierarchy();
    printf("mesh %u nodes %zu L %.6g %.6g %.6g m %.7g\n",tree[0].count,tree.size(),l.x,l.y,l.z,m);
    if (mode==Mode::Mixture) return capMixture({obj,verts,{},l,m,.1*.1},*model->spheres);
    if (mode==Mode::Outliers) return sharpOutliers({obj,verts,{},l,m,.1*.1},*model->spheres);
    if (mode==Mode::Sweep || mode==Mode::Sharp)
        return capSweep({obj,verts,{},l,m,.25},*model->spheres,mode==Mode::Sharp);
    if (mode==Mode::Far) {
        for (Seed seed:{632741u,918853u})
            if (!pixelFlights({obj,verts,{},l,m,.25},*model->spheres,seed,true)) return false;
        return true;
    }
    if (mode==Mode::Replay) return replayPixel({obj,verts,{},l,m,.25},*model->spheres);
    if (mode==Mode::Pixels || mode==Mode::PixelsRepeat)
        return pixelFlights({obj,verts,{},l,m,.25},*model->spheres,
                            mode==Mode::Pixels ? 632741u : 918853u);
    if (mode==Mode::Random) return randomFlights({obj,verts,{},l,m,.25});
    int cases=0;
    for (int row=1;row<=5;++row) for (int col=1;col<=5;++col) {
        if (mode==Mode::Split && (row!=4 || col!=1)) continue;
        const V start{tree[0].low.x+col*(tree[0].high.x-tree[0].low.x)/6,
                      tree[0].low.y+row*(tree[0].high.y-tree[0].low.y)/6,9};
        float t=100;
        V n;
        if (!obj.mesh->intersect(start,{0,0,-1},t,n)) continue;
        const V entry=advance(start,{0,0,-1},t);
        const V x=advance(entry,{0,0,-1},.0002f);
        float thickness=100;
        if (!obj.mesh->intersect(x,{0,0,-1},thickness,n) || thickness<.06f) continue;
        const V point=advance(x,{0,0,-1},std::min(.5f*thickness,m));
        // Cross-check membership along an unrelated ray by parity.
        V origin=point;
        const V dir=unitVector({.31f,.57f,.89f});
        int crossings=0;
        for (;crossings<256;++crossings) {
            float distance=100;
            if (!obj.mesh->intersect(origin,dir,distance,n)) break;
            origin=advance(origin,dir,distance+.00001f);
        }
        if (crossings%2==0) return false;
        printf("POINT %d %d %.7g %.7g %.7g\n",row,col,point.x,point.y,point.z);
        for (double rough : {.1,.5}) {
            Query q{obj,verts,point,l,m,rough*rough};
            if (mode==Mode::Coverage || mode==Mode::CoveragePeak) {
                if (rough==.1) continue;
                if (!coverage(q,row*10+col,mode==Mode::CoveragePeak)) return false;
                ++cases;
                continue;
            }
            if (mode==Mode::Split) return diagnose(q);
            if (mode!=Mode::Search) {
                if (!compare(q,row*10+col,mode)) return false;
                ++cases;
                continue;
            }
            std::vector<double> weights(tree[0].count);
            double total=0,coarse=0;
            unsigned best=0;
            for (unsigned i=0;i<weights.size();++i) {
                const auto a=q.tri(i);
                if (len(sub(a.a,point))>14*m+len(sub(a.a,a.b))+len(sub(a.a,a.c))) continue;
                coarse+=q.reference(i,.3);
                total+=weights[i]=q.reference(i,.15);
                if (weights[i]>weights[best]) best=i;
            }
            if (!(total>0) || !std::isfinite(total) || std::abs(coarse/total-1)>.02) return false;
            printf("REF %.1f %.8g %.8g %u\n",rough,total,coarse,best);
            std::vector<Rank> all;
            for (unsigned test : {0u,1u,128u,512u,2048u,8192u,32768u}) {
                const unsigned budget=test==1 ? 128 : test;
                if (budget>2048 && !(row==3 && col==4)) continue;
                unsigned visited=0;
                const int repeats=budget?21:3;
                std::vector<double> times;
                std::vector<Rank> result;
                for (int j=0;j<repeats;++j) {
                    const auto before=Clock::now();
                    result=q.search(budget,visited,test==1);
                    times.push_back(std::chrono::duration<double,std::micro>(Clock::now()-before).count());
                }
                std::sort(times.begin(),times.end());
                if (!budget) all=result;
                int match=0;
                double sum=0;
                bool found=false;
                for (int j=0;j<int(result.size());++j) {
                    const auto i=result[j].id;
                    if (j<16 && std::any_of(all.begin(),all.begin()+std::min<size_t>(16,all.size()),[&](Rank r){return r.id==i;})) ++match;
                    sum+=weights[i];
                    found|=i==best;
                    if (j==15 || j==127 || j+1==int(result.size()))
                        printf("SEARCH %u %u %d %d %d %.8g %.6g\n",test,visited,j+1,match,int(found),total>0?sum/total:0.,times[repeats/2]);
                }
                if (!budget && (result.empty() || match!=16)) return false;
                double visible=0;
                int tally[3]{},kept=0;
                const auto begin=Clock::now();
                for (auto r : result) {
                    const int kind=q.visibility(r.id);
                    ++tally[kind];
                    if (!kind) {
                        visible+=weights[r.id];
                        if (++kept==16) break;
                    }
                }
                const double us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
                printf("VISIBLE %u %d %d %d %.8g %.6g\n",test,kept,tally[1],tally[2],visible/total,us);
                if (result.empty()) printf("SEARCH %u %u 0 0 0 0 %.6g\n",test,visited,times[repeats/2]);
            }
            fflush(stdout);
            ++cases;
        }
    }
    return cases>0;
}
} // namespace dragonSearch
