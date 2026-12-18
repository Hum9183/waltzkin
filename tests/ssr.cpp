// Fixed-view CPU experiment. The BVH supplies camera/light depth and independent references.
#include "../src/main.cpp"
#include <cstdio>

namespace {
using V = waltzkin::Vec3;
constexpr int sizePx = 900, gridSize = 150, mapSize = 2048;
constexpr float radius = 3.75f, extent = radius*1.01f, texel = 2*extent/mapSize;
V operator+(V a,V b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
V operator-(V a,V b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
V operator*(V a,float b) { return {a.x*b,a.y*b,a.z*b}; }
V operator*(V a,V b) { return {a.x*b.x,a.y*b.y,a.z*b.z}; }
double Y(V a) { return .2126*a.x+.7152*a.y+.0722*a.z; }
struct Surface {
    V p{}, ng{}, n{}, cameraLight{};
    float visibility = 0;
};
struct Range { float lo=1e9f, hi=0; };
struct Level {
    int width;
    std::vector<Range> data;
    explicit Level(int w):width(w),data(w*w){}
    Range& at(int x,int y) { return data[y*width+x]; }
};
std::vector<Level> pyramid;
std::vector<Surface> screen(sizePx*sizePx);
std::vector<float> shadow(mapSize*mapSize);
V light, rightAxis, upAxis, lux, eye;
float focal;
waltzkin::Material gold;

float visibility(const Surface& s)
{
    float c=std::clamp(dot(s.ng,light),0.f,1.f);
    V p=s.p+s.ng*(1.45f*texel*std::sqrt(1-c*c));
    float x=mapSize*.5f-.5f+dot(p,rightAxis)/texel;
    float y=mapSize*.5f-.5f-dot(p,upAxis)/texel;
    float z=extent-dot(p,light)-.06f*texel;
    int ix=int(x), iy=int(y);
    float value=0;
    for(int j=0;j<2;j++) for(int i=0;i<2;i++)
        if(z<=shadow[(iy+j)*mapSize+ix+i])
            value+=(i?x-ix:1-x+ix)*(j?y-iy:1-y+iy);
    return value;
}
V direct(const Surface& s,V out)
{
    float c=dot(s.n,light);
    if(c<=0 || dot(s.ng,light)<=0 || dot(s.ng,out)<=0 || dot(s.n,out)<=0) return {};
    return evaluateSpecularBrdf(gold,s.n,light,out)*lux*(c*s.visibility);
}
void prepare(const Sphere& model,const Camera& cam)
{
    rightAxis=unitVector(cross(std::abs(light.y)<.99f?V{0,1,0}:V{1,0,0},light));
    upAxis=cross(light,rightAxis);
    renderPixelRanges(shadow.size(),[&](size_t first,size_t end){
        for(size_t i=first;i<end;i++) {
            V p=light*extent+rightAxis*((int(i)%mapSize+.5f-mapSize*.5f)*texel)
                            -upAxis*((int(i)/mapSize+.5f-mapSize*.5f)*texel);
            V n{};
            shadow[i]=2*extent;
            model.mesh->intersect(p,light*(-1),shadow[i],n);
        }
        return true;
    });
    pyramid.emplace_back(sizePx);
    renderPixelRanges(screen.size(),[&](size_t first,size_t end){
        for(size_t i=first;i<end;i++) {
            auto& s=screen[i];
            V ray=primaryRay(int(i)%sizePx,int(i)/sizePx,renderSize,cam,.5f,.5f);
            float t=100;
            if(!model.mesh->intersect(eye,ray,t,s.ng,nullptr,&s.n)) continue;
            s.p=eye+ray*t;
            s.visibility=visibility(s);
            s.cameraLight=direct(s,ray*(-1));
            float z=eye.z-s.p.z;
            pyramid[0].data[i]={z,z};
        }
        return true;
    });
    for(int w=sizePx;w>1;w=(w+1)/2) {
        Level next((w+1)/2);
        for(int y=0;y<w;y++) for(int x=0;x<w;x++) {
            auto& a=next.at(x/2,y/2);
            auto b=pyramid.back().at(x,y);
            a.lo=std::min(a.lo,b.lo);
            a.hi=std::max(a.hi,b.hi);
        }
        pyramid.push_back(std::move(next));
    }
}

// Intersect the projected ray with cell boundaries in world-ray parameter t.
// A depth interval is expanded only behind the visible surface.
const Surface* march(V p,V d,float width,int& steps)
{
    const float z0=eye.z-p.z, dz=-d.z;
    const float x0=450*z0-focal*p.x, dx=450*dz-focal*d.x;
    const float y0=450*z0-focal*p.y, dy=450*dz-focal*d.y;
    const bool posX=dx*z0>x0*dz, posY=dy*z0>y0*dz;
    float t=1.5f*z0/focal;
    int level=0;
    for(steps=0;steps<128 && t<2*radius;steps++) {
        float z=z0+t*dz;
        if(z<eye.z-radius || z>eye.z+radius) break;
        float x=(x0+t*dx)/z, y=(y0+t*dy)/z;
        if(x<0 || y<0 || x>=sizePx || y>=sizePx) break;
        int ix=int(x)>>level,iy=int(y)>>level;
        auto boundary=[](float a,float b,float o,float dir,float edge){
            float denom=dir-edge*b;
            return denom==0 ? 1e9f : (edge*a-o)/denom;
        };
        float tx=boundary(z0,dz,x0,dx,float((ix+posX)<<level));
        float ty=boundary(z0,dz,y0,dy,float((iy+posY)<<level));
        float stop=std::min({tx>t?tx:1e9f,ty>t?ty:1e9f,2*radius});
        auto range=pyramid[level].at(ix,iy);
        float last=z0+stop*dz;
        if(std::max(z,last)>=range.lo && std::min(z,last)<=range.hi*(1+width/focal)) {
            if(level>0) { --level; continue; }
            const auto& s=screen[iy*sizePx+ix];
            if(dot(s.ng,d)<0 && dot(s.n,d)<0 && dot(s.p-p,d)>z0/focal) return &s;
        }
        t=stop+.00001f;
        level=std::min(9,level+1);
    }
    return nullptr;
}
struct Reflection {
    const Surface& a;
    V wo, tx, ty;
    float nv;
    static constexpr float alpha=.25f;
    Reflection(const Surface& surface,V view):a(surface),wo(view),nv(dot(a.n,wo))
    {
        tx=unitVector(cross(std::abs(a.n.y)<.99f?V{0,1,0}:V{1,0,0},a.n));
        ty=cross(a.n,tx);
    }
    bool draw(int i,unsigned seed,V& d,V& weight,bool tiled=false,unsigned sx=0,unsigned sy=0) const
    {
        auto uv=indirectSobolSample(2*i,seed,8,true,0,1);
        if(tiled) {
            // Change the digital shift, retaining a full Sobol sequence per pixel.
            const auto first=indirectSobolSample(0,seed,8,true,0,1);
            constexpr float scale=16777216.f;
            uv.u=(unsigned(uv.u*scale)^(unsigned(first.u*scale)&0xc00000u)^sx)/scale;
            uv.v=(unsigned(uv.v*scale)^(unsigned(first.v*scale)&0xc00000u)^sy)/scale;
        }
        auto h= waltzkin::sampleVisibleGgx({dot(tx,wo),dot(ty,wo),nv},alpha,uv.u,2*pi*uv.v);
        auto half=tx*h.x+ty*h.y+a.n*h.z;
        d=half*(2*dot(wo,half))-wo;
        float cosine=dot(d,a.n);
        if(cosine<=0 || dot(d,a.ng)<=0) return false;
        float pdf=waltzkin::ggxDistributionValue(std::clamp(dot(a.n,half),0.f,1.f),alpha*alpha)/
            (2*(nv+std::sqrt(alpha*alpha+(1-alpha*alpha)*nv*nv)));
        weight=evaluateSpecularBrdf(gold,a.n,d,wo)*(cosine/pdf);
        return true;
    }
};

constexpr int spp=256;
struct Result {
    double pt=0,sky=0,exact=0,onlyLight=0;
    struct Trial { double color=0,relit=0,sun=0,hits=0,good=0,energy=0,steps=0; };
    Trial trial[3]{};
    int rays=0, hits=0;
    double prefix[4]{};
};
Result samplePixel(int x,int y,unsigned seed,const EnvironmentLighting& env,const std::vector<Sphere>& scene)
{
    const Surface& a=screen[y*sizePx+x];
    Result r;
    V wo=unitVector(eye-a.p);
    unsigned rng=seed;
    r.pt=Y(sampleSurface(env,scene,a.p,a.ng,a.n,wo,scene.front(),0,512,seed,rng,false,true,
                         waltzkin::MetalScattering::KullaConty,8).terms[3])/512;
    Reflection sampler(a,wo);
    for(int i=0;i<spp;i++) {
        for(int j=0;j<4;j++) if(i==(1<<(2*j))) r.prefix[j]=r.trial[1].relit*spp/i;
        V d{},weight{};
        if(!sampler.draw(i,seed,d,weight)) continue;
        weight=weight*(1.f/spp);
        r.rays++;
        double sky=Y(weight*env.sky.sample(d));
        r.sky+=sky;
        Surface b{};
        float dist=100;
        V start=a.p+a.ng*.0001f;
        bool hit=scene.front().mesh->intersect(start,d,dist,b.ng,nullptr,&b.n);
        double sun=0;
        if(hit) {
            r.hits++;
            b.p=start+d*dist;
            b.visibility=visibility(b);
            sun=Y(weight*direct(b,d*(-1)));
        }
        r.exact+=hit?sun:sky;
        r.onlyLight+=sun;
        for(int j=0;j<3;j++) {
            auto& m=r.trial[j];
            int steps;
            auto s=march(start,d,float(1<<j),steps);
            m.steps+=steps;
            if(!s) { m.color+=sky; m.relit+=sky; continue; }
            m.hits++;
            double lit=Y(weight*direct(*s,d*(-1)));
            m.color+=Y(weight*s->cameraLight);
            m.relit+=lit;
            m.sun+=lit;
            if(hit && dot(s->p-b.p,s->p-b.p)<std::pow(3*(eye.z-b.p.z)/focal,2.f)) {
                m.good++;
                m.energy+=sun;
            }
        }
    }
    return r;
}

// Consecutive Sobol prefixes model progressive accumulation at a fixed viewpoint.
struct Neighborhood {
    float depth;
    V normal;
    float values[7];
};
int lowSamples(const EnvironmentLighting& env)
{
    std::vector<Neighborhood> rows(screen.size());
    for(unsigned run=0;run<9;run++) {
        renderPixelRanges(screen.size(),[&](size_t first,size_t end){
            for(size_t k=first;k<end;k++) {
                const Surface& a=screen[k];
                if(!pyramid[0].data[k].hi) continue;
                auto& row=rows[k];
                row.depth=eye.z-a.p.z;
                row.normal=a.n;
                Reflection sampler(a,unitVector(eye-a.p));
                // Runs 0-3 use per-pixel shifts, run 4 is the independent reference.
                // Runs 5-8 stratify the first two Sobol dimensions over each 4x4 tile.
                unsigned seed=739391u+unsigned(k)*1009u+run*170077u;
                unsigned shiftX=0,shiftY=0;
                if(run>=5) {
                    const unsigned x=unsigned(k)%sizePx, y=unsigned(k)/sizePx;
                    unsigned tile=(x/4+(y/4)*(sizePx/4))*1009u+(run-5)*170077u+739391u;
                    unsigned offset=randomBits(tile);
                    shiftX=((x+offset)&3u)<<22;
                    shiftY=((y+(offset>>2))&3u)<<22;
                }
                double sum=0;
                for(int j=0,i=0;j<7;j++) {
                    for(;i<((run==4?8:1)<<j);i++) {
                        V d{},weight{};
                        if(!sampler.draw(i,seed,d,weight,run>=5,shiftX,shiftY)) continue;
                        int steps;
                        auto hit=march(a.p+a.ng*.0001f,d,2,steps);
                        sum+=Y(weight*(hit?direct(*hit,d*(-1)):env.sky.sample(d)));
                    }
                    row.values[j]=float(sum/i);
                }
            }
            return true;
        });
        std::ofstream out("ssr-low-"+std::to_string(run)+".bin",std::ios::binary);
        static_assert(sizeof(Neighborhood)==11*sizeof(float));
        out.write(reinterpret_cast<const char*>(rows.data()),rows.size()*sizeof(Neighborhood));
        out.close();
        if(!out) return 4;
    }
    return 0;
}
}
int wmain(int argc,wchar_t** argv)
{
    if(argc!=4 && !(argc==5 && std::wstring(argv[4])==L"low")) return 1;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    EnvironmentLighting env{};
    env.rotation={0,1,0,1};
    if(!env.sky.load(argv[1],{},1) || !env.direct.load(argv[2]) || !env.direct.enabled()) return 2;
    light=env.direct.direction;
    lux=env.direct.illuminanceLux*(1.f/float(sceneUnitLuminance));
    waltzkin::setGgxEnergyTable(indirect::integrateBrdf(),indirect::lutSize);
    gold.baseColor={.962585375f,.78691576f,.408220334f};
    gold.roughness=.5f;
    gold.metallic=1;
    gold.conductor=waltzkin::conductorIorFromColors(gold.baseColor);
    Sphere model{{},radius,gold};
    model.mesh=waltzkin::Mesh::load(argv[3],{},radius);
    if(!model.mesh || model.mesh->slots().size()!=1) return 3;
    std::vector<Sphere> scene{model};
    yaw=pi;
    renderSize={sizePx,sizePx};
    auto cam=currentCamera();
    eye=cam.eye();
    focal=sizePx*.5f/cam.scaleY;
    prepare(model,cam);
    if(argc==5) return lowSamples(env);
    std::vector<Result> rows(gridSize*gridSize);
    for(int run=0;run<4;run++) {
        renderPixelRanges(rows.size(),[&](size_t first,size_t end){
            for(int i=int(first);i<int(end);++i) {
                int x=i%gridSize*6+3,y=i/gridSize*6+3;
                if(pyramid[0].at(x,y).hi>0) rows[i]=samplePixel(x,y,12345+i*127+run*971979,env,scene);
            }
            return true;
        });
        std::ofstream out("ssr-"+std::to_string(run)+".csv");
        out<<"index,pt,sky,exact,onlyLight,rays,hits,width,color,relit,sun,screenHits,good,energy,steps,s1,s4,s16,s64\n";
        for(size_t i=0;i<rows.size();i++) {
            auto& r=rows[i];
            if(!r.rays) continue;
            for(int j=0;j<3;j++) {
                auto& m=r.trial[j];
                out<<i<<','<<r.pt<<','<<r.sky<<','<<r.exact<<','<<r.onlyLight<<','<<r.rays<<','<<r.hits<<','<<(1<<j)
                   <<','<<m.color<<','<<m.relit<<','<<m.sun<<','<<m.hits<<','<<m.good<<','<<m.energy<<','<<m.steps;
                for(double v:r.prefix) out<<','<<v;
                out<<'\n';
            }
        }
        out.close();
        if(!out) return 4;
    }
    return 0;
}
