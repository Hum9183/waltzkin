// Conditional first collision after transmission, independent of light visibility.
struct FlightMoments : Query::Observer {
    double mean=0,second=0,m;
    std::vector<Coverage::Trial> trials;
    FlightMoments(Query q,double step):m(q.m) {
        trials.emplace_back(q,128,16);
        trials.emplace_back(q,384,64);
        trials.emplace_back(q,384,64);
        trials.back().guide.redistribute(q,true);
        q.observer=this;
        for (unsigned i=0;i<q.verts.size()/3;++i) {
            const auto t=q.tri(i);
            if (len(sub(t.a,q.x))<=14*m+len(sub(t.a,t.b))+len(sub(t.a,t.c))) q.reference(i,step);
        }
    }
    void record(unsigned id,V d,double dist,double first,double sq,double) override {
        mean+=first;
        second+=sq;
        for (auto& t:trials) {
            const double w=t.guide.weight(id,d,dist/m);
            t.forward+=first*w;
            t.mixed+=sq*w;
            if (w==1) t.tail+=sq;
        }
    }
    double variance(int mode) const {
        if (!mode) return second-mean*mean;
        const auto& t=trials[mode-1];
        return t.mixed-t.forward*t.forward-(mean-t.forward)*(mean-t.forward);
    }
};

bool randomFlights(Query q) {
    const auto& box=q.obj.mesh->hierarchy().front();
    for (Seed initial:{71237u,893117u,513469u,247793u,975233u,367147u,621713u,159877u}) {
        Seed rng=initial;
        int accepted=0,hits=0,entered=0,invalid=0;
        for (unsigned draw=1;draw<=100000;++draw) {
            const V start{box.low.x+random01(rng)*(box.high.x-box.low.x),
                          box.low.y+random01(rng)*(box.high.y-box.low.y),9};
            V n;
            float t=100;
            if (!q.obj.mesh->intersect(start,{0,0,-1},t,n)) continue;
            ++hits;
            const auto scatter=sampleDielectricBoundary(n,{0,0,1},float(q.alpha),1.3f,rng);
            if (!scatter || !scatter->transmitted) continue;
            ++entered;
            const V origin=advance(advance(start,{0,0,-1},t),n,-q.obj.radius*1.e-6f);
            float exit=100;
            if (!q.obj.mesh->intersect(origin,scatter->direction,exit,n)) { ++invalid; continue; }
            const float distance=float(-q.m*std::log(uniformOpen(rng)));
            if (distance>=exit) continue;
            q.x=advance(origin,scatter->direction,distance);
            // Cross-check parity with a direction unrelated to entry and lighting.
            V p=q.x;
            const V dir=unitVector({.31f,.57f,.89f});
            unsigned crossings=0;
            for (;crossings<256;++crossings) {
                float length=100;
                if (!q.obj.mesh->intersect(p,dir,length,n)) break;
                p=advance(p,dir,length+.00001f);
            }
            if (crossings%2==0) { ++invalid; continue; }
            ++accepted;
            const FlightMoments coarse(q,.075),fine(q,.0375);
            std::vector<double> times[4];
            Samples samples[4];
            Seed seeds[4];
            for (auto& s:seeds) s=initial+accepted*1103515245u;
            for (int j=0;j<6;++j) for (int k=0;k<4;++k) {
                const int mode=(j+k)%4;
                const int count=mode?128:4096;
                const auto begin=Clock::now();
                for (int i=0;i<count;++i) {
                    auto& s=seeds[mode];
                    if (!mode) samples[mode].add(trace(q,nullptr,s,false));
                    else {
                        const auto& trial=fine.trials[mode-1];
                        Guide guide(q,trial.budget,trial.limit);
                        if (mode==3) guide.redistribute(q,true);
                        const double v=trace(q,&guide,s,false);
                        samples[mode].add(v+trace(q,&guide,s,true));
                    }
                }
                const double us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count()/count;
                if (j) times[mode].push_back(us);
            }
            printf("FLIGHT %u %d %u %.9g %.9g %.9g %.9g %.9g %.9g\n",initial,accepted,draw,
                   q.x.x,q.x.y,q.x.z,distance/q.m,fine.mean,coarse.mean);
            for (int mode=0;mode<4;++mode) {
                auto& timesForMode=times[mode];
                std::sort(timesForMode.begin(),timesForMode.end());
                printf("RISK %u %d %d %.10g %.10g %.10g %.10g %.10g %.10g\n",initial,accepted,mode,
                       fine.variance(mode),coarse.variance(mode),timesForMode[2],samples[mode].mean(),
                       samples[mode].variance(),mode?fine.trials[mode-1].tail:0.);
                if (!std::isfinite(fine.variance(mode)+samples[mode].sq) || fine.variance(mode)<0) return false;
            }
            fflush(stdout);
            if (accepted==64) {
                printf("BATCH %u %u %d %d %d %d\n",initial,draw,hits,entered,invalid,accepted);
                break;
            }
        }
        if (accepted!=64) return false;
    }
    return true;
}
