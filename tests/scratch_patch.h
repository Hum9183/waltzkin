#pragma once
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

// Orthographic spherical patch with line segments in projected coordinates.
// Each element is one dielectric interface. No undercoat or groove geometry.
namespace scratch {
using waltzkin::Vec3;
constexpr int width = 480, height = 320, aa = 4;
constexpr float radius = 900.f;
constexpr float narrow = 0.019f, broad = 0.19f;

struct Direction { float x, y; };

std::vector<Direction> makeMask()
{
    std::vector<Direction> mask(width*height*aa*aa);
    std::mt19937 rng(711);
    auto uniform = [&]() { return (rng() >> 8)*0x1p-24f; };
    for (int i=0; i<1600; ++i) {
        const float cx = uniform()*(width+48)-24, cy = uniform()*(height+48)-24;
        const float angle = shader::pi*uniform();
        const float x = std::cos(angle), y = std::sin(angle);
        const float half = 4+uniform()*18, halfWidth = 0.25f+uniform()*0.35f;
        const int x0 = std::max(0,int(aa*(cx-half-1)));
        const int y0 = std::max(0,int(aa*(cy-half-1)));
        for (int row=y0; row<height*aa && row<aa*(cy+half+1); ++row) {
            for (int col=x0; col<width*aa && col<aa*(cx+half+1); ++col) {
                const float dx = (col+0.5f)/aa-cx, dy = (row+0.5f)/aa-cy;
                if (std::abs(dx*x+dy*y)<half && std::abs(dx*y-dy*x)<halfWidth)
                    mask[row*width*aa+col] = {x,y};
            }
        }
    }
    return mask;
}

float dot(Vec3 u, Vec3 v) { return u.x*v.x+u.y*v.y+u.z*v.z; }

float radiance(Vec3 normal, Direction dir, Vec3 light, Vec3 h, bool directional)
{
    const bool groove = dir.x != 0 || dir.y != 0;
    if (!groove) dir = {1,0};
    // Lift the projected line to a tangent of the sphere at the sample.
    Vec3 t{dir.x,dir.y,-(dir.x*normal.x+dir.y*normal.y)/normal.z};
    const float s = 1/std::sqrt(dot(t,t));
    t = {t.x*s,t.y*s,t.z*s};
    const Vec3 b{normal.y*t.z-normal.z*t.y,normal.z*t.x-normal.x*t.z,normal.x*t.y-normal.y*t.x};
    const auto local = [&](Vec3 w) { return Vec3{dot(t,w),dot(b,w),dot(normal,w)}; };
    const auto l = local(light), v = local({0,0,1});
    const float alpha = groove ? std::sqrt(narrow*broad) : 0.012f;
    const float at = groove && directional ? narrow : alpha;
    const float ab = groove && directional ? broad : alpha;
    return l.z * shader::dielectricFresnel(h.z,1.5f) *
           shader::anisotropicGgxDistribution(local(h),at,ab) *
           shader::anisotropicSmithVisibility(l,v,at,ab);
}

int render()
{
    wchar_t path[MAX_PATH];
    const DWORD size = GetModuleFileNameW(nullptr,path,MAX_PATH);
    if (!size || size >= MAX_PATH) return 1;
    const auto folder = std::filesystem::path(path).parent_path();
    const auto mask = makeMask();
    constexpr int stride = 2*width;
    std::vector<unsigned> pixels(stride*height);
    const auto encode = [](float x) {
        x = std::clamp(x,0.f,1.f);
        const float srgb = x<=0.0031308f ? 12.92f*x : 1.055f*std::pow(x,1.f/2.4f)-0.055f;
        return unsigned(srgb*255+0.5f);
    };
    for (int degrees=-12; degrees<=12; degrees+=2) {
        double total[2]{}, tangent[2]{};
        unsigned hits = 0, aligned = 0;
        const float theta = degrees*shader::pi/180;
        const Vec3 light{std::sin(theta),0,std::cos(theta)};
        const Vec3 h{std::sin(theta/2),0,std::cos(theta/2)};
        for (int y=0; y<height; ++y) {
            for (int x=0; x<width; ++x) {
                float sum[2]{};
                for (int j=y*aa; j<(y+1)*aa; ++j) {
                    for (int i=x*aa; i<(x+1)*aa; ++i) {
                        const float nx = ((i+.5f)/aa-width/2)/radius, ny = ((j+.5f)/aa-height/2)/radius;
                        const Vec3 n{nx,ny,std::sqrt(1-nx*nx-ny*ny)};
                        const auto dir = mask[j*width*aa+i];
                        const bool groove = dir.x!=0 || dir.y!=0;
                        const float iso = radiance(n,dir,light,h,false);
                        const float aniso = groove ? radiance(n,dir,light,h,true) : iso;
                        sum[0] += iso;
                        sum[1] += aniso;
                        // Projected annulus about the specular point N = H.
                        const float dx = (nx-h.x)*radius, dy = ny*radius, r2 = dx*dx+dy*dy;
                        if (groove && r2 >= 40*40 && r2 < 130*130) {
                            ++hits;
                            total[0] += iso;
                            total[1] += aniso;
                            if (std::abs(dx*dir.x+dy*dir.y) <= std::sqrt(r2)*0.258819045f) { // sin(15 deg)
                                ++aligned;
                                tangent[0] += iso;
                                tangent[1] += aniso;
                            }
                        }
                    }
                }
                for (int k=0; k<2; ++k) {
                    const float yLinear = sum[k]/(aa*aa);
                    const unsigned c = encode(yLinear);
                    pixels[y*stride+x+k*width] = c*0x10101u;
                }
            }
        }
        if (hits==0 || !(total[0]>0 && total[1]>0)) return 1;
        std::printf("Angle %+3d, tangent share (area / isotropic / anisotropic): %.4f %.4f %.4f\n",
                    degrees,double(aligned)/hits,tangent[0]/total[0],tangent[1]/total[1]);
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info);
        info.biWidth = stride;
        info.biHeight = -height;
        info.biPlanes = 1;
        info.biBitCount = 32;
        BITMAPFILEHEADER header{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header)+sizeof(info);
        header.bfSize = header.bfOffBits+DWORD(pixels.size()*sizeof(unsigned));
        std::ofstream out(folder/("scratch-"+std::to_string(degrees)+".bmp"),std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header),sizeof(header));
        out.write(reinterpret_cast<const char*>(&info),sizeof(info));
        out.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(unsigned));
        out.close();
        if (!out) return 1;
    }
    return 0;
}
} // namespace scratch
