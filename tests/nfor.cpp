// Standalone CPU experiment following Bitterli et al., EGSR 2016.
// Input is the pair of camera strata recorded by statbench in regular mode.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace std;
using Plane = vector<float>;
template<int N> using Image = array<Plane,N>;
using Color = Image<3>;
using Guides = Image<5>;
int side, area;
constexpr int tile = 32, stride = tile + 6;
struct Region { int x, y, w, h; };
vector<Region> regions;

// NLM distances for one offset. Double precision box sums keep small
// differences stable in windows bordering a bright outlier.
template<size_t N, class Visit>
void weights(const Image<N>& guide, const Image<N>& variance, const Region& t,
             int patch, int radius, float k, float scale, Visit visit) {
    double row[stride*stride], column[tile];
    for (int dy=-radius; dy<=radius; ++dy) for (int dx=-radius; dx<=radius; ++dx) {
        const int offset = dy*side+dx;
        const int xmin = max(0,-dx), xmax = min(side-1,side-1-dx);
        const int ymin = max(0,-dy), ymax = min(side-1,side-1-dy);
        const int x0=max(t.x,xmin), x1=min(t.x+t.w-1,xmax);
        const int y0=max(t.y,ymin), y1=min(t.y+t.h-1,ymax);
        if (x0>x1 || y0>y1) continue;
        const double factor = 1.0/(N*(2*patch+1)*(2*patch+1));
        for (int y=y0-patch; y<=y1+patch; ++y) {
            double line[stride];
            int base=clamp(y,ymin,ymax)*side;
            for (int x=x0-patch; x<=x1+patch; ++x) {
                int i=base+clamp(x,xmin,xmax), j=i+offset;
                double dist=0;
                for (size_t c=0; c<N; ++c) {
                    float a=scale*variance[c][i], b=scale*variance[c][j];
                    float d=guide[c][i]-guide[c][j];
                    dist += (d*d-a-min(a,b))/(1e-7f+k*k*(a+b));
                }
                line[x-x0+patch]=dist;
            }
            double sum=0;
            for (int j=0; j<2*patch; ++j) sum+=line[j];
            for (int j=0; j<=x1-x0; ++j) {
                sum+=line[j+2*patch];
                row[(y-y0+patch)*stride+j]=sum;
                sum-=line[j];
            }
        }
        fill_n(column,tile,0.);
        for (int y=0; y<2*patch; ++y)
            for (int j=0; j<=x1-x0; ++j) column[j]+=row[y*stride+j];
        for (int y=y0; y<=y1; ++y) for (int x=x0; x<=x1; ++x) {
            const int j=x-x0;
            column[j]+=row[(y-y0+2*patch)*stride+j];
            float w=exp(float(-max(0.,column[j]*factor)));
            column[j]-=row[(y-y0)*stride+j];
            visit(x,y,offset,w);
        }
    }
}

template<size_t N>
array<Plane,N> combine(const array<Plane,N>& a, const array<Plane,N>& b, bool variance) {
    array<Plane,N> out;
    for (size_t c=0; c<N; ++c) {
        out[c].resize(area);
        for (int i=0; i<area; ++i) {
            float d=(a[c][i]-b[c][i])*.5f;
            out[c][i]=variance ? d*d : (a[c][i]+b[c][i])*.5f;
        }
    }
    for(auto& p:out) for(float v:p) if(!isfinite(v)) {printf("nonfinite at %d\n",__LINE__); exit(8);}
    return out;
}

template<size_t N>
array<Plane,N> smooth(const array<Plane,N>& src, const array<Plane,N>& guide,
                      const array<Plane,N>& var, int patch, int radius, float k, float scale) {
    array<Plane,N> out;
    for (auto& p:out) p.resize(area);
    #pragma omp parallel for schedule(dynamic)
    for (int z=0; z<int(regions.size()); ++z) {
        auto t=regions[z];
        float norm[tile*tile]{};
        weights(guide,var,t,patch,radius,k,scale,[&](int x,int y,int offset,float w){
            int i=y*side+x;
            norm[(y-t.y)*tile+x-t.x]+=w;
            for (size_t c=0;c<N;++c) out[c][i]+=w*src[c][i+offset];
        });
        for (int y=0;y<t.h;++y) for (int x=0;x<t.w;++x)
            for (auto& p:out) p[(y+t.y)*side+x+t.x]/=norm[y*tile+x];
    }
    for(auto& p:out) for(float v:p) if(!isfinite(v)) {printf("nonfinite at %d\n",__LINE__); exit(8);}
    return out;
}

// Local affine fit of RGB against x, y, white albedo, normal and depth.
// Diagonal regularization handles constant or collinear predictors.
constexpr int dim=8, window=19*19;
struct Point { float x[dim]; int index; float weight; };
void fit(int x,int y,const float* kernel,const Guides& guide,const Color& src,
         Color& out,Plane& norm) {
    Point points[window];
    int count=0;
    float low[dim],high[dim];
    fill_n(low,dim,1e30f);
    fill_n(high,dim,-1e30f);
    for (int v=max(0,y-9);v<=min(side-1,y+9);++v)
        for (int u=max(0,x-9);u<=min(side-1,x+9);++u) {
            float w=kernel[(v-y+9)*19+u-x+9];
            if (w<1e-10f) continue;
            Point& p=points[count++];
            p.index=v*side+u;
            p.weight=w;
            p.x[0]=1;
            p.x[1]=float(u-x);
            p.x[2]=float(v-y);
            for (int c=0;c<5;++c) p.x[c+3]=guide[c][p.index];
            for (int j=1;j<dim;++j) {
                low[j]=min(low[j],p.x[j]);
                high[j]=max(high[j],p.x[j]);
            }
        }
    double m[dim][dim+3]{};
    float inv[dim]{};
    for (int j=1;j<dim;++j) inv[j]=high[j]-low[j]>1e-7f?2/(high[j]-low[j]):0;
    for (int l=0;l<count;++l) {
        auto& p=points[l];
        for (int j=1;j<dim;++j) p.x[j]=(p.x[j]-low[j])*inv[j]-1;
        for (int j=0;j<dim;++j) {
            double a=double(p.weight)*p.x[j];
            for (int k=j;k<dim;++k) m[j][k]+=a*p.x[k];
            for (int c=0;c<3;++c) m[j][dim+c]+=a*src[c][p.index];
        }
    }
    for (int j=1;j<dim;++j) m[j][j]+=1e-7*m[0][0];
    for (int j=0;j<dim;++j) {
        double d=m[j][j];
        for (int a=j+1;a<dim;++a) {
            double f=m[j][a]/d;
            for (int b=a;b<dim+3;++b) m[a][b]-=f*m[j][b];
        }
    }
    for (int j=dim-1;j>=0;--j) for (int c=dim;c<dim+3;++c) {
        for (int a=j+1;a<dim;++a) m[j][c]-=m[j][a]*m[a][c];
        m[j][c]/=m[j][j];
    }
    for (int l=0;l<count;++l) {
        auto& p=points[l];
        norm[p.index]+=p.weight;
        for (int c=0;c<3;++c) {
            double v=0;
            for (int j=0;j<dim;++j) v+=m[j][dim+c]*p.x[j];
            out[c][p.index]+=float(v*p.weight);
        }
    }
}

Color regress(const Color& src,const Guides& guide,const Color& var,float k,float scale) {
    Color out;
    for(auto& p:out) p.resize(area);
    Plane norm(area);
    // Same-phase tiles have disjoint write footprints, including the 9-pixel halo.
    for(int phase=0;phase<4;++phase) {
        #pragma omp parallel for schedule(dynamic)
        for(int z=0;z<int(regions.size());++z) {
            auto t=regions[z];
            if ((t.x/tile)%2+2*((t.y/tile)%2)!=phase) continue;
            Plane kernel(tile*tile*window);
            weights(src,var,t,3,9,k,scale,[&](int x,int y,int offset,float w){
                int dy=int(round(double(offset)/side)), dx=offset-dy*side;
                kernel[((y-t.y)*tile+x-t.x)*window+(dy+9)*19+dx+9]=w;
            });
            for(int y=0;y<t.h;++y) for(int x=0;x<t.w;++x)
                fit(t.x+x,t.y+y,&kernel[(y*tile+x)*window],guide,src,out,norm);
        }
    }
    for(int i=0;i<area;++i) if(norm[i]>0)
        for(auto& p:out) p[i]/=norm[i];
    for(auto& p:out) for(float v:p) if(!isfinite(v)) {printf("nonfinite at %d\n",__LINE__); exit(8);}
    return out;
}

Color denoise(Color (&input)[2], Guides (&guide)[2]) {
    auto mean=combine(input[0],input[1],false);
    auto var=combine(input[0],input[1],true);
    Guides clean[2], finalGuide;
    for (int c=0;c<5;++c) {
        Image<1> a{guide[0][c]},b{guide[1][c]};
        auto v=combine(a,b,true);
        auto u=smooth(a,b,v,3,5,.5f,2), w=smooth(b,a,v,3,5,.5f,2);
        auto avg=combine(u,w,false);
        finalGuide[c]=smooth(avg,avg,combine(u,w,true),3,2,.5f,1)[0];
        clean[0][c]=move(u[0]);
        clean[1][c]=move(w[0]);
    }
    Color candidate[2][2], loss[2];
    for(int j=0;j<2;++j) {
        for(int h=0;h<2;++h)
            candidate[j][h]=regress(input[h],clean[1-h],var,j==0?.5f:1.f,2);
        Color err;
        for(int c=0;c<3;++c) {
            err[c].resize(area);
            for(int i=0;i<area;++i) {
                float a=candidate[j][0][c][i], b=candidate[j][1][c][i];
                float d=a-input[1][c][i], e=b-input[0][c][i];
                err[c][i]=.5f*(d*d+e*e)-2*var[c][i]-.25f*(a-b)*(a-b);
            }
        }
        loss[j]=smooth(err,mean,var,1,9,1,1);
    }
    Color mask=loss[0];
    for(int c=0;c<3;++c) for(int i=0;i<area;++i)
        mask[c][i]=float(loss[0][c][i]<=loss[1][c][i]);
    mask=smooth(mask,mean,var,1,9,1,1);
    for(int h=0;h<2;++h) for(int c=0;c<3;++c) for(int i=0;i<area;++i) {
        float w=mask[c][i];
        input[h][c][i]=w*candidate[0][h][c][i]+(1-w)*candidate[1][h][c][i];
    }
    return regress(combine(input[0],input[1],false),finalGuide,combine(input[0],input[1],true),1,1);
}

int main(int argc,char** argv) {
    if(argc<3 || (side=atoi(argv[1]))<32 || side>4096) return 1;
    area=side*side;
    for(int file=2;file<argc;++file) {
        string name=argv[file];
        ifstream data(name+".halves",ios::binary), raw(name+".raw",ios::binary);
        Color input[2];
        Guides guide[2];
        for(auto& im:input) for(auto& p:im) p.resize(area);
        for(auto& im:guide) for(auto& p:im) p.resize(area);
        vector<array<float,4>> pixels(area);
        if(!raw.read((char*)pixels.data(),area*sizeof(pixels[0]))) return 2;
        for(int i=0;i<area;++i) {
            float pair[2][8];
            if(!data.read((char*)pair,sizeof(pair))) return 3;
            for(int h=0;h<2;++h) {
                for(int c=0;c<3;++c) input[h][c][i]=pair[h][c];
                for(int c=0;c<5;++c) guide[h][c][i]=pair[h][c+3];
            }
            for(int c=0;c<4;++c)
                if(abs(.5f*(pair[0][c]+pair[1][c])-pixels[i][c])>1e-5f*(1+abs(pixels[i][c]))) return 4;
        }
        regions.clear();
        for(int y=0;y<side;y+=tile) for(int x=0;x<side;x+=tile) {
            bool active=false;
            for(int v=max(0,y-32);v<min(side,y+tile+32) && !active;++v)
                for(int u=max(0,x-32);u<min(side,x+tile+32);++u)
                    if(pixels[v*side+u][3]>0) {active=true;break;}
            if(active) regions.push_back({x,y,min(side-x,tile),min(side-y,tile)});
        }
        auto begin=chrono::steady_clock::now();
        auto rgb=denoise(input,guide);
        double ms=chrono::duration<double,milli>(chrono::steady_clock::now()-begin).count();
        for(int i=0;i<area;++i) for(int c=0;c<3;++c) {
            if(!isfinite(rgb[c][i])) return 5;
            pixels[i][c]=rgb[c][i];
        }
        ofstream out(name+".nfor",ios::binary);
        if(!out.write((char*)pixels.data(),area*sizeof(pixels[0]))) return 6;
        ofstream(name+".nfortime")<<ms;
        printf("%s %.1f ms\n",name.c_str(),ms);
        fflush(stdout);
    }
}
