// Test-only instrumentation for the first re-hit after a primary SSS event.
// Each row starts after one, or two or more, collisions in the first medium.
namespace rehitTest {
enum Bin {
    SurfaceDirect, ClearDirect, SingleDirect, FirstPair, LaterPair, Separated,
    Reflected, ClearSky, ScatteredSky, Further, OriginalFirst, OriginalLater, Count
};

Bin exitBin(unsigned hits,unsigned consecutive,int boundary)
{
    if (!hits) return ClearDirect;
    if (hits==1) return SingleDirect;
    if (consecutive<2) return Separated;
    return boundary==1 ? FirstPair : LaterPair;
}

using V=waltzkin::Vec3;
using Bins=std::array<V,Count>;
using Parts=std::array<Bins,2>;
static_assert(sizeof(Parts)==2*Count*3*sizeof(float));
thread_local Parts* parts=nullptr;

struct Probe {
    Bins* bins;
    float throughput;
    V weight;
    bool further=false;

    void add(Bin event,V v) const
    {
        auto& sum=(*bins)[event];
        sum.x+=v.x*throughput*weight.x;
        sum.y+=v.y*throughput*weight.y;
        sum.z+=v.z*throughput*weight.z;
    }
};

thread_local Probe* active=nullptr;
struct Scope {
    Probe probe;
    Probe* previous=active;
    Scope(bool primary,bool multiple,float throughput,V weight)
        :probe{primary && parts ? &(*parts)[multiple] : nullptr,throughput,weight}
    {
        if (probe.bins) active=&probe;
    }
    ~Scope() { active=previous; }
};
} // namespace rehitTest
