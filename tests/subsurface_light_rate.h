// Experimental scene-wide multiplier for the existing SNEE probability.
// Compare direct normal illuminance with sky irradiance averaged over normals.
namespace lightRate {
constexpr double circlePi = 3.14159265358979323846;

double luminance(waltzkin::Vec3 rgb)
{
    return .2126*rgb.x + .7152*rgb.y + .0722*rgb.z;
}

double meanSkyLux(const Environment& sky)
{
    double integral = 0;
    for (int row=0; row<Environment::height; ++row) {
        const auto* pixels = sky.data()+row*Environment::width;
        double sum = 0;
        for (int x=0; x<Environment::width; ++x) sum += luminance(pixels[x]);
        const double top = circlePi*row/Environment::height;
        const double bottom = circlePi*(row+1)/Environment::height;
        integral += sum*(std::cos(top)-std::cos(bottom));
    }
    // Average positive cosine over a sphere is 1/4, independent of direction.
    return integral*(2*circlePi/Environment::width)*sceneUnitLuminance/4;
}

float multiplier(double normalLux, double skyLux)
{
    if (normalLux<=0 || normalLux<skyLux) return 0;
    return normalLux<2*skyLux ? 1.f/3 : 1.f;
}

// One decision for the whole image, independent of the transport random stream.
// Use the center of the light disk. Occluded samples still count in the mean.
struct ViewLight {
    int hits=0;
    double incident=0, visible=0;

    float choice(double skyLux) const
    {
        // Apply the previous thresholds to the mean projected illuminance.
        // An unoccluded uniform distribution of normals has mean cosine 1/4.
        return multiplier(4*visible,skyLux);
    }
};

ViewLight project(const std::vector<Sphere>& scene, const Camera& camera,
                  const DirectLight& light, ImageSize grid, bool shadows=true)
{
    ViewLight result;
    if (!light.enabled()) return result;
    for (int y=0;y<grid.height;++y) for (int x=0;x<grid.width;++x) {
        waltzkin::Vec3 n,wo,pos;
        const auto* hit=primaryHit(scene,x,y,grid,camera,n,wo,pos);
        if (!hit || !snee::connectionRate(*hit,light,subsurfaceComponent)) continue;
        ++result.hits;
        const float cosine=dot(n,light.direction);
        if (cosine<=0) continue;
        const auto start=snee::advance(pos,n,.0001f);
        const auto trans=shadows ? shadowTransmission(scene,start,light.direction)
                                 : waltzkin::Vec3{1,1,1};
        result.incident+=cosine*luminance(light.illuminanceLux);
        result.visible+=cosine*luminance(product(light.illuminanceLux,trans));
    }
    if (result.hits) {
        result.incident/=result.hits;
        result.visible/=result.hits;
    }
    return result;
}

bool checkView()
{
    const Camera camera{0,1,0,1,4,0,0,{},.5f,.5f};
    Sphere sphere{{},1,{}};
    sphere.material.meanFreePath={.1f,.1f,.1f};
    sphere.material.roughness=.1f;
    sphere.material.ior=1.3f;
    DirectLight light{};
    light.illuminanceLux={1000,1000,1000};
    light.direction={.8f,0,-.6f};
    const auto lit=project({sphere},camera,light,{1,1});
    const Sphere blocker{{.8f,0,-1.6f},.2f,{}};
    const auto shaded=project({sphere,blocker},camera,light,{1,1});
    const auto unshadowed=project({sphere,blocker},camera,light,{1,1},false);
    const auto empty=project({},camera,light,{8,8});
    light.direction={0,0,1};
    const auto back=project({sphere},camera,light,{1,1});
    return lit.hits==1 && std::abs(lit.visible-600)<.001 &&
           lit.choice(1000)==1 && lit.choice(1500)==1.f/3 && lit.choice(3000)==0 &&
           shaded.hits==1 && shaded.incident==lit.visible && shaded.visible==0 &&
           unshadowed.visible==lit.visible &&
           empty.hits==0 && empty.choice(0)==0 && back.hits==1 && back.incident==0;
}

bool check(const Environment& uniform)
{
    const double sky = meanSkyLux(uniform);
    const double expected = circlePi*sceneUnitLuminance;
    printf("Uniform sky %.6f lx, expected %.6f lx\n",sky,expected);
    if (std::abs(sky-expected)>1.e-6*expected || multiplier(0,0)!=0 ||
        multiplier(1,0)!=1 || multiplier(0,sky)!=0) return false;
    for (double scale : {.001,1.,1000.}) {
        const double e = sky*scale;
        if (multiplier(.99*e,e)!=0 || multiplier(e,e)!=1.f/3 ||
            multiplier(1.99*e,e)!=1.f/3 || multiplier(2*e,e)!=1) return false;
    }
    return checkView();
}

// The view test assigns the same material to every slot in a local scene copy.
struct ViewOptions {
    std::string model;
    float yawDegrees, pitchDegrees;
    std::optional<float> lightAngle;
};

bool reportView(const ViewOptions& view, DirectLight light, double skyLux)
{
    if (!loadAssetSets()) return false;
    const auto model=std::find_if(assetSets.begin(),assetSets.end(),
        [&](const auto& item){ return item.id==view.model; });
    const int skin=materialIndex("subsurface.skin-10");
    if (model==assetSets.end() || skin<0) return false;
    auto scene=*model->spheres;
    for (auto& s:scene) s.material=materialLibrary[skin].value;
    Camera camera=currentCamera();
    const float y=view.yawDegrees*pi/180, p=view.pitchDegrees*pi/180;
    camera.sy=std::sin(y);
    camera.cy=std::cos(y);
    camera.sp=std::sin(p);
    camera.cp=std::cos(p);
    camera.scaleX=camera.scaleY;
    if (view.lightAngle) {
        const float a=*view.lightAngle*pi/180;
        light.direction=camera.rotate(std::sin(a),0,-std::cos(a));
    }
    for (int width : {16,32,64,96,192}) {
        const auto v=project(scene,camera,light,{width,width});
        printf("Grid %d hits %d, incident %.8g lx, visible %.8g lx, multipliers %.8g %.8g\n",
               width,v.hits,v.incident,v.visible,multiplier(4*v.incident,skyLux),v.choice(skyLux));
    }
    return true;
}

bool report(const std::string& id, double scale, const ViewOptions* view=nullptr)
{
    if (!(scale>=0 && std::isfinite(scale))) return false;
    assetsDirectory = std::filesystem::current_path().parent_path()/"assets";
    if (!loadEnvironmentPresets()) return false;
    for (const auto& preset : environmentPresets) {
        if (preset.id!=id) continue;
        Environment sky;
        DirectLight light{};
        if (!sky.load(assetsDirectory/preset.hdr,{},preset.unitLuminance/sceneUnitLuminance) ||
            (!preset.lightData.empty() && !light.load(assetsDirectory/preset.lightData))) return false;
        const double normalLux = scale*luminance(light.illuminanceLux);
        if (!std::isfinite(normalLux)) return false;
        const double skyLux = meanSkyLux(sky);
        printf("Direct %.8g lx, sky %.8g lx, multiplier %.8g\n",
               normalLux,skyLux,multiplier(normalLux,skyLux));
        if (view) {
            const float y=preset.yawDegrees*pi/180, p=preset.pitchDegrees*pi/180;
            const EnvironmentRotation rotation{std::sin(y),std::cos(y),std::sin(p),std::cos(p)};
            light.direction=rotation.toWorld(light.direction);
            if (scale>std::numeric_limits<float>::max()) return false;
            light.illuminanceLux=snee::advance({},light.illuminanceLux,float(scale));
            if (!std::isfinite(luminance(light.illuminanceLux))) return false;
            return reportView(*view,light,skyLux);
        }
        return true;
    }
    return false;
}
}
