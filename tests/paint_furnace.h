#pragma once

namespace paint {
using waltzkin::Vec3;

bool inputs()
{
    const auto invalid = [](const wchar_t* fields) {
        const auto json = jsonApi::JsonObject::Parse(winrt::hstring(
            std::wstring(L"{\"baseColor\":[1,1,1],\"scratches\":{\"maxLength\":0.02,\"roughness\":0.245,")
            + fields + L"}"));
        try { readMaterial(json,.08); }
        catch (const winrt::hresult_error&) { return true; }
        return false;
    };
    return invalid(L"\"width\":0,\"density\":5,\"anisotropy\":1}") &&
           invalid(L"\"width\":0.03,\"density\":5,\"anisotropy\":1}") &&
           invalid(L"\"width\":0.001,\"density\":33,\"anisotropy\":1}") &&
           invalid(L"\"width\":0.001,\"density\":5,\"anisotropy\":1.5}") &&
           invalid(L"\"width\":0.001,\"density\":5,\"anisotropy\":1,\"seed\":0.1}") &&
           invalid(L"\"width\":0.001,\"density\":5,\"anisotropy\":1},\"metallic\":1") &&
           invalid(L"\"width\":0.001,\"density\":5,\"anisotropy\":1},\"transmission\":1") &&
           invalid(L"\"width\":0.001,\"density\":5,\"anisotropy\":1},\"subsurface\":{\"meanFreePath\":1}");
}

// Uniform projected-area samples of the same sphere patch. Only the direct
// light moves. The test uses the production disk sampler and linear radiance.
bool sweep(const Sphere& iso, const Sphere& aniso)
{
    constexpr int side = 1024;
    constexpr Vec3 view{0,0,1};
    for (float degrees : {-12.f,0.f,12.f}) {
        EnvironmentLighting env{};
        const float angle = degrees*pi/180;
        const Vec3 light{std::sin(angle),0,std::cos(angle)};
        env.direct = {light,{light.z,0,-light.x},{0,1,0},{1000,1000,1000}};
        const float cx = std::sin(angle/2);
        double total[2]{}, aligned[2]{};
        int count = 0, tangent = 0, area = 0;
        for (int j=0; j<side; ++j) for (int i=0; i<side; ++i) {
            const float x = (i+.5f)/side*.52f-.26f, y = (j+.5f)/side*.52f-.26f;
            const float dx = x-cx, r2 = dx*dx+y*y;
            if (r2 < .05f*.05f || r2 >= .15f*.15f) continue;
            ++area;
            const Vec3 p{x*aniso.radius,y*aniso.radius,std::sqrt(1-x*x-y*y)*aniso.radius};
            const Vec3 n = unitVector(p);
            std::optional<waltzkin::Material> a,b;
            const auto& m = resolveScratches(aniso.material,p,aniso.center,aniso.radius,n,a);
            const auto& other = resolveScratches(iso.material,p,iso.center,iso.radius,n,b);
            if (bool(a) != bool(b)) return false;
            if (!a) continue;
            const waltzkin::GgxFrame frame(n,*m.anisotropy);
            const waltzkin::GgxFrame control(n,*other.anisotropy);
            if (std::abs(dot(frame.t,frame.b))>1.e-5f || dot(frame.b,control.b)<.99999f ||
                std::abs(frame.alphaT*frame.alphaB-control.alphaT*control.alphaB)>1.e-7f) return false;
            // B follows the scratch. Compare its projected direction to the tangent of the ring.
            const auto line = frame.b;
            const bool match = std::abs(line.x*dx+line.y*y) <= .258819045f*std::sqrt(r2*(line.x*line.x+line.y*line.y));
            ++count;
            tangent += match;
            for (int k=0; k<2; ++k) {
                std::uint32_t seed = 19+j*side+i;
                const auto result = traceSurface(env,{},p,n,n,view,k?aniso:iso,true,0,seed,
                    false,false,MetalScattering::KullaConty,true,2);
                const float value = result.terms[1].x;
                const float cached = float(1000)*(result.directSpecularF0[0].x+result.directSpecularF90[0].x);
                if (!(value>0 && std::abs(cached/value-1)<.0001f)) return false;
                total[k] += value;
                if (match) aligned[k] += value;
            }
        }
        if (!count) return false;
        const double fraction = double(tangent)/count, isotropic = aligned[0]/total[0], anisotropic = aligned[1]/total[1];
        std::printf("Light %+.0f coverage %.6f tangent area %.6f ISO %.6f ANISO %.6f\n",
                    degrees,double(count)/area,fraction,isotropic,anisotropic);
        if (!(fraction>.10 && fraction<.25 && std::abs(fraction-isotropic)<.08 && anisotropic>.60)) return false;
    }
    return true;
}

bool furnace(Sphere sphere)
{
    EnvironmentLighting env{};
    if (!loadUniformSky(env)) return false;
    sphere.material.baseColor = {1,1,1};
    // Locate one actual scratch and integrate over incoming directions at this point.
    for (int i=0; i<4096; ++i) {
        const float x = i*.0001f;
        const Vec3 n{x,0,std::sqrt(1-x*x)};
        const Vec3 p{n.x*sphere.radius,0,n.z*sphere.radius};
        std::optional<waltzkin::Material> hit;
        const auto& m = resolveScratches(sphere.material,p,sphere.center,sphere.radius,n,hit);
        if (!hit) continue;
        const waltzkin::GgxFrame frame(n,*m.anisotropy);
        for (const float cosine : {1.f,.6f,.28f,.08f}) for (int axis=0; axis<2; ++axis) {
            if (cosine==1 && axis==1) continue;
            const auto t = axis ? frame.b : frame.t;
            const float sine = std::sqrt(1-cosine*cosine);
            const Vec3 view{cosine*n.x+sine*t.x,cosine*n.y+sine*t.y,cosine*n.z+sine*t.z};
            constexpr int batches = 8, samples = 16384;
            double diffuse=0, specular=0;
            std::uint32_t rng=931;
            for (int k=0; k<batches*samples; ++k) {
                const auto uv = indirectSobolSample(k%samples,255+k/samples,12,true,0,1);
                const auto result = traceSurface(env,{},p,n,n,view,sphere,(k&2)==0,1,rng,
                    false,false,MetalScattering::KullaConty,false,12,&uv,true,nullptr,PathChannel::All,&m);
                diffuse += result.terms[2].x;
                specular += result.terms[3].x;
            }
            const double sum = (diffuse+specular)/(batches*samples);
            std::printf("Ratio %.1f NoV %.2f %c diffuse %.7f specular %.7f sum %.7f\n",
                frame.alphaT/frame.alphaB,cosine,axis?'B':'T',diffuse/(batches*samples),specular/(batches*samples),sum);
            if (!(std::abs(sum-1)<.005 && diffuse>0 && specular>0)) return false;
        }
        return true;
    }
    return false;
}

bool check()
{
    if (!inputs() || !loadFurnaceMaterials() || !loadMaterials("../assets/builtin/materials/paint.json")) return false;
    auto model = readAssetSet("../assets/builtin/models/paint.json");
    if (!model || model->spheres->size()!=1 || model->preset().id!="anisotropic") return false;
    const auto aniso = model->spheres->front();
    if (!selectPreset(*model,"isotropic")) return false;
    const auto iso = model->spheres->front();
    if (!selectPreset(*model,"clean") || model->spheres->front().material.scratches ||
        !iso.material.scratches || !aniso.material.scratches ||
        iso.material.scratches->ggx.alphaT!=iso.material.scratches->ggx.alphaB ||
        aniso.material.scratches->ggx.alphaT<=aniso.material.scratches->ggx.alphaB) return false;
    const bool ok = sweep(iso,aniso) && furnace(iso) && furnace(aniso);
    std::puts(ok?"PASS":"FAIL");
    return ok;
}
} // namespace paint
