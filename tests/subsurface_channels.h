// Replay identical camera paths with and without pruning at subsequent SSS hits.
namespace channelTest {
using V = waltzkin::Vec3;

struct Result {
    Lighting light;
    std::uint32_t rng, connection, cap;
    unsigned walks;
};

bool compare(const EnvironmentLighting& env, const std::vector<Sphere>& scene,
             const char* name, bool bounces, bool expectSavings)
{
    unsigned original = 0, pruned = 0, connections = 0, caps = 0, samples = 0;
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 4096; ++i) {
        auto seed = 0x27d4eb2du * (i+1);
        const V eye{1.4f*random01(seed)-.7f, 1.4f*random01(seed)-.7f, 4};
        const V view{0,0,1};
        V normal{}, position{}, shading{};
        const auto* hit = intersectScene(scene,eye,{0,0,-1},normal,position,nullptr,&shading);
        if (!hit) return false;
        const bool shared = (i & 1) != 0;
        const bool shadows = (i & 2) != 0;
        const bool sneeOn = (i & 4) != 0;
        const bool capOn = (i & 8) != 0 && hit->mesh;
        const unsigned masks[]{allLightingComponents, subsurfaceComponent, transmissionComponent | 8u,
                               allLightingComponents & ~3u};
        const auto active = masks[(i >> 4) & 3];
        const auto rate = snee::connectionRate(*hit,env.direct,active);
        const auto metal = i & 64 ? MetalScattering::Smith : MetalScattering::KullaConty;
        const auto stream = seed ^ 0x73bca452u;
        const auto run = [&](bool splitAll) {
            rgbWalk::Scope rgb(shared);
            auto rng = seed;
            snee::Sampler sampler{sneeOn ? rate : 0.f,stream,shadows || bounces,capOn};
            ChannelAudit audit{splitAll};
            channelAudit = &audit;
            const auto value = sampleSurface(env,scene,position,normal,shading,view,*hit,
                0,4,seed,rng,bounces,shadows,metal,active,(i >> 7) % 4,4,
                rate > 0 && (sneeOn || capOn) ? &sampler : nullptr);
            channelAudit = nullptr;
            return Result{value,rng,sampler.stream,sampler.capStream,audit.walks};
        };
        const auto a = run(true), b = run(false);
        const auto equal = [](const auto& x, const auto& y) {
            return std::memcmp(&x,&y,sizeof(x)) == 0;
        };
        if (a.rng != b.rng || a.connection != b.connection || a.cap != b.cap ||
            !equal(a.light.terms,b.light.terms) || !equal(a.light.directSpecular,b.light.directSpecular) ||
            !equal(a.light.directSpecularF0,b.light.directSpecularF0) ||
            !equal(a.light.directSpecularF90,b.light.directSpecularF90) || b.walks > a.walks) {
            printf("Channel replay mismatch: %s, batch %u\n",name,i);
            return false;
        }
        for (unsigned term=0; term<componentCount; ++term) {
            const auto c=b.light.terms[term];
            if (!std::isfinite(c.x+c.y+c.z) || std::min({c.x,c.y,c.z}) < 0) return false;
            if (hasEnergy(c)) nonzero |= 1u<<term;
        }
        if (shared && (a.walks || b.walks)) return false;
        if (b.connection != stream) ++connections;
        if (b.cap != (stream ^ 0x65c27d91u)) ++caps;
        original += a.walks;
        pruned += b.walks;
        samples += 4;
    }
    printf("Channels %s: %u samples, %u -> %u color walks, SNEE %u cap %u nonzero 0x%x\n",
           name,samples,original,pruned,connections,caps,nonzero);
    const bool medium = scene.front().material.meanFreePath.x > 0;
    const unsigned required = medium ? subsurfaceComponent | transmissionComponent : 15u;
    return original && (original > pruned) == expectSavings && (connections > 0) == medium &&
           (caps > 0) == bool(scene.front().mesh) && (nonzero & required) == required;
}

bool check(EnvironmentLighting& env)
{
    env.direct={{0,0,1},{1,0,0},{0,1,0},{1100,850,620}};
    Sphere front{{},1,{}}, back{{0,0,-2.25f},1,{}};
    front.material.meanFreePath={.65f,.4f,.9f};
    front.material.scatteringAlbedo={.96f,.72f,.91f};
    front.material.roughness=.1f;
    front.material.ior=1.3f;
    back.material.meanFreePath={.52f,.93f,.44f};
    back.material.scatteringAlbedo={.74f,.93f,.86f};
    back.material.roughness=.5f;
    if (!compare(env,{front,back},"spheres-off",false,false) ||
        !compare(env,{front,back},"spheres-on",true,true)) return false;

    // A shared mesh with two slots can hit the other material even with bounces off.
    auto a=furnaceCube(true,1,true);
    if (!a.mesh || a.mesh->slots().size()!=2) {
        printf("Expected two slots on the concave mesh, found %zu\n",a.mesh ? a.mesh->slots().size() : 0);
        return false;
    }
    auto b=a;
    a.material=front.material;
    b.material=back.material;
    b.meshSlot=1;
    if (!compare(env,{a,b},"slots",false,true)) return false;

    Sphere sheet{{0,0,-1.125f},3.6f,{}};
    sheet.mesh=waltzkin::Mesh::load("../assets/builtin/meshes/sheet.ply",sheet.center,sheet.radius);
    if (!sheet.mesh) return false;
    sheet.material.thinWalled=true;
    sheet.material.transmission=1;
    sheet.material.roughness=0;
    sheet.material.absorption={.1f,.25f,.04f};
    if (!compare(env,{front,sheet,back},"thin",true,true)) return false;

    // A non-splitting medium still needs all three weights for roulette.
    auto middle=back;
    back.center.z=-4.5f;
    middle.material.meanFreePath={.8f,.8f,.8f};
    middle.material.scatteringAlbedo={.15f,.95f,.38f};
    if (!compare(env,{front,middle,back},"equal-distance",true,true)) return false;
    middle.material={};
    middle.material.transmission=1;
    middle.material.roughness=.2f;
    if (!compare(env,{front,middle,back},"glass",true,true)) return false;
    middle.material.transmission=0;
    middle.material.metallic=1;
    middle.material.conductor=waltzkin::conductorIorFromColors({.94f,.6f,.4f});
    if (!compare(env,{front,middle},"metal",true,true)) return false;

    // Both indirect lobes on the opaque receiver may see the two SSS spheres.
    Sphere receiver{{},1,{}};
    front.center={1.75f,0,1.5f};
    back.center={1.75f,0,3.6f};
    return compare(env,{receiver,front,back},"opaque",true,true);
}
}
