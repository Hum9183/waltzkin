// Commands for individual experiments. No fallthrough to the glass furnace.
int runSubsurfaceTest(int argc, char** argv)
{
    const std::string command=argv[1];
    if (argc==3 && command=="--sss-dragon-sweep") return dragonSearch::check(argv[2],dragonSearch::Mode::Sweep) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-sharp") return dragonSearch::check(argv[2],dragonSearch::Mode::Sharp) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-outliers") return dragonSearch::check(argv[2],dragonSearch::Mode::Outliers) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-mixture") return dragonSearch::check(argv[2],dragonSearch::Mode::Mixture) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-far") return dragonSearch::check(argv[2],dragonSearch::Mode::Far) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-replay") return dragonSearch::check(argv[2],dragonSearch::Mode::Replay) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-pixels-repeat") return dragonSearch::check(argv[2],dragonSearch::Mode::PixelsRepeat) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-pixels") return dragonSearch::check(argv[2],dragonSearch::Mode::Pixels) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-random") return dragonSearch::check(argv[2],dragonSearch::Mode::Random) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-coverage-peak") return dragonSearch::check(argv[2],dragonSearch::Mode::CoveragePeak) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-coverage") return dragonSearch::check(argv[2],dragonSearch::Mode::Coverage) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-peak") return dragonSearch::check(argv[2],dragonSearch::Mode::Peak) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-mass") return dragonSearch::check(argv[2],dragonSearch::Mode::Mass) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-split") return dragonSearch::check(argv[2],dragonSearch::Mode::Split) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-mis") return dragonSearch::check(argv[2],dragonSearch::Mode::Mis) ? 0 : 1;
    if (argc==3 && command=="--sss-dragon-search") return dragonSearch::check(argv[2]) ? 0 : 1;
    if (argc==2 && command=="--sss-inside") return slopeTest::check(true) ? 0 : 1;
    if (argc==2 && command=="--sss-slope") return slopeTest::check() ? 0 : 1;
    if (argc==2 && command=="--sss-fold") return foldTest::check() ? 0 : 1;
    if (argc==2 && command=="--sss-faces") return faceTest::check() ? 0 : 1;
    if (argc==2 && command=="--sss-triangle") return triangleTest::check() ? 0 : 1;
    if (argc==2 && command=="--sss-plane") return plane::check() ? 0 : 1;
    if (argc==2 && command=="--sss-angles") return integral::angles() ? 0 : 1;
    if (argc==2 && command=="--sss-integral") return integral::check() ? 0 : 1;
    if (command=="--sss-boundary-audit" && (argc==8 || argc==11)) {
        const std::string mode=argv[7];
        const bool crop=mode=="region" || mode=="region-base" || mode=="point" || mode=="thin" || mode=="mixed"
                        || mode=="raw-crop";
        if (crop != (argc==11)) return 1;
        if (argc==11) {
            for (int i=8;i<11;++i) {
                const std::string arg=argv[i];
                if (arg.empty() || arg.size()>3 || arg.find_first_not_of("0123456789")!=std::string::npos) return 1;
            }
            return boundaryTest::run(argv[2],argv[3],std::atoi(argv[4]),std::strtoul(argv[5],nullptr,10),
                                     std::atoi(argv[6]),mode,std::atoi(argv[8]),std::atoi(argv[9]),std::atoi(argv[10])) ? 0 : 1;
        }
        return boundaryTest::run(argv[2],argv[3],std::atoi(argv[4]),std::strtoul(argv[5],nullptr,10),
                                 std::atoi(argv[6]),mode) ? 0 : 1;
    }
    if ((command=="--sss-light-rate" && argc>2) || command=="--sss-view-rate") {
        const auto number=[](const char* arg) {
            char* end=nullptr;
            const double value=std::strtod(arg,&end);
            return end==arg || *end ? std::numeric_limits<double>::quiet_NaN() : value;
        };
        if (command=="--sss-light-rate") {
            if (argc>4) return 1;
            return lightRate::report(argv[2],argc==4 ? number(argv[3]) : 1) ? 0 : 1;
        }
        if (argc<6 || argc>8) return 1;
        const double y=number(argv[4]), p=number(argv[5]);
        if (!(std::abs(y)<=360 && std::abs(p)<=90)) return 1;
        lightRate::ViewOptions view{argv[3],float(y),float(p),{}};
        if (argc==8) {
            const double angle=number(argv[7]);
            if (!(std::abs(angle)<=180)) return 1;
            view.lightAngle=float(angle);
        }
        return lightRate::report(argv[2],argc>=7 ? number(argv[6]) : 1,&view) ? 0 : 1;
    }
    if (command=="--sss-ear" && (argc==5 || argc==7)) {
        for (int i=2;i<=4;++i) {
            const std::string arg=argv[i];
            if (arg.empty() || arg.size()>9 || arg.find_first_not_of("0123456789")!=std::string::npos) return 2;
        }
        if (argc==7 && (!*argv[5] || (std::string(argv[6])!="0" && std::string(argv[6])!="180"))) return 1;
        return earTest::run(std::atoi(argv[2]),std::atoi(argv[3]),std::atoi(argv[4]),
                            argc==7 ? argv[5] : "", argc==7 ? std::atoi(argv[6]) : 0) ? 0 : 1;
    }
    if (command=="--sss-exit-shapes" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && exitShapes::measure(white) ? 0 : 1;
    }
    if (command=="--sss-exit-slab" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && checkExitSlab(white) ? 0 : 1;
    }
    if (command=="--sss-mixed-furnace" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && checkWalkFurnace(white,ExitTest::DiffuseMultiple) ? 0 : 1;
    }
    if (command=="--sss-exit-furnace" && argc==2) {
        EnvironmentLighting white{};
        return loadUniformSky(white) && checkDefaultExit(white) && checkWalkFurnace(white,ExitTest::Diffuse) &&
            checkWalkFurnace(white,ExitTest::DiffuseOnTransmission) ? 0 : 1;
    }
    if (command=="--sss-dwivedi" && argc==2) {
        EnvironmentLighting white{};
        return dwivedi::check() && loadUniformSky(white) && checkWalkFurnace(white) ? 0 : 1;
    }
    if (command=="--sss-dwivedi" && argc==6)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",false,false,false,7) ? 0 : 1;
    const bool seeds=command=="--sss-cap-seeds";
    if ((command=="--sss-cap-long" || command=="--sss-cap-audit" || command=="--sss-cap-check" || seeds) && argc==5)
        return compareSubsurfaceImages(argv[2],64,std::atoi(argv[3]),true,false,false,
            std::strtoul(argv[4],nullptr,10),false,false,false,"dragon",true,false,false,3,true,
            command=="--sss-cap-audit" || seeds,command=="--sss-cap-check",seeds) ? 0 : 1;
    if (command=="--sss-cap-flights" && argc==7 && (std::atoi(argv[6])==256 || std::atoi(argv[6])==128))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",true,false,false,
            std::atoi(argv[6])==256 ? 4 : 5) ? 0 : 1;
    if (command=="--sss-cap-rays" && argc==6)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,false,
            std::strtoul(argv[5],nullptr,10),false,false,false,"dragon",true,false,false,3,
            false,false,false,false,true) ? 0 : 1;
    if (command=="--sss-cap" && argc==7) {
        const int profile=std::atoi(argv[3]);
        return profile>=0 && profile<4 && compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),
            true,false,false,std::strtoul(argv[6],nullptr,10),false,false,false,"dragon",true,false,false,profile) ? 0 : 1;
    }
    if (command=="--sss-orders" && argc==7)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),true,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],true,false,true) ? 0 : 1;
    if (command=="--sss-boundary" && argc==7)
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),true,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],false,true) ? 0 : 1;
    if (command=="--sss-crop" && argc==9) {
        const int variant=std::atoi(argv[5]), samples=std::atoi(argv[6]);
        if (variant<0 || (variant>3 && variant!=5 && variant!=7) || samples<16 || samples%16) return 1;
        return compareSubsurfaceImages(argv[2],900,std::atoi(argv[7]),true,false,false,
            std::strtoul(argv[8],nullptr,10),false,false,false,argv[3],variant==2 || variant==3,
            false,false,-1,false,false,false,false,false,std::atoi(argv[4]),variant,samples) ? 0 : 1;
    }
    if (command=="--sss-rgb-integral" && argc==2) return integral::checkSharedAlbedos() ? 0 : 1;
    if (command=="--sss-distance" && argc==2) return integral::checkDistances() ? 0 : 1;
    if (command=="--sss-light-rate-long" && argc==2)
        return integral::checkSharedRates() ? 0 : 1;
    if ((command=="--sss-rgb-snee" && argc==7) || (command=="--sss-rgb" && (argc==7 || (argc==8 && std::string(argv[7])=="sky-only"))))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[4]),std::atoi(argv[5]),argc==7,false,false,
                                       std::strtoul(argv[6],nullptr,10),false,false,false,argv[3],command=="--sss-rgb-snee") ? 0 : 1;
    if (argc==6 && command=="--sss-deep-pilot")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,true,
                                       std::strtoul(argv[5],nullptr,10),false,true,true) ? 0 : 1;
    if ((argc==5 || argc==6) && (command=="--sss-snee" || command=="--sss-rates" || command=="--sss-pilot"))
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,false,true,
                                       argc==6 ? std::strtoul(argv[5],nullptr,10) : 0,
                                       command=="--sss-rates",command=="--sss-pilot") ? 0 : 1;
    if (argc==5 && command=="--sss-exit")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),true,true) ? 0 : 1;
    if ((argc==5 || (argc==6 && std::string(argv[5])=="sky-only")) && command=="--sss-images")
        return compareSubsurfaceImages(argv[2],std::atoi(argv[3]),std::atoi(argv[4]),argc==5) ? 0 : 1;
    EnvironmentLighting env{};
    if (!loadUniformSky(env)) return 2;
    if (command=="--sss-regression" && argc==2)
        return checkSubsurfaceRegression(env) ? 0 : 1;
    if (command=="--sss-light-rate") {
        if (!lightRate::check(env.sky)) return 1;
        for (unsigned seed : {45820u, 55820u}) {
            printf("SNEE multiplier 1/3, seed %u\n",seed);
            if (!integral::checkShared(1.f/3,seed)) return 1;
        }
        return 0;
    }
    if (command=="--sss-half-space" && argc==2) return checkSubsurfaceHalfSpace(env) ? 0 : 1;
    if (command=="--sss-profile" && argc==2) return profile::measure(env) ? 0 : 1;
    if (command=="--sss-slab" && argc==2) return slabProfile::measure(env) ? 0 : 1;
    if (command=="--sss-slab-repeat" && argc==2) return slabProfile::measure(env,true) ? 0 : 1;
    if (command=="--sss-channels" && argc==2) return channelTest::check(env) ? 0 : 1;
    if (command=="--sss-rgb-check" && argc==2) return checkRgbWalk(env) ? 0 : 1;
    if (command=="--sss-cap-check" && argc==2) return checkMeshSnee(env,true) ? 0 : 1;
    if (command=="--sss-mesh" && argc==2) return checkMeshSnee(env) ? 0 : 1;
    if (argc==2 && command=="--sss-roulette") return lut::compareRoulette(env) ? 0 : 1;
    if (argc==2 && command=="--sss-high") return lut::high::compareHigh(env) ? 0 : 1;
    if (argc==2 && command=="--sss-lut") {
        for (unsigned offset : {0u,1000000u,2000000u}) {
            std::printf("Seed offset %u\n",offset);
            if (!lut::compare(env,offset,false)) return 1;
        }
        std::puts("Finite cube");
        return lut::compare(env,0,true) ? 0 : 1;
    }
    std::fprintf(stderr, "Unknown test or invalid arguments for %s\n", argv[1]);
    return 2;
}
