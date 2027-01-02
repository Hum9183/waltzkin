// The short suite requires only built-in assets and a uniform sky.
// Without Fresnel reflection, the unscattered term depends only on extinction.
// The long channel must still reach the boundary when it cannot scatter.
bool checkRgbTransmission(const EnvironmentLighting& env)
{
    using V = waltzkin::Vec3;
    Sphere s{{},.5f,{}};
    auto& m=s.material;
    m.ior=1;
    m.roughness=0;
    const V p{0,0,.5f}, n{0,0,1};
    constexpr unsigned count=1u<<20;
    for (float shortPath : {1.f,.01f}) {
        m.meanFreePath={1,shortPath,shortPath};
        m.scatteringAlbedo={0,.9f,.9f};
        for (bool shared : {false,true}) {
            SubsurfaceSettings settings;
            settings.shareRgb=shared;
            const rgbWalk::Scope walk(settings);
            std::uint32_t rng=12345678u;
            double sum=0;
            for (unsigned i=0;i<count;++i) {
                const auto l=traceSurface(env,{},p,n,n,n,s,false,2,rng,false,true,
                                          MetalScattering::KullaConty,false,transmissionComponent);
                sum+=l.terms[transmissionTerm].x;
            }
            const double mean=sum/count;
            printf("Transmission mGB=%g shared=%d R=%.9f expected=%.9f\n",
                   shortPath,shared,mean,std::exp(-1.));
            if (!(std::abs(mean-std::exp(-1.))<.01)) return false;
        }
    }
    return true;
}

bool checkRgbWalk(const EnvironmentLighting& env)
{
    if (!checkRgbTransmission(env)) return false;
    for (bool mesh : {false,true}) for (bool absorbing : {false,true}) {
        Sphere s=mesh ? furnaceCube() : Sphere{{},1,{}};
        if (mesh && !s.mesh) return false;
        auto& m=s.material;
        m.ior=absorbing ? 1.3f : 1.f;
        m.roughness=.5f;
        m.meanFreePath=absorbing ? waltzkin::Vec3{.129533679f,.095238095f,.067114094f}
                                 : waltzkin::Vec3{2,1,.5f};
        m.scatteringAlbedo=absorbing ? waltzkin::Vec3{.958549223f,.838095238f,.677852349f}
                                     : waltzkin::Vec3{1,1,1};
        constexpr int batches=64, samples=4096;
        double rows[batches][2][6]{};
        lut::parallel(batches,[&](int b){
            std::mt19937 seeds(9821+b);
            const waltzkin::Vec3 n{0,0,1};
            for (int k=0;k<samples;++k) {
                const auto seed=seeds();
                for (int mode=0;mode<2;++mode) {
                    rgbWalk::enabled=mode!=0;
                    std::uint32_t rng=seed;
                    const auto l=traceSurface(env,{},n,n,n,n,s,false,2,rng,false,true,
                                              MetalScattering::KullaConty);
                    const auto total=l.sum(allLightingComponents), straight=l.terms[transmissionTerm];
                    int ch=0;
                    for (float value:{total.x,total.y,total.z,straight.x,straight.y,straight.z})
                        rows[b][mode][ch++]+=double(value)/samples;
                }
            }
            rgbWalk::enabled=false;
        });
        for (int ch=0;ch<(absorbing?3:6);++ch) {
            const double reference=ch<3 ? 1. : std::exp(-double(1<<(ch-3)));
            double base=0,shared=0,mean=0,sq=0;
            for (const auto& row:rows) {
                base+=row[0][ch]/batches;
                shared+=row[1][ch]/batches;
                const double delta=row[1][ch]-(absorbing ? row[0][ch] : reference);
                mean+=delta/batches;
                sq+=delta*delta/batches;
            }
            const double se=std::sqrt(std::max(0.,sq-mean*mean)/(batches-1));
            printf("mesh %d skin %d ch %d base %.6f shared %.6f error %+.6f SE %.6f\n",
                   mesh,absorbing,ch,base,shared,mean,se);
            if (!std::isfinite(shared) || std::abs(mean)>5*se+1.e-5) return false;
        }
    }
    return true;
}

bool checkDefaultExit(EnvironmentLighting& env)
{
    SubsurfaceSettings settings;
    if (settings.exit != SubsurfaceExit::Diffuse || !settings.shareRgb ||
        settings.snee || settings.singleMis) return false;
    settings.snee = settings.singleMis = true;
    if (settings.useSnee() || settings.useSingleMis()) return false;
    settings.exit = SubsurfaceExit::Refracted;
    if (!settings.useSnee() || !settings.useSingleMis()) return false;

    // A perfectly smooth surface still needs explicit light sampling after
    // a diffuse exit. White sky + red disk isolates the direct contribution.
    const waltzkin::Vec3 n{0,0,1};
    Sphere s{{},1,{}};
    s.material.ior = 1.3f;
    s.material.roughness = 0;
    s.material.meanFreePath = {.2f,.2f,.2f};
    s.material.scatteringAlbedo = {.9f,.9f,.9f};
    env.direct = {n,{1,0,0},{0,1,0},{1000,0,0}};
    const auto defaults = RenderJob{}.sss;
    rgbWalk::Scope walk(defaults);
    if (!rgbWalk::enabled || rgbWalk::exitMode != SubsurfaceExit::Diffuse) return false;
    {
        settings.shareRgb = false;
        const rgbWalk::Scope reference(settings);
        if (rgbWalk::enabled || rgbWalk::exitMode != SubsurfaceExit::Refracted) return false;
        s.material.roughness = .1f;
        const auto sampler = snee::cameraSampler(settings,s,env.direct,allLightingComponents,17u,true);
        if (!sampler || sampler->lightCap || sampler->rate != 1.f || !sampler->checkVisibility) return false;
        if (snee::cameraSampler(settings,s,env.direct,transmissionComponent,17u,true)) return false;
        settings.exit = SubsurfaceExit::Diffuse;
        if (snee::cameraSampler(settings,s,env.direct,allLightingComponents,17u,true)) return false;
        s.material.roughness = 0;
    }
    if (!rgbWalk::enabled || rgbWalk::exitMode != SubsurfaceExit::Diffuse) return false;
    std::uint32_t rng = 9127;
    unsigned lit = 0;
    for (int i = 0; i < 8192; ++i) {
        const auto rgb = traceSurface(env,{},n,n,n,n,s,false,2,rng,false,true,
            MetalScattering::KullaConty,false,subsurfaceComponent).terms[subsurfaceTerm];
        if (rgb.x > rgb.y) ++lit;
        // A cosine exit can add at most E/(pi*cos(disk radius)) per unit
        // throughput. The continued path must not add the disk again.
        if (!(rgb.x >= rgb.y && rgb.x <= 1.319f*rgb.y && rgb.y == rgb.z)) return false;
    }
    env.direct = {};
    printf("Smooth diffuse exit: %u lit paths / 8192\n",lit);
    return lit > 100;
}

bool checkWalkFurnace(const EnvironmentLighting& env, ExitTest test=ExitTest::Physical)
{
    const bool compareExit=test!=ExitTest::Physical;
    rgbWalk::Scope shared(true);
    Sphere s{{},1,{}};
    auto& m=s.material;
    m.ior=1.3f;
    m.roughness=.1f;
    m.meanFreePath={.129533679f,.095238095f,.067114094f};
    m.scatteringAlbedo={.958549223f,.838095238f,.677852349f};
    const waltzkin::Vec3 n{0,0,1};
    constexpr int furnaceSamples=131072;
    bool ok=true;
    for (float z:{1.f,.25f}) {
        double sum[2][3]{},squares[2][3]{};
        for (int mode=0;mode<2;++mode) {
            dwivedi::enabled=!compareExit && mode!=0;
            setTestExit(mode ? test : ExitTest::Physical);
            std::uint32_t rng=817109u+mode;
            for (int i=0;i<furnaceSamples;++i) {
                const auto sample=traceSurface(env,{},n,n,n,{std::sqrt(1-z*z),0,z},s,false,2,
                    rng,false,true,MetalScattering::KullaConty,false,subsurfaceComponent);
                const auto v=sample.terms[subsurfaceTerm];
                int j=0;
                for (double x:{v.x,v.y,v.z}) {
                    sum[mode][j]+=x;
                    squares[mode][j++]+=x*x;
                }
            }
        }
        for (int j=0;j<3;++j) {
            const double a=sum[0][j]/furnaceSamples,b=sum[1][j]/furnaceSamples;
            const double se=std::sqrt(((squares[0][j]+squares[1][j])/furnaceSamples-a*a-b*b)/(furnaceSamples-1));
            printf("FURNACE %.2f %d %.9g %.9g %.9g\n",z,j,a,b,se);
            ok=ok && a>0 && b>0 && (test==ExitTest::Diffuse ? (a<=1 && b<=1) : std::abs(a-b)<=5*se);
        }
    }
    dwivedi::enabled=false;
    setTestExit(ExitTest::Physical);
    return ok;
}

bool checkSubsurface(const EnvironmentLighting& env)
{
    auto model = readAssetSet("../assets/builtin/models/spheres.json");
    if (!model || !selectPreset(*model,"subsurface")) return false;
    for (const auto& obj : *model->spheres)
        if (!(obj.material.meanFreePath.x > 0) || obj.material.thinWalled) return false;

    Sphere s{{},1,{}};
    auto& m = s.material;
    m.meanFreePath = {1,1,1};
    m.ior = 1;
    m.scatteringAlbedo = {1,1,1};
    const waltzkin::Vec3 n{0,0,1};
    std::uint32_t rng = 1618;
    const auto eval = [&](unsigned active) {
        return traceSurface(env,{},n,n,n,n,s,false,2,rng,false,true,
                            MetalScattering::KullaConty,false,active);
    };
    constexpr int count = 131072;
    double straight = 0, scattered = 0, isolated = 0;
    int displaced = 0;
    for (int i=0; i<count; ++i) {
        const auto l = eval(allLightingComponents);
        straight += l.terms[transmissionTerm].x;
        scattered += l.terms[subsurfaceTerm].x;
        if (std::abs(l.sum(allLightingComponents).x-1) > 1.e-5f) return false;
        const auto only = eval(subsurfaceComponent);
        isolated += only.terms[subsurfaceTerm].x;
        if (only.terms[transmissionTerm].x != 0) return false;

        auto p=n;
        waltzkin::Vec3 inward{0,0,-1}, wi=inward, w{1,1,1};
        unsigned term = transmissionTerm;
        waltzkin::Vec3 unused{};
        snee::Segment segment{};
        if (!walkSubsurface(s,m.meanFreePath.x,p,inward,wi,w,term,allLightingComponents,rng,
                            0,1,env.direct,{},unused,segment,nullptr) ||
            std::abs(dot(p,p)-1) > 1.e-5f || dot(inward,wi) >= 0) return false;
        if (term == subsurfaceTerm && p.x*p.x+p.y*p.y > .01f) ++displaced;
    }
    const double expected = std::exp(-2.);
    std::printf("SSS straight %.6f scattered %.6f isolated %.6f displaced %.6f\n",
                straight/count,scattered/count,isolated/count,double(displaced)/count);
    if (!(std::abs(straight/count-expected)<.005 && std::abs(scattered/count+expected-1)<.005 &&
          std::abs(isolated/count+expected-1)<.005 && displaced > count/2)) return false;

    m.scatteringAlbedo = {1,.5f,0};
    double green = 0;
    for (int i=0; i<count; ++i) {
        const auto rgb = eval(allLightingComponents).terms[subsurfaceTerm];
        if (!(rgb.x >= rgb.y && rgb.z == 0)) return false;
        green += rgb.y;
    }
    if (!(green>0 && green<scattered)) return false;
    m = readMaterial(jsonApi::JsonObject::Parse(
        LR"({"baseColor":[1,1,1],"ior":1,"subsurface":{"meanFreePath":[2,1,0.5]}})"),.5);
    double rgbStraight[3]{};
    for (int i=0;i<count;++i) {
        const auto l = eval(allLightingComponents);
        const auto v = l.terms[transmissionTerm];
        const auto total = l.sum(allLightingComponents);
        for (float e : {total.x,total.y,total.z}) if (!(std::abs(e-1)<1.e-5f)) return false;
        rgbStraight[0]+=v.x;
        rgbStraight[1]+=v.y;
        rgbStraight[2]+=v.z;
    }
    std::printf("SSS RGB straight %.6f %.6f %.6f\n",rgbStraight[0]/count,rgbStraight[1]/count,rgbStraight[2]/count);
    for (int i=0;i<3;++i)
        if (std::abs(rgbStraight[i]/count-std::exp(-double(1<<i)))>.005) return false;
    m.ior = 1.4f;
    m.scatteringAlbedo = {1,1,1};
    m.meanFreePath = {.25f,.25f,.25f};
    double sum = 0, squares = 0;
    for (int i=0; i<count; ++i) {
        const double energy = eval(allLightingComponents).sum(allLightingComponents).x;
        sum += energy;
        squares += energy*energy;
    }
    const double mean = sum/count, se = std::sqrt(std::max(0.,squares/count-mean*mean)/count);
    std::printf("SSS rough furnace %.6f SE %.6f\n",mean,se);
    return std::abs(mean-1)<.001+5*se && std::abs(mean-1)<.01;
}

bool checkSubsurfaceRegression(EnvironmentLighting& env)
{
    // The channel checks install their own direct light, so run them last.
    return loadFurnaceMaterials() && checkSubsurface(env) && checkDefaultExit(env) &&
           checkRgbWalk(env) && checkWalkFurnace(env,ExitTest::DiffuseOnTransmission) &&
           channelTest::check(env);
}
