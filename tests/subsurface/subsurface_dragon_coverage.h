// Partition the missing second moment by actual leaf visits, including
// triangles rejected before ranking. Vary the two budgets independently.
struct Coverage : Query::Observer {
    struct Group {
        unsigned count=0,id=0;
        double flux=0,square=0,largest=0;
    };
    Group group[4]{}; // selected, ranked out, zero score, unvisited
    struct Trial {
        unsigned budget,limit;
        Guide guide;
        std::vector<double> times;
        double forward=0,mixed=0,tail=0;
        Trial(const Query& q,unsigned b,unsigned k):budget(b),limit(k),guide(q,b,k) {}
    };
    std::vector<Trial> trials;
    std::vector<unsigned char> kind;
    double mean=0,m;
    Coverage(Query q,double step,bool peak):
        kind(q.verts.size()/3,3),m(q.m) {
        for (unsigned budget:{128u,256u,384u,512u})
            for (unsigned limit:{16u,32u,64u}) trials.emplace_back(q,budget,limit);
        if (peak) for (auto& trial:trials) trial.guide.redistribute(q,true);
        unsigned visited;
        std::vector<unsigned> order;
        q.search(128,visited,false,&order);
        for (auto i:order) kind[i]=q.score(i)>0?1:2;
        for (auto& p:trials[0].guide.patches) kind[p.id]=0;
        q.observer=this;
        for (unsigned i=0;i<kind.size();++i) {
            const auto t=q.tri(i);
            if (len(sub(t.a,q.x))>14*m+len(sub(t.a,t.b))+len(sub(t.a,t.c))) continue;
            face=0;
            const double first=q.reference(i,step);
            if (face>0) {
                auto& g=group[kind[i]];
                ++g.count;
                g.flux+=first;
                g.square+=face;
                if (face>g.largest) {g.largest=face; g.id=i;}
            }
        }
    }
    double face=0;
    void record(unsigned id,V d,double dist,double first,double sq,double) override {
        mean+=first;
        face+=sq;
        for (auto& t:trials) {
            const double w=t.guide.weight(id,d,dist/m);
            t.forward+=first*w;
            t.mixed+=sq*w;
            if (w==1) t.tail+=sq;
        }
    }
    double variance(const Trial& t) const {
        return t.mixed-t.forward*t.forward-(mean-t.forward)*(mean-t.forward);
    }
};

bool coverage(const Query& q,int point,bool peak) {
    const Coverage coarse(q,.0375,peak);
    Coverage fine(q,.01875,peak);
    const auto& base=fine.trials[0];
    const auto& groups=fine.group;
    if (!(fine.mean>0 && std::abs(groups[1].square+groups[2].square+groups[3].square-base.tail)
              <1.e-10*base.mixed)) return false;
    unsigned visited;
    std::vector<unsigned> order;
    const auto ranks=q.search(128,visited,false);
    const unsigned initial=visited;
    q.search(8192,visited,false,&order);
    for (int j=0;j<4;++j) {
        const auto& g=groups[j];
        const auto start=order.begin();
        const auto it=std::find(start,order.end(),g.id);
        const auto rank=std::find_if(ranks.begin(),ranks.end(),[&](Rank r){return r.id==g.id;});
        printf("GROUP %d %d %u %.10g %.10g %u %.10g %d %d %u\n",point,j,g.count,g.flux,g.square,
            g.id,g.largest,g.count && it!=order.end()?int(it-start)+1:0,
            g.count && rank!=ranks.end()?int(rank-ranks.begin())+1:0,initial);
    }
    const int count=int(fine.trials.size());
    std::vector<Seed> seeds(count,934723u+point);
    std::vector<Samples> samples(count);
    for (int round=0;round<8;++round) for (int k=0;k<count;++k) {
        const int j=(k+5*round)%count;
        auto& t=fine.trials[j];
        const auto begin=Clock::now();
        for (int i=0;i<512;++i) {
            Guide dynamic(q,t.budget,t.limit);
            if (peak) dynamic.redistribute(q,true);
            const double a=trace(q,&dynamic,seeds[j],false);
            samples[j].add(a+trace(q,&dynamic,seeds[j],true));
        }
        const double us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count()/512;
        if (round) t.times.push_back(us);
    }
    for (int j=0;j<count;++j) {
        auto& t=fine.trials[j];
        std::sort(t.times.begin(),t.times.end());
        const double v=fine.variance(t);
        printf("COVER %d %u %u %zu %.10g %.10g %.10g %.10g %.10g %.10g %.10g\n",point,
            t.budget,t.limit,t.guide.patches.size(),fine.mean,v,t.tail,coarse.variance(coarse.trials[j]),
            t.times[3],samples[j].mean(),samples[j].variance());
        if (!(v>0 && std::abs(samples[j].mean()-fine.mean)<8*std::sqrt(v/samples[j].n)+.02*fine.mean)) return false;
    }
    fflush(stdout);
    return true;
}
