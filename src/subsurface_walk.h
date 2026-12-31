// Walk a closed homogeneous medium until the next boundary. Sampling the
// extinction distance already accounts for transmittance on each segment.
bool walkSubsurface(const Sphere& object, float meanFreePath, waltzkin::Vec3& p, waltzkin::Vec3& n,
                    waltzkin::Vec3& wi, waltzkin::Vec3& weight, unsigned& term,
                    unsigned active, std::uint32_t& rng,
                    float alpha, float throughput, const DirectLight& light, const std::vector<Sphere>& scene,
                    waltzkin::Vec3& out, snee::Segment& path, snee::Sampler* sampler, bool firstSegment=false)
{
    path = {};
    const auto& m = object.material;
#ifdef WALTZKIN_SSS_EXIT_TEST
    dwivedi::Guide guide(n,m.scatteringAlbedo);
#endif
    const float bias = object.radius * 1.e-6f;
    if (object.mesh) {
        p = {p.x + bias*n.x, p.y + bias*n.y, p.z + bias*n.z};
    }
    for (unsigned step = 0; ; ++step) {
        // Keep very optically thick, nearly conservative media interruptible
        // in practice. Compensate surviving paths rather than truncating them.
        bool checkLength = step >= 128 && step % 64 == 0;
#ifdef WALTZKIN_COMPARE_SPHERES
        if (walkPolicy != WalkPolicy::Fixed && walkPolicy != WalkPolicy::SparseBoundary)
            checkLength = walkPolicy != WalkPolicy::Weight &&
                          step >= (walkPolicy == WalkPolicy::Early ? 512u : 4096u) && !(step & (step-1));
        if (countUnweightedWalk) checkLength = false;
#endif
        if (checkLength) {
            if (random01(rng) >= .9f) return false;
            weight = {weight.x/.9f, weight.y/.9f, weight.z/.9f};
        }
        float distance = std::numeric_limits<float>::infinity();
        if (object.mesh) {
            if (!object.mesh->intersect(p,wi,distance,n)) return false;
        } else {
            // Always use the far root, even if roundoff places p just outside.
            const waltzkin::Vec3 v{p.x-object.center.x,p.y-object.center.y,p.z-object.center.z};
            const float b = dot(v,wi);
            distance = -b + std::sqrt(std::max(0.f,b*b + object.radius*object.radius - dot(v,v)));
            if (distance <= 0) return false;
        }
        const float flight =
#ifdef WALTZKIN_SSS_EXIT_TEST
            dwivedi::enabled && step>0 ? guide.flight(m,distance,weight,rng) :
#endif
            rgbWalk::enabled
            ? rgbWalk::sample(m, distance, weight, rng)
            : -meanFreePath * std::log(1.f - random01(rng));
        const auto start = p;
        const float t = std::min(flight,distance);
        p = {p.x + t*wi.x, p.y + t*wi.y, p.z + t*wi.z};
        if (flight >= distance) {
            if (sampler) path.flight = distance;
            if (!object.mesh)
                n = unitVector({object.center.x-p.x,object.center.y-p.y,object.center.z-p.z});
            return true;
        }
        if (!(active & subsurfaceComponent)) return false;
        // A collision strictly before the surface can round onto it. Keep
        // the next ray inside when the rounded point reaches the hit plane.
        if (object.mesh && distance-flight < bias) {
            const waltzkin::Vec3 gap{p.x-(start.x+distance*wi.x),
                                     p.y-(start.y+distance*wi.y),
                                     p.z-(start.z+distance*wi.z)};
            if (dot(gap,n)<=0)
                p = {std::nextafter(p.x,start.x),std::nextafter(p.y,start.y),std::nextafter(p.z,start.z)};
        }
        term = subsurfaceTerm;
#ifdef WALTZKIN_COMPARE_SPHERES
        ++spherePath.volumeHits;
#endif
        weight = product(weight,m.scatteringAlbedo);
        const float peak = std::max({weight.x,weight.y,weight.z});
        if (peak < .2f) {
            if (random01(rng) >= peak) return false;
            weight = {weight.x/peak,weight.y/peak,weight.z/peak};
        }
        if (sampler) {
            ++path.hits;
            path.previous = path.last;
            path.last = p;
            path.previousWeight = path.lastWeight;
            path.lastWeight = weight;
            if (firstSegment && sampler->lightCap && object.mesh && path.hits==1) {
                snee::connectCap(*sampler,object,p,weight,meanFreePath,alpha,throughput,light,scene,out);
#ifdef WALTZKIN_SSS_EXIT_TEST
                if (sampler->capExtras) {
                    // Keep the first draw and the ordinary path identical across budgets.
                    snee::Sampler extra{0,0,sampler->checkVisibility};
                    extra.capStream=sampler->extraStream;
                    waltzkin::Vec3 sum{};
                    unsigned count=1;
                    for (auto& v:*sampler->capExtras) {
                        const auto end=count*4;
                        for (;count<end;++count)
                            snee::connectCap(extra,object,p,weight,meanFreePath,alpha,throughput,light,scene,sum);
                        v=snee::advance(v,sum,1);
                    }
                    sampler->extraStream=extra.capStream;
                }
                // The outer RNG and the cap stream do not depend on the remaining walk.
                if (sampler->exitStates) {
                    *sampler->exitStates++=rng;
                    return false;
                }
#endif
            }
            if (sampler->rate>0) {
#ifdef WALTZKIN_SSS_EXIT_TEST
                const auto before = out;
#endif
                snee::connect(*sampler, object, p, weight, meanFreePath, alpha, throughput, light, scene, out);
#ifdef WALTZKIN_SSS_EXIT_TEST
                // A connection always follows another collision on this segment.
                if (rehitTest::active) {
                    rehitTest::active->add(firstSegment ? rehitTest::FirstPair : rehitTest::LaterPair,
                                           snee::sub(out,before));
                } else if (exitParts) {
                    auto& part = (firstSegment ? exitParts->direct : exitParts->reflectedDirect)[1];
                    part = snee::advance(part,snee::sub(out,before),1);
                }
#endif
            }
        }
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (dwivedi::enabled) {
            wi=guide.direction(rng);
            continue;
        }
#endif
        const float z = 2.f*random01(rng)-1.f;
        const float radius = std::sqrt(std::max(0.f,1.f-z*z));
        const float phi = 2.f*pi*random01(rng);
        wi = {radius*std::cos(phi),radius*std::sin(phi),z};
    }
}

// A diffuse exit changes only the direction after transmission was selected.
void sampleDiffuseExit(waltzkin::Vec3 normal, DielectricScatter& scatter,
                       std::optional<DielectricLightSample>& exitLight, std::uint32_t& rng)
{
    const waltzkin::Vec3 out{-normal.x, -normal.y, -normal.z};
    const float u = random01(rng), phi = 2*pi*random01(rng);
    const auto axis = std::abs(out.z) < .9f ? waltzkin::Vec3{0,0,1} : waltzkin::Vec3{1,0,0};
    const auto t = unitVector(cross(axis, out)), b = cross(out, t);
    auto wi = snee::advance({}, out, std::sqrt(1-u));
    wi = snee::advance(wi, t, std::sqrt(u)*std::cos(phi));
    scatter.direction = snee::advance(wi, b, std::sqrt(u)*std::sin(phi));
    if (exitLight) exitLight->escapeDensity = dot(out, exitLight->direction)/pi;
}

// Only the first exit facet competes with the extra light connections.
double balanceSubsurfaceExit(const Sphere& sphere, const snee::Segment& path, const snee::Sampler& sampler,
                           float meanFreePath, float alpha, waltzkin::Vec3 position,
                           waltzkin::Vec3 normal, waltzkin::Vec3 wo, DielectricLightSample& sample,
                           bool cap)
{
    const auto delta=snee::sub(path.last,path.previous);
    const auto w=cap ? snee::capBalance(sphere,path.lastWeight,meanFreePath,path.flight,
        -dot(wo,sample.direction)) : snee::forwardWeight(sampler.rate,sphere,path.previous,position,
        {-normal.x,-normal.y,-normal.z},wo,sample.direction,
        std::sqrt(dot(delta,delta)),path.flight,meanFreePath,alpha,false,path.previousWeight);
    const double reduction=(1-w)*sample.firstDensity;
    sample.escapeDensity-=reduction;
    sample.firstDensity*=w;
    return reduction;
}
