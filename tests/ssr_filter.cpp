// Offline, static camera. Input from ssr.cmd in normal and low modes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
namespace {
constexpr int W=900, N=W*W;
struct Pixel {float z,xn,yn,zn,y[7];};
using Image=std::vector<float>;
std::vector<Pixel> g(N);
std::vector<int> fg;
std::vector<bool> border(N);
Image pt(N,-1), ref(N);

bool readRun(int seed) {
    std::ifstream in("ssr-low-"+std::to_string(seed)+".bin",std::ios::binary);
    static_assert(sizeof(Pixel)==44);
    return bool(in.read(reinterpret_cast<char*>(g.data()),N*sizeof(Pixel)));
}
bool load() {
    if(!readRun(4)) return false;
    for(int p=0;p<N;p++) if(g[p].z>0) {
        fg.push_back(p);
        ref[p]=g[p].y[6];
        for(int dy=-2;dy<=2;dy++) for(int dx=-2;dx<=2;dx++) {
            int x=p%W+dx,y=p/W+dy;
            if(x<0||x>=W||y<0||y>=W||std::abs(g[y*W+x].z-g[p].z)>.1f) border[p]=true;
        }
    }
    for(int seed=0;seed<4;seed++) {
        std::ifstream in("ssr-"+std::to_string(seed)+".csv");
        std::string line;
        if(!std::getline(in,line)) return false;
        std::vector<bool> seen(N);
        while(std::getline(in,line)) {
            std::replace(line.begin(),line.end(),',',' ');
            std::istringstream row(line);
            int i;
            float value;
            if(!(row>>i>>value)||i<0||i>=150*150) return false;
            int p=(6*(i/150)+3)*W+6*(i%150)+3;
            if(seen[p]) continue;
            if(!g[p].z) return false;
            seen[p]=true;
            if(seed==0) pt[p]=0;
            pt[p]+=value*.25f;
        }
        for(int p:fg) if(p%W%6==3 && p/W%6==3 && !seen[p]) return false;
    }
    return !fg.empty();
}
// Edge-aware 5x5 binomial kernel. Step 2 optionally extends the support.
void filter(const Image& src,Image& dst,int step) {
    constexpr float k[]={1,4,6,4,1};
    for(int p:fg) {
        const auto& a=g[p];
        float sum=0,den=0;
        for(int j=-2;j<=2;j++) for(int i=-2;i<=2;i++) {
            int x=p%W+i*step,y=p/W+j*step;
            if(x<0||x>=W||y<0||y>=W) continue;
            int q=y*W+x;
            const auto& b=g[q];
            if(!b.z) continue;
            float nz=std::max(0.f,1-a.xn*b.xn-a.yn*b.yn-a.zn*b.zn);
            float dz=(b.z-a.z)/(.004f*step*a.z);
            float weight=k[i+2]*k[j+2]*std::exp(-64*nz-.5f*dz*dz);
            sum+=src[q]*weight;
            den+=weight;
        }
        dst[p]=sum/den;
    }
}
struct Stats {
    double mae=0,ptErr=0,rim=0,total=0,bright=0;
};
Stats measure(const Image& img,float high) {
    Stats s;
    double base=0,hot=0;
    int edges=0,grid=0;
    for(int p:fg) {
        const double v=img[p],err=std::abs(v-ref[p]);
        s.mae+=err;
        if(pt[p]>=0){s.ptErr+=std::abs(v-pt[p]);++grid;}
        if(border[p]){s.rim+=err;++edges;}
        if(ref[p]>=high){s.bright+=v;hot+=ref[p];}
        s.total+=v;
        base+=ref[p];
    }
    if(!grid||!edges||!hot||!std::isfinite(s.mae)) std::exit(5);
    return {s.mae/fg.size(),s.ptErr/grid,s.rim/edges,s.total/base,s.bright/hot};
}
void dump(const std::string& key,const Image& img) {
    std::ofstream f("ssr-y-"+key+".raw",std::ios::binary);
    f.write(reinterpret_cast<const char*>(img.data()),N*sizeof(float));
    f.close();
    if(!f) std::exit(6);
}
}
int main() {
    if(!load()) return 1;
    Image ordered;
    for(int p:fg) ordered.push_back(ref[p]);
    std::sort(ordered.begin(),ordered.end());
    float high=ordered[ordered.size()*95/100];
    auto r=measure(ref,high);
    std::printf("pixels %zu, P95 %.4f, reference vs PT %.4f\n",fg.size(),high,r.ptErr);
    dump("ref",ref);
    Image a(N),b(N),c(N);
    std::ofstream out("ssr-low.csv");
    out<<"seed,rays,passes,mae,pt,edge,meanRatio,brightRatio\n";
    for(int seed=0;seed<9;seed++) {
        if(seed==4) continue;
        if(!readRun(seed)) return 2;
        for(int j=0;j<7;j++) {
            for(int p:fg) a[p]=g[p].y[j];
            filter(a,b,1);
            filter(b,c,2);
            int pass=0;
            for(auto img:{&a,&b,&c}) {
                auto s=measure(*img,high);
                out<<seed<<','<<(1<<j)<<','<<pass<<','<<s.mae<<','<<s.ptErr<<','<<s.rim<<','<<s.total<<','<<s.bright<<'\n';
                if(!seed||seed==5) dump((seed?"tile-":"")+std::to_string(1<<j)+"-"+std::to_string(pass),*img);
                ++pass;
            }
        }
    }
    out.close();
    return out?0:3;
}
