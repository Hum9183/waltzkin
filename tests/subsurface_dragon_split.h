// Fixed candidate set. Change one factor of the proposal at a time.
// Reference probabilities are diagnostics only, computed by quadrature.
struct Split : Query::Observer {
    struct Estimate {
        double forward=0,second=0;
        double variance(double total) const {
            return second-forward*forward-(total-forward)*(total-forward);
        }
    };
    const Guide& guide;
    double m,total=0,selected=0;
    double flux[16]{},moment[16]{};
    Estimate result[5]{};
    bool measuring=false;

    void record(unsigned id,V d,double dist,double first,double sq,double flightMass) override {
        const auto& faces=guide.patches;
        size_t j=0;
        while (j<faces.size() && faces[j].id!=id) ++j;
        if (!measuring) {
            total+=first;
            if (j<faces.size()) { selected+=first; flux[j]+=first; }
            return;
        }
        double odds[5]{};
        if (j<faces.size()) {
            const auto& p=faces[j];
            // Conditional PDFs divided by the ordinary arrival density.
            const double ggx=p.pdf(d)/p.prob/(plane::phase*std::exp(-dist/m));
            const double oracle=first/flightMass/flux[j];
            const double share=flux[j]/selected;
            odds[0]=p.prob*ggx;
            odds[1]=share*ggx;
            odds[2]=p.prob*oracle;
            odds[3]=share*oracle;
            odds[4]=replacement[j]*ggx;
            moment[j]+=sq/(1+odds[0]);
        }
        for (int k=0;k<5;++k) {
            result[k].forward+=first/(1+odds[k]);
            result[k].second+=sq/(1+odds[k]);
        }
    }
    double replacement[16]{};
    Split(Query q,const Guide& g,double step):guide(g),m(q.m) {
        double sum=0;
        for (size_t j=0;j<g.patches.size();++j) {
            const auto& p=g.patches[j];
            const auto t=q.tri(p.id);
            const auto center=advance(t.a,sub(mid(t.b,t.c),t.a),2.f/3);
            sum+=replacement[j]=p.mass*p.c*std::exp(-len(sub(center,q.x))/m);
        }
        for (auto& r:replacement) r/=sum;
        q.observer=this;
        for (int pass=0;pass<2;++pass) {
            measuring=pass==1;
            for (unsigned i=0;i<q.verts.size()/3;++i) {
                const auto t=q.tri(i);
                if (len(sub(t.a,q.x))<=14*m+len(sub(t.a,t.b))+len(sub(t.a,t.c))) q.reference(i,step);
            }
        }
    }
};

bool diagnose(const Query& q) {
    const Guide g(q);
    if (g.patches.size()!=16) return false;
    // Compare edge tests at the smooth peak in the two coordinate maps.
    for (const auto& p:g.patches) {
        const auto t=q.tri(p.id);
        const auto slope=[&](V pos) {
            const V h=advance(unitVector(sub(pos,q.x)),q.l,-float(eta));
            return Point{dot(h,p.u),dot(h,p.v),q.alpha*std::max(1.e-7,double(dot(h,p.n)))};
        };
        const auto a=slope(t.a),b=slope(t.b),c=slope(t.c);
        const Point zero{0,0,1};
        const auto x=Patch::side(a,b,zero),y=Patch::side(b,c,zero),z=Patch::side(c,a,zero);
        const bool inside=std::min({x,y,z})>=0 || std::max({x,y,z})<=0;
        printf("PEAK %u %d %d %.10g\n",p.id,int(inside),int(p.contains(zero)),
               std::abs(slopeTest::edge(a,b)+slopeTest::edge(b,c)+slopeTest::edge(c,a))/(2*integral::circlePi));
    }
    const Split ref(q,g,.01875);
    if (!(ref.selected>0)) return false;
    for (int k:{1,4}) {
        Guide test=g;
        for (size_t j=0;j<test.patches.size();++j)
            test.patches[j].prob=k==1 ? ref.flux[j]/ref.selected : ref.replacement[j];
        for (Seed seed:{356822u,934764u}) {
            Samples samples;
            for (int i=0;i<131072;++i) {
                const double a=trace(q,&test,seed,false);
                samples.add(a+trace(q,&test,seed,true));
            }
            printf("MC %d %.10g %.10g\n",k,samples.mean(),samples.variance());
            if (!(std::abs(samples.mean()-ref.total)<.005*ref.total)) return false;
        }
    }
    for (double step:{.0375,.01875,.009375}) {
        const Split s(q,g,step);
        printf("SPLIT %.8g %.10g %.10g",step,s.total,s.selected);
        for (const auto& r:s.result) printf(" %.10g",r.variance(s.total));
        printf("\n");
        for (size_t j=0;j<g.patches.size();++j) {
            const auto& p=g.patches[j];
            printf("FACE %u %.10g %.10g %.10g %.10g %.10g %.10g\n",
                   p.id,p.prob,s.flux[j]/s.selected,s.moment[j],s.replacement[j],p.mass,p.c);
        }
        fflush(stdout);
        if (!(s.selected>0 && s.total>=s.selected)) return false;
        for (const auto& r:s.result) if (!(r.variance(s.total)>=0)) return false;
    }
    return true;
}
