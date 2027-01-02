// Included inside dragonSearch. One ordinary flight and one independent
// connection, with densities in solid angle at the volume point.
using Seed=std::uint32_t;
double uniformOpen(Seed& s) { return (double(randomBits(s))+.5)/4294967296.; }
struct Frame {
    V n,u,v;
    double c,s;
    Frame(V normal,V l):n(normal),c(dot(n,l)) {
        v=cross(n,l);
        s=len(v);
        v=s>1.e-7 ? unitVector(v) : unitVector(cross(n,std::abs(n.x)<.9f?V{1,0,0}:V{0,1,0}));
        u=cross(v,n);
    }
};

struct Patch : Frame {
    unsigned id;
    double prob,A,B,offset,det,mass,bound;
    Point a,b,g;
    bool flat,global;
    static double density(Point p) {
        const double h=1+p.x*p.x+p.y*p.y;
        return 1/(integral::circlePi*h*h);
    }
    static double side(Point p,Point q,Point r) {
        return (q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x);
    }
    bool contains(Point p) const {
        return side(a,b,p)*det>=0 && side(b,g,p)*det>=0 && side(g,a,p)*det>=0;
    }
    static double edgeMax(Point p,Point q) {
        const double x=q.x-p.x,y=q.y-p.y;
        const double t=std::clamp(-(p.x*x+p.y*y)/(x*x+y*y),0.,1.);
        return density({p.x+t*x,p.y+t*y,1});
    }
    Point map(V d) const {
        const double z=dot(n,d);
        return {A*(dot(u,d)/z-offset),B*dot(v,d)/z,1};
    }
    Patch(const Query& q,Rank r):Frame(q.normal(r.id),q.l),id(r.id),prob(r.score) {
        const double z=std::sqrt(1-eta*eta*s*s);
        offset=eta*s/z;
        B=z/(q.alpha*(z-eta*c));
        A=B*z*z;
        const auto t=q.tri(id);
        a=map(sub(t.a,q.x)); b=map(sub(t.b,q.x)); g=map(sub(t.c,q.x));
        det=side(a,b,g);
        mass=std::abs(slopeTest::edge(a,b)+slopeTest::edge(b,g)+slopeTest::edge(g,a))/(2*integral::circlePi);
        bound=contains({0,0,1}) ? density({0,0,1}) : std::max({edgeMax(a,b),edgeMax(b,g),edgeMax(g,a)});
        const double envelope=.5*std::abs(det)*bound;
        global=envelope>1;
        // Choose before drawing, so there is no retry-dependent mixture.
        flat=!(mass>1.e-12 && 32*mass>=std::min(1.,envelope));
    }
    double pdf(V d) const {
        const double z=dot(n,d);
        return prob*A*B/(z*z*z)*(flat ? 2/std::abs(det) : density(map(d))/mass);
    }
    V draw(Seed& rng) const {
        for (;;) {
            Point p;
            if (global && !flat) {
                const double t=uniformOpen(rng),r=std::sqrt(t/(1-t)),phi=2*integral::circlePi*uniformOpen(rng);
                p={r*std::cos(phi),r*std::sin(phi),1};
                if (!contains(p)) continue;
            } else {
                double i=uniformOpen(rng),j=uniformOpen(rng);
                if (i+j>1) {i=1-i; j=1-j;}
                p={a.x+i*(b.x-a.x)+j*(g.x-a.x),a.y+i*(b.y-a.y)+j*(g.y-a.y),1};
                if (!flat && uniformOpen(rng)*bound>density(p)) continue;
            }
            return unitVector(advance(advance(n,u,float(p.x/A+offset)),v,float(p.y/B)));
        }
    }
};

struct Guide {
    std::vector<Patch> patches;
    double originalSum=0;
    explicit Guide(const Query& q,unsigned budget=128,size_t limit=16) {
        if (limit==0 || limit>64) throw std::invalid_argument("Expected 1 to 64 faces");
        unsigned visited;
        const auto ranks=q.search(budget,visited,false);
        double total=0;
        patches.reserve(limit);
        for (auto r:ranks) {
            Patch p(q,r);
            if (!(std::abs(p.det)>0 && std::isfinite(p.det))) continue;
            patches.push_back(p);
            total+=r.score;
            if (patches.size()==limit) break;
        }
        originalSum=total;
        for (auto& p:patches) p.prob/=total;
    }
    // Keep the original ranking and support. Only redistribute probability.
    void redistribute(const Query& q,bool onlyMismatch=false,int point=0) {
        bool changed=false;
        double total=0;
        double weights[64]{};
        size_t i=0;
        for (const auto& p:patches) {
            if (onlyMismatch) {
                const bool old=q.slopes(p.id).containsPeak(),inside=p.contains({0,0,1});
                if (old==inside) {
                    weights[i]=p.prob*originalSum;
                    total+=weights[i++];
                    continue;
                }
                if (point) printf("CHANGE %d %.2f %u %d %d %.9g\n",point,std::sqrt(q.alpha),p.id,int(old),int(inside),p.prob);
            }
            changed=true;
            const auto t=q.tri(p.id);
            const auto center=advance(t.a,sub(mid(t.b,t.c),t.a),2.f/3);
            weights[i]=p.mass*p.c*std::exp(-len(sub(center,q.x))/q.m);
            total+=weights[i++];
        }
        if (!changed || !(total>0 && std::isfinite(total))) return;
        for (size_t j=0;j<i;++j) patches[j].prob=weights[j]/total;
    }
    double pdf(unsigned id,V d) const {
        for (const auto& p:patches) if (p.id==id) return p.pdf(d);
        return 0;
    }
    double weight(unsigned id,V d,double optical) const {
        const double density=pdf(id,d);
        if (!density) return 1;
        const double f=plane::phase*std::exp(-optical);
        return f/(f+density);
    }
    unsigned select(Seed& rng) const {
        double t=uniformOpen(rng);
        unsigned i=0;
        while (i+1<patches.size() && t>=patches[i].prob) t-=patches[i++].prob;
        return i;
    }
};

// All first-facet contributions require dot(d,L)>eta. Sample this cap
// directly, without a distance cutoff. The focused variant truncates a
// projected GGX distribution about L, not about a guessed surface normal.
struct LightCap {
    static double mass(double alpha) {
        const double r2=1/(eta*eta)-1;
        return r2/(r2+alpha*alpha);
    }
    static double pdf(double c,double alpha) {
        if (c<=eta) return 0;
        if (!alpha) return 1/(2*integral::circlePi*(1-eta));
        const double a2=alpha*alpha,den=1+(a2-1)*c*c;
        return a2*c/(integral::circlePi*den*den*mass(alpha));
    }
    static V draw(V l,double alpha,Seed& rng) {
        const double u=uniformOpen(rng),t=u*mass(alpha);
        const double c=alpha?1/std::sqrt(1+alpha*alpha*t/(1-t)):eta+(1-eta)*u;
        const double s=std::sqrt(1-c*c),phi=2*integral::circlePi*uniformOpen(rng);
        const auto a=unitVector(cross(l,std::abs(l.y)<.99f?V{0,1,0}:V{1,0,0}));
        return unitVector(advance(advance(advance({},l,float(c)),a,float(s*std::cos(phi))),
                                  cross(l,a),float(s*std::sin(phi))));
    }
};
double capWeight(const Query& q,const Guide* guide,unsigned id,V d,double optical,double width,double narrow=0) {
    const double p=plane::phase*std::exp(-optical);
    const double local=guide?guide->pdf(id,d):0;
    const double c=dot(d,q.l);
    const double pdf=(1-narrow)*LightCap::pdf(c,width)+(narrow ? narrow*LightCap::pdf(c,.01) : 0);
    return p/(p+local+pdf);
}

double trace(const Query& q,const Guide* guide,Seed& rng,bool connect,double width=-1,bool cap=false,double narrow=0) {
    V d,normal;
    float t=100;
    unsigned target=0,id=0;
    if (cap) {
        const bool focus=narrow>0 && uniformOpen(rng)<narrow;
        d=LightCap::draw(q.l,focus ? .01 : width,rng);
    }
    else if (connect) {
        if (guide->patches.empty()) return 0;
        const auto& p=guide->patches[guide->select(rng)];
        target=p.id;
        d=p.draw(rng);
    } else {
        const double z=2*uniformOpen(rng)-1,r=std::sqrt(1-z*z),phi=2*integral::circlePi*uniformOpen(rng);
        d={float(r*std::cos(phi)),float(r*std::sin(phi)),float(z)};
        t=float(-q.m*std::log(uniformOpen(rng)));
    }
    if (!q.obj.mesh->intersect(q.x,d,t,normal,nullptr,nullptr,&id) || (connect && id!=target)) return 0;
    const Frame f(q.normal(id),q.l);
    const float z=dot(f.n,d);
    if (f.c<=0 || z<=eta*f.c || dot(d,q.l)<=eta) return 0;
    float farT=100;
    if (q.obj.mesh->intersect(advance(advance(q.x,d,t),q.l,.0001f),q.l,farT,normal)) return 0;
    const double value=plane::response({dot(d,f.u),dot(d,f.v),z},{float(f.s),0,float(f.c)},float(q.alpha),rng);
    if (width>=0) return value*capWeight(q,guide,id,d,t/q.m,width,narrow);
    return guide ? value*guide->weight(id,d,t/q.m) : value;
}

struct Integral : Query::Observer {
    const Guide& guide;
    double mean=0,second=0,forward=0,mixed=0,tail=0,m;
    Integral(Query q,const Guide& g,double step):guide(g),m(q.m) {
        q.observer=this;
        for (unsigned i=0;i<q.verts.size()/3;++i) {
            const auto t=q.tri(i);
            if (len(sub(t.a,q.x))<=14*m+len(sub(t.a,t.b))+len(sub(t.a,t.c))) q.reference(i,step);
        }
    }
    void record(unsigned id,V d,double dist,double first,double sq,double) override {
        const double w=guide.weight(id,d,dist/m);
        mean+=first;
        second+=sq;
        forward+=first*w;
        mixed+=sq*w;
        if (w==1) tail+=sq;
    }
    double variance() const { return second-mean*mean; }
    // Independent techniques: subtract the squared means separately.
    double mis() const { return mixed-forward*forward-(mean-forward)*(mean-forward); }
};

struct Samples {
    double sum=0,sq=0;
    int n=0;
    void add(double a) { sum+=a; sq+=a*a; ++n; }
    double mean() const {return sum/n;}
    double variance() const {return (sq-sum*mean())/(n-1);}
};

bool compare(const Query& q,int point,Mode test) {
    const Guide guide(q);
    Guide adjusted=guide;
    adjusted.redistribute(q);
    const int modes=test==Mode::Peak?4:test==Mode::Mass?3:2;
    Guide selective=guide;
    if (modes==4) selective.redistribute(q,true,point);
    const Integral coarse(q,guide,.0375),fine(q,guide,.01875);
    // Evaluate both PDFs on exactly the same integration points.
    Seed seeds[4]={356781u+point,934723u+point,934723u+point,934723u+point};
    Samples samples[4],blocks[4];
    std::vector<double> times[4];
    int counts[4]{};
    const auto sample=[&](int mode,Seed& rng) {
        if (!mode) return trace(q,nullptr,rng,false);
        Guide dynamic(q);
        if (mode>=2) dynamic.redistribute(q,mode==3);
        const double v=trace(q,&dynamic,rng,false);
        return v+trace(q,&dynamic,rng,true);
    };
    for (int j=0;j<8;++j) for (int k=0;k<modes;++k) {
        const int mode=(j+k)%modes,count=mode?512:8192;
        const auto start=Clock::now();
        for (int i=0;i<count;++i) samples[mode].add(sample(mode,seeds[mode]));
        const double us=std::chrono::duration<double,std::micro>(Clock::now()-start).count()/count;
        if (j) times[mode].push_back(us);
    }
    for (auto& t:times) std::sort(t.begin(),t.end());
    for (int j=0;j<32;++j) for (int k=0;k<modes;++k) {
        const int mode=(j+k)%modes;
        const auto end=Clock::now()+std::chrono::milliseconds(4);
        Samples batch;
        do {
            for (int i=0;i<(mode?1:32);++i) batch.add(sample(mode,seeds[mode]));
        } while (Clock::now()<end);
        counts[mode]+=batch.n;
        blocks[mode].add(batch.mean());
    }
    for (int k=0;k<modes;++k)
        printf("BLOCK %d %.2f %d %d %.9g %.9g\n",point,std::sqrt(q.alpha),k,counts[k],blocks[k].mean(),blocks[k].variance());
    const auto report=[&](int mode,const Integral& lo,const Integral& hi) {
        const double a=times[0][3],b=times[mode][3];
        double fallback=0;
        for (auto& p:hi.guide.patches) if (p.flat) fallback+=p.prob;
        const auto& mis=samples[mode];
        printf("%s %d %.2f %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
            mode==1?"MIS":mode==2?"MASS":"SELECT",point,std::sqrt(q.alpha),hi.mean,hi.variance(),hi.mis(),hi.tail,fallback,
            lo.mean,lo.variance(),lo.mis(),a,b,samples[0].mean(),samples[0].variance(),mis.mean(),mis.variance(),
            hi.mis()*b/(hi.variance()*a));
        fflush(stdout);
        return hi.mean>0 && hi.variance()>0 && hi.mis()>0 && std::isfinite(samples[0].sq+mis.sq)
            && std::abs(mis.mean()-hi.mean)<8*std::sqrt(hi.mis()/mis.n)+.02*hi.mean;
    };
    if (!report(1,coarse,fine)) return false;
    if (modes==2) return true;
    const Integral lo(q,adjusted,.0375),hi(q,adjusted,.01875);
    if (hi.mean!=fine.mean || !report(2,lo,hi)) return false;
    if (modes==3) return true;
    bool identical=true;
    for (size_t i=0;i<guide.patches.size();++i)
        identical &= guide.patches[i].prob==selective.patches[i].prob;
    if (identical) return samples[1].sum==samples[3].sum && samples[1].sq==samples[3].sq && report(3,coarse,fine);
    const Integral a(q,selective,.0375),b(q,selective,.01875);
    return b.mean==fine.mean && report(3,a,b);
}
