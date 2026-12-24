// Single green first-flight direct term per camera sample. No conditioning
// on transmission, collision, illumination, or successful connections.
struct PixelFlight {
    Query q;
    const std::vector<Sphere>& scene;
    Camera camera;
    int x,y;

    bool enter(Seed& seed) {
        const float dx=random01(seed),dy=random01(seed);
        const V ray=primaryRay(x,y,renderSize,camera,dx,dy);
        V n,p,shading;
        if (!intersectScene(scene,camera.eye(),ray,n,p,nullptr,&shading)) return false;
        const auto scatter=sampleDielectricBoundary(n,sub({},ray),float(q.alpha),1.3f,seed);
        if (!scatter || !scatter->transmitted) return false;
        const auto origin=advance(p,n,-q.obj.radius*1.e-6f);
        const float distance=float(-q.m*std::log(uniformOpen(seed)));
        float limit=distance;
        if (q.obj.mesh->intersect(origin,scatter->direction,limit,n)) return false;
        q.x=advance(origin,scatter->direction,distance);
        return true;
    }
    double capValue(double width,Seed& seed,double narrow=0) const {
        const double v=trace(q,nullptr,seed,false,width,false,narrow);
        return width<0?v:v+trace(q,nullptr,seed,false,width,true,narrow);
    }
    double exitValue(int mode,Seed& seed,bool compareCaps) const {
        if (compareCaps && mode>=3) {
            const double width=mode==3?0:q.alpha;
            return capValue(width,seed);
        }
        if (compareCaps && mode==2) {
            Guide local(q,384,64);
            local.redistribute(q,true);
            const double a=trace(q,&local,seed,false,q.alpha);
            const double b=trace(q,&local,seed,true,q.alpha);
            return a+b+trace(q,&local,seed,false,q.alpha,true);
        }
        if (compareCaps && mode==1) mode=2;
        if (!mode) return trace(q,nullptr,seed,false);
        Guide g(q,mode==1?128:384,mode==1?16:64);
        if (mode==2) g.redistribute(q,true);
        const double a=trace(q,&g,seed,false);
        return a+trace(q,&g,seed,true);
    }
};

std::vector<int> panelIndices(const std::vector<Sphere>& scene,const Camera& camera,Seed pick,
                              const std::vector<int>& exclude={}) {
    std::vector<int> pixels;
    for (int i=0;i<100000 && pixels.size()<64;++i) {
        const int index=int(uniformOpen(pick)*810000);
        if (std::find(pixels.begin(),pixels.end(),index)!=pixels.end()) continue;
        if (std::find(exclude.begin(),exclude.end(),index)!=exclude.end()) continue;
        V n,p;
        const V ray=primaryRay(index%900,index/900,renderSize,camera,.5f,.5f);
        if (intersectScene(scene,camera.eye(),ray,n,p)) pixels.push_back(index);
    }
    return pixels;
}

bool pixelFlights(Query q,const std::vector<Sphere>& scene,Seed pick,bool compareCaps=false) {
    const int modes=compareCaps?5:3;
    renderSize={900,900};
    const auto camera=currentCamera();
    printf("PANEL %u\n",pick);
    const auto pixels=panelIndices(scene,camera,pick);
    if (pixels.size()!=64) return false;
    for (int index:pixels) {
        PixelFlight pixel{q,scene,camera,index%900,index/900};
        Seed root=unsigned(index)^0xa37f42cbu;
        // Use independent blocks and common random prefixes across methods.
        // A separate fixed-count series checks means without timed stopping.
        for (int block=-2;block<32;++block) {
            const Seed entry=randomBits(root),exitSeed=randomBits(root);
            for (int k=0;k<modes;++k) {
                const int mode=(k+block+modes)%modes;
                Seed a=entry,b=exitSeed;
                Samples values;
                int hits=0;
                const auto begin=Clock::now();
                const auto end=begin+std::chrono::milliseconds(8);
                do {
                    const int batch=mode?1:8;
                    for (int i=0;i<batch;++i) {
                        const bool reached=pixel.enter(a);
                        hits+=int(reached);
                        values.add(reached?pixel.exitValue(mode,b,compareCaps):0.);
                    }
                } while (block<0 ? values.n<(block==-2?32:1024) : Clock::now()<end);
                const double us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
                if (values.n<2 || !std::isfinite(values.sq)) return false;
                if (block!=-2)
                    printf("PIXEL %d %d %d %d %d %d %.9g %.12g %.12g\n",
                        pixel.x,pixel.y,block,mode,values.n,hits,us,values.mean(),values.variance());
            }
        }
        fflush(stdout);
    }
    return true;
}

// Check the sum of techniques against a separate area integral. Keep the
// point and guide fixed here only; timed camera blocks rebuild both.
bool checkCapMean(const Query& q,const Guide& g) {
    const Integral reference(q,g,.01875);
    for (int mode:{2,3,4}) {
        const auto local=mode==2?&g:nullptr;
        const double width=mode==3?0:q.alpha;
        Seed seed=517291u;
        Samples samples;
        for (int i=0;i<131072;++i) {
            double value=trace(q,local,seed,false,width);
            if (local) value+=trace(q,local,seed,true,width);
            value+=trace(q,local,seed,false,width,true);
            samples.add(value);
        }
        const double se=std::sqrt(samples.variance()/samples.n);
        printf("CHECK_CAP %d %.10g %.10g %.10g\n",mode,reference.mean,samples.mean(),se);
        if (!(std::abs(reference.mean-samples.mean())<=6*se+.005*reference.mean)) return false;
    }
    return true;
}

// Replay the anomalous prefix from panel B independently of CPU speed.
bool replayPixel(Query q,const std::vector<Sphere>& scene) {
    renderSize={900,900};
    PixelFlight pixel{q,scene,currentCamera(),521,732};
    Seed root=unsigned(pixel.y*900+pixel.x)^0xa37f42cbu;
    Seed a=0,b=0;
    for (int block=-2;block<=3;++block) {
        a=randomBits(root);
        b=randomBits(root);
    }
    Samples s;
    for (int i=0;i<37;++i) {
        if (!pixel.enter(a)) { s.add(0); continue; }
        auto& flight=pixel.q;
        Guide g(flight,384,64);
        g.redistribute(flight,true);
        Seed replay=b;
        const double f=trace(flight,&g,b,false);
        const double r=trace(flight,&g,b,true);
        s.add(f+r);
        if (f+r<1) continue;
        const double z=2*uniformOpen(replay)-1,h=std::sqrt(1-z*z);
        const double phi=2*integral::circlePi*uniformOpen(replay);
        const V d{float(h*std::cos(phi)),float(h*std::sin(phi)),float(z)};
        V n;
        float t=100;
        unsigned id=0,visited;
        if (!flight.obj.mesh->intersect(flight.x,d,t,n,nullptr,nullptr,&id)) return false;
        std::vector<unsigned> order;
        const auto ranks=flight.search(384,visited,false,&order);
        const auto it=std::find(order.begin(),order.end(),id);
        const auto rank=std::find_if(ranks.begin(),ranks.end(),[&](Rank v){return v.id==id;});
        unsigned full;
        std::vector<unsigned> extended;
        flight.search(unsigned(q.verts.size()/3),full,false,&extended);
        const auto loc=std::find(extended.begin(),extended.end(),id);
        if (!checkCapMean(flight,g)) return false;
        for (double width:{0.,q.alpha}) {
            const double w=capWeight(flight,&g,id,d,t/flight.m,width);
            printf("CAP %.6g %.9g %.9g %.9g\n",width,LightCap::pdf(dot(d,q.l),width),w,f*w);
        }
        printf("DISTANCE %u %zu %.9g %.9g %.9g %.9g\n",id,size_t(loc-extended.begin()+1),t,t/q.m,
               dot(d,q.l),dot(flight.normal(id),q.l));
        printf("REPLAY %d %.12g %.12g %u %.9g %u %d %d\n",i,f,r,id,g.weight(id,d,t/flight.m),visited,
            it==order.end()?0:int(it-order.begin())+1,rank==ranks.end()?0:int(rank-ranks.begin())+1);
    }
    printf("PREFIX %.12g %.12g\n",s.mean(),s.variance());
    return std::isfinite(s.sq);
}

// Same unseen pixels and entrance streams for every lighting condition.
// Keep the physical interface roughness independent of proposal width.
bool capSweep(Query q,const std::vector<Sphere>& scene,bool sharp) {
    renderSize={900,900};
    const auto camera=currentCamera();
    std::vector<int> exclude;
    for (Seed seed:{632741u,918853u}) {
        const auto old=panelIndices(scene,camera,seed);
        exclude.insert(exclude.end(),old.begin(),old.end());
    }
    const auto pixels=panelIndices(scene,camera,384091u,exclude);
    if (pixels.size()!=64) return false;
    const V lights[]={q.l,{q.l.z,q.l.y,-q.l.x},{-q.l.x,q.l.y,-q.l.z}};
    // Independent fixed-count replication. Do not use parallel timings for efficiency.
    if (sharp) {
        std::vector<std::thread> workers;
        constexpr unsigned count=12;
        for (unsigned k=0;k<count;++k) workers.emplace_back([&,k] {
            for (size_t job=k;job<3*pixels.size();job+=count) {
                const int index=pixels[job%pixels.size()],light=int(job/pixels.size());
                PixelFlight pixel{q,scene,camera,index%900,index/900};
                pixel.q.l=lights[light];
                pixel.q.alpha=.1*.1;
                const double widths[]={-1.,0.,pixel.q.alpha,.25};
                Seed a=unsigned(index)^0xf2aac881u,b=unsigned(index)^0x39e2ec1bu;
                for (int block=0;block<16;++block) {
                    Samples values[4];
                    for (int i=0;i<4096;++i) {
                        const bool hit=pixel.enter(a);
                        const Seed seed=randomBits(b);
                        for (int mode=0;mode<4;++mode) {
                            Seed rng=seed;
                            values[mode].add(hit?pixel.capValue(widths[mode],rng):0.);
                        }
                    }
                    for (int mode=0;mode<4;++mode)
                        printf("SHARP %d %d %d %d %.12g %.12g\n",light,index,block,mode,
                               values[mode].mean(),values[mode].variance());
                }
            }
        });
        for (auto& worker:workers) worker.join();
        return true;
    }
    for (double rough:{.1,.5,.9}) for (int light=0;light<3;++light) {
        q.alpha=rough*rough;
        q.l=lights[light];
        const double width[]={-1.,0.,q.alpha,.25};
        for (int index:pixels) {
            PixelFlight pixel{q,scene,camera,index%900,index/900};
            Seed root=unsigned(index)^0x73124babu;
            for (int block=-1;block<16;++block) {
                const Seed entry=randomBits(root),exitSeed=randomBits(root);
                for (int k=0;k<4;++k) {
                    const int mode=(k+block+4)%4;
                    Seed a=entry,b=exitSeed;
                    Samples values;
                    const auto begin=Clock::now();
                    const auto end=begin+std::chrono::milliseconds(3);
                    do {
                        if (!pixel.enter(a)) {values.add(0); continue;}
                        values.add(pixel.capValue(width[mode],b));
                    } while (block<0 ? values.n<256 : Clock::now()<end);
                    const double us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
                    if (!std::isfinite(values.sq) || values.n<2) return false;
                    printf("SWEEP %.1f %d %d %d %d %d %.9g %.12g %.12g\n",rough,light,index,block,mode,
                           values.n,us,values.mean(),values.variance());
                }
            }
        }
        fflush(stdout);
    }
    return true;
}

// Conditional moments given the first collision. Integrate the two MIS
// techniques over area, including both visibility tests and Smith height.
constexpr double fractions[]={0.,.01,.05,.1,.25,.5,.75,1.};
struct SharpMoments : Query::Observer {
    const Query& q;
    unsigned target;
    double mean=0,second=0,face=0,faceSecond=0;
    double forward[3+std::size(fractions)]{},mixed[3+std::size(fractions)]{};
    bool mixture;
    SharpMoments(const Query& flight,unsigned id,double step,bool mix=false):q(flight),target(id),mixture(mix) {
        Query ref=q;
        ref.observer=this;
        for (unsigned i=0;i<q.verts.size()/3;++i) {
            const auto t=q.tri(i);
            if (len(sub(t.a,q.x))<=14*q.m+len(sub(t.a,t.b))+len(sub(t.a,t.c)) || i==target)
                ref.reference(i,step);
        }
    }
    void record(unsigned id,V d,double dist,double first,double sq,double) override {
        mean+=first;
        second+=sq;
        if (target==id) {face+=first; faceSecond+=sq;}
        const double widths[]={0.,q.alpha,.25};
        for (size_t i=0;i<(mixture?std::size(forward):3);++i) {
            const double w=capWeight(q,nullptr,id,d,dist/q.m,i<3?widths[i]:.25,i<3?0:fractions[i-3]);
            forward[i]+=first*w;
            mixed[i]+=sq*w;
        }
    }
    double variance(size_t i) const {
        const double a=forward[i],b=mean-a;
        return mixed[i]-a*a-b*b;
    }
};

// Largest ordinary-flight variance per light in the fixed 65536-sample run.
bool sharpOutliers(Query q,const std::vector<Sphere>& scene,bool mixture=false) {
    renderSize={900,900};
    const V lights[]={q.l,{q.l.z,q.l.y,-q.l.x},{-q.l.x,q.l.y,-q.l.z}};
    const int indices[]={386307,477287,301787};
    for (int j=0;j<3;++j) {
        q.l=lights[j];
        const int index=indices[j];
        PixelFlight pixel{q,scene,currentCamera(),index%900,index/900};
        Seed a=unsigned(index)^0xf2aac881u,b=unsigned(index)^0x39e2ec1bu,best=0;
        int sample=-1;
        double peak=0;
        Samples raw;
        for (int i=0;i<65536;++i) {
            const bool hit=pixel.enter(a);
            Seed rng=randomBits(b);
            const Seed initial=rng;
            const double v=hit?pixel.capValue(-1,rng):0.;
            raw.add(v);
            if (v>peak) {sample=i;peak=v;best=initial;q.x=pixel.q.x;}
        }
        if (sample<0) return false;
        const double z=2*uniformOpen(best)-1,r=std::sqrt(1-z*z),phi=2*integral::circlePi*uniformOpen(best);
        const V d{float(r*std::cos(phi)),float(r*std::sin(phi)),float(z)};
        V n;
        float t=100;
        unsigned id;
        if (!q.obj.mesh->intersect(q.x,d,t,n,nullptr,nullptr,&id)) return false;
        printf("PEAK %d %d %d %d %.10g %.10g %.10g %u %.9g %.9g %.9g\n",j,pixel.x,pixel.y,sample,
               raw.variance(),peak,peak*peak/raw.sq,id,t/q.m,dot(d,q.l),dot(q.normal(id),q.l));
        fflush(stdout);
        // Evaluate the area integrand at this exact direction with unit
        // flight mass, i.e. remove phase, survival and area-to-angle factors.
        // This averages over height instead of sampling the replayed height.
        const V delta=advance({},d,t);
        const V normal=q.normal(id);
        const double area=t*double(t)/(plane::phase*std::exp(-t/q.m)*dot(normal,d));
        const double avg=q.integrate(id,{delta,delta,delta},normal,d,1.,1.,0,area);
        printf("RESPONSE %d %.10g %.10g\n",j,avg,peak/avg);
        if (!(avg>0 && std::abs(peak/avg-1)<.01)) return false;
        double reference=0,previous=0;
        for (double step:{.15,.075,.0375,.01875}) {
            const SharpMoments s(q,id,step,mixture);
            if (mixture && step==.01875) {
                if (s.variance(3)!=s.variance(2) || std::abs(s.variance(std::size(s.forward)-1)-s.variance(1))>1.e-8) return false;
                for (size_t i=0;i<std::size(fractions);++i)
                    printf("MOMENT %d %.2f %.10g\n",j,fractions[i],s.variance(3+i));
            }
            printf("AREA %d %.5g %.10g %.10g %.10g %.10g %.10g %.10g %.10g\n",j,step,s.mean,
                   s.face,s.faceSecond/s.second,s.second-s.mean*s.mean,s.variance(0),s.variance(1),s.variance(2));
            if (!(s.face>0 && s.second>0 && s.variance(2)>0)) return false;
            previous=reference;
            reference=s.mean;
            fflush(stdout);
        }
        if (!(std::abs(previous-reference)<.005*reference)) return false;
        pixel.q.x=q.x;
        Samples blocks;
        for (int k=0;k<32;++k) {
            Seed rng=31825371u+unsigned(j*32+k);
            Samples run;
            for (int i=0;i<32768;++i) run.add(pixel.capValue(.25,rng,mixture ? .05 : 0));
            blocks.add(run.mean());
        }
        const double se=std::sqrt(blocks.variance()/blocks.n);
        printf("FIXED %d %.10g %.10g %.10g\n",j,reference,blocks.mean(),se);
        if (!(std::abs(reference-blocks.mean())<=6*se+.005*reference)) return false;
        fflush(stdout);
    }
    return true;
}

// Measure serial cost separately from parallel fixed-sample variance.
bool capMixture(Query q,const std::vector<Sphere>& scene) {
    if (!sharpOutliers(q,scene,true)) return false;
    const auto camera=currentCamera();
    std::vector<int> used;
    for (Seed seed:{632741u,918853u,384091u,742881u}) {
        const auto panel=panelIndices(scene,camera,seed,used);
        if (panel.size()!=64) return false;
        used.insert(used.end(),panel.begin(),panel.end());
    }
    const V lights[]={q.l,{q.l.z,q.l.y,-q.l.x},{-q.l.x,q.l.y,-q.l.z}};
    const double ratios[]={0.,.01,.05,.25};
    const auto measure=[&](int job,bool timed) {
        const int index=used[192+job%64],light=job/64;
        PixelFlight pixel{q,scene,camera,index%900,index/900};
        pixel.q.l=lights[light];
        Seed root=unsigned(index)^(timed?0x51271ad1u:0xc931763du);
        for (int block=0;block<(timed?4:16);++block) {
            const Seed entry=randomBits(root),exitSeed=randomBits(root);
            for (int k=0;k<4;++k) {
                const int mode=(k+block+job)%4;
                Seed a=entry,b=exitSeed;
                Samples s;
                const auto start=Clock::now();
                for (int i=0;i<(timed?256:2048);++i) {
                    Seed rng=randomBits(b);
                    double value=0;
                    if (pixel.enter(a)) {
                        // Align proposal variates in the fixed runs only.
                        if (!timed && !mode) {
                            value=trace(pixel.q,nullptr,rng,false,.25);
                            uniformOpen(rng);
                            value+=trace(pixel.q,nullptr,rng,false,.25,true);
                        } else value=pixel.capValue(.25,rng,ratios[mode]);
                    }
                    s.add(value);
                }
                const double us=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
                printf("%s %d %d %d %.2f %.9g %.12g %.12g\n",timed?"COST":"MIX",light,index,block,
                       ratios[mode],us/s.n,s.mean(),s.variance());
            }
        }
    };
    for (int i=0;i<192;++i) measure(i,true);
    std::vector<std::thread> workers;
    for (int k=0;k<12;++k) workers.emplace_back([&,k] {
        for (int i=k;i<192;i+=12) measure(i,false);
    });
    for (auto& worker:workers) worker.join();
    return true;
}
