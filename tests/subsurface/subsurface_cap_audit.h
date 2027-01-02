namespace capAudit {
using V=waltzkin::Vec3;
using Collision=snee::Sampler::Collision;
struct Record {
    V added,removed;
    Collision collisions[32];
};
static_assert(sizeof(Record)==(6+7*32)*sizeof(float));

// Integrate the transferred term over a uniform solid-angle cone. Integrate
// the first facet height analytically, using world-space refraction geometry.
double integrate(const Collision& hit,const Sphere& s,const DirectLight& light,std::mt19937& gen)
{
    using snee::advance;
    const auto u=[&] {return (double(gen())+.5)/4294967296.;};
    const float a=float(u()),b=float(u());
    float axial;
    const V l=light.sample(a,b,axial);
    const auto& mat=s.material;
    const double eta=1./mat.ior, c=eta+(1-eta)*u(), phi=2*pi*u();
    const V axis=unitVector(cross(std::abs(l.y)<.9f?V{0,1,0}:V{1,0,0},l));
    const double radius=std::sqrt(1-c*c);
    const V d=unitVector(advance(advance(advance({},l,float(c)),axis,float(radius*std::cos(phi))),
                               cross(l,axis),float(radius*std::sin(phi))));
    V n;
    float t=std::numeric_limits<float>::infinity();
    if (!s.mesh->intersect(hit.x,d,t,n)) return 0;
    const double z=-dot(n,d), w=-dot(n,l);
    if (w<=0 || z<=eta*w) return 0;
    const auto surface=advance(advance(hit.x,d,t),n,-.0001f);
    float farT=std::numeric_limits<float>::infinity();
    V unused;
    if (s.mesh->intersect(surface,l,farT,unused)) return 0;
    const V h=advance(d,l,-float(eta)), tangent=cross(h,n);
    const double h2=dot(h,h), v=(1-eta*c)/std::sqrt(h2), o=(c-eta)/std::sqrt(h2);
    const double rs=(v-eta*o)/(v+eta*o), rp=(eta*v-o)/(eta*v+o);
    const double alpha2=std::pow(double(mat.roughness),4);
    const double den=dot(tangent,tangent)+alpha2*dot(n,h)*dot(n,h);
    const double D=alpha2*h2*h2/(pi*den*den);
    const auto shape=[&](double x){return .5*(1+std::sqrt(1+alpha2*(1/(x*x)-1)));};
    const double i=shape(z),j=shape(w);
    const double beta=std::exp(std::lgamma(i)+std::lgamma(j)-std::lgamma(i+j));
    const auto m=mat.meanFreePath, albedo=mat.scatteringAlbedo, k=hit.weight, lux=light.illuminanceLux;
    const double r=std::exp(-double(t)/m.x),g=std::exp(-double(t)/m.y),bl=std::exp(-double(t)/m.z);
    const auto mix=product(k,albedo);
    const double survive=(mix.x*r+mix.y*g+mix.z*bl)/(mix.x+mix.y+mix.z);
    const double y=.2126*k.x*r*lux.x+.7152*k.y*g*lux.y+.0722*k.z*bl*lux.z;
    // q relative to the isotropic phase density. Width fixed by this test.
    const double mass=(1-eta*eta)/(1-.9375*eta*eta);
    const double ratio=.25*c/(mass*std::pow(1-.9375*c*c,2));
    return hit.throughput*y/(sceneUnitLuminance*axial)*.5*(1-eta)*ratio/(ratio+survive)
        *D*(1-.5*(rs*rs+rp*rp))*v*o*beta/(z*h2);
}

// Repeat the ordinary exit alone with fresh phase, flight, disk and facet draws.
double ordinary(const Collision& hit,const Sphere& s,const DirectLight& light,std::uint32_t& rng)
{
    const float z=2*random01(rng)-1,phi=2*pi*random01(rng),r=std::sqrt(std::max(0.f,1-z*z));
    const V d{r*std::cos(phi),r*std::sin(phi),z};
    V n,k=hit.weight;
    float t=std::numeric_limits<float>::infinity();
    if (!s.mesh->intersect(hit.x,d,t,n) || rgbWalk::sample(s.material,t,k,rng)<t) return 0;
    const float a=random01(rng),b=random01(rng),eta=1/s.material.ior;
    float axial;
    const auto l=light.sample(a,b,axial);
    if (dot(n,l)>=0 || dot(d,l)<=eta) return 0;
    const auto surface=snee::advance(snee::advance(hit.x,d,t),n,-.0001f);
    V unused;
    float farT=std::numeric_limits<float>::infinity();
    if (s.mesh->intersect(surface,l,farT,unused)) return 0;
    DielectricLightSample disk{l};
    const float rough=s.material.roughness;
    sampleDielectricBoundary(n,{-d.x,-d.y,-d.z},rough*rough,eta,rng,&disk);
    const double removed=1-snee::capBalance(s,hit.weight,s.material.meanFreePath.x,t,dot(d,l));
    const V v=product(k,light.illuminanceLux);
    return (.2126*v.x+.7152*v.y+.0722*v.z)*hit.throughput*disk.firstDensity*removed/
           (eta*eta*sceneUnitLuminance*axial);
}

// Preserve the exit states as a multiset while breaking their pairing with
// entry. Also test fresh states and a separate solid-angle integral.
bool compareSeeds(const Sphere& s,const DirectLight& light,const std::vector<Record>& rows,
                  const std::vector<std::array<std::uint32_t,32>>& states,unsigned index)
{
    std::vector<std::uint32_t> shuffled;
    std::vector<size_t> slots;
    double added=0;
    for (size_t i=0;i<rows.size();++i) {
        const auto a=rows[i].added;
        added+=.2126*a.x+.7152*a.y+.0722*a.z;
        for (unsigned j=0;j<32;++j) if (rows[i].collisions[j].throughput>0) {
            slots.push_back(i*32+j);
            shuffled.push_back(states[i][j]);
        }
    }
    if (slots.empty()) return false;
    std::mt19937 shuffle(index);
    std::shuffle(shuffled.begin(),shuffled.end(),shuffle);
    std::vector<std::array<double,4>> estimates(slots.size());
    renderPixelRanges(slots.size(),[&](size_t begin,size_t end) {
        rgbWalk::Scope worker(true);
        std::seed_seq keys{index,unsigned(begin),79343u};
        std::mt19937 gen(keys);
        for (size_t k=begin;k<end;++k) {
            const auto i=slots[k]/32,j=slots[k]%32;
            const auto& hit=rows[i].collisions[j];
            std::uint32_t original=states[i][j], independent=gen();
            auto& v=estimates[k];
            v[0]=ordinary(hit,s,light,original);
            v[1]=ordinary(hit,s,light,shuffled[k]);
            v[2]=ordinary(hit,s,light,independent);
            v[3]=integrate(hit,s,light,gen);
        }
        return true;
    });
    std::array<double,4> sums{};
    for (const auto& v:estimates) for (size_t j=0;j<sums.size();++j) sums[j]+=v[j];
    const double count=double(rows.size()*32);
    printf("SEEDS %u %zu %.12g",index,slots.size(),added/count);
    for (double x:sums) printf(" %.12g",x/count);
    printf("\n");
    fflush(stdout);
    return true;
}

bool check(const std::vector<Sphere>& scene,const DirectLight& light,int runs,unsigned seed)
{
    if (scene.size()!=1 || !scene.front().mesh) return false;
    std::vector<Record> rows(512);
    std::vector<std::array<double,65>> values(rows.size()*32);
    // Worker-local RGB state is restored after each range.
    for (int run=0;run<runs;++run) {
        std::ifstream f("audit-"+std::to_string(seed+run)+".bin",std::ios::binary);
        if (!f.read(reinterpret_cast<char*>(rows.data()),rows.size()*sizeof(Record))) return false;
        renderPixelRanges(values.size(),[&](size_t begin,size_t end) {
            std::seed_seq keys{seed,unsigned(run),unsigned(begin)};
            std::mt19937 gen(keys);
            std::seed_seq replayKeys{seed,unsigned(run),unsigned(begin),91435u};
            std::mt19937 replay(replayKeys);
            rgbWalk::Scope worker(true);
            for (auto k=begin;k<end;++k) {
                const auto& hit=rows[k/32].collisions[k%32];
                auto& v=values[k];
                v={};
                if (hit.throughput<=0) continue;
                for (int j=0;j<32;++j) v[0]+=integrate(hit,scene.front(),light,gen)/32;
                for (int j=0;j<64;++j) {
                    std::uint32_t rng=replay();
                    v[1+j]=ordinary(hit,scene.front(),light,rng);
                }
            }
            return true;
        });
        std::array<double,65> sum{};
        for (const auto& v:values) for (size_t j=0;j<sum.size();++j) sum[j]+=v[j]/values.size();
        printf("REFERENCE %u",seed+run);
        for (double x:sum) {
            if (!std::isfinite(x)) return false;
            printf(" %.12g",x);
        }
        printf("\n");
        fflush(stdout);
    }
    return true;
}
}
