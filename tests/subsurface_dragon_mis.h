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
    explicit Guide(const Query& q) {
        unsigned visited;
        const auto ranks=q.search(128,visited,false);
        double total=0;
        patches.reserve(16);
        for (auto r:ranks) {
            Patch p(q,r);
            if (!(std::abs(p.det)>0 && std::isfinite(p.det))) continue;
            patches.push_back(p);
            total+=r.score;
            if (patches.size()==16) break;
        }
        for (auto& p:patches) p.prob/=total;
    }
    double weight(unsigned id,V d,double optical) const {
        for (const auto& p:patches) if (p.id==id) {
            const double f=plane::phase*std::exp(-optical);
            return f/(f+p.pdf(d));
        }
        return 1;
    }
    unsigned select(Seed& rng) const {
        double t=uniformOpen(rng);
        unsigned i=0;
        while (i+1<patches.size() && t>=patches[i].prob) t-=patches[i++].prob;
        return i;
    }
};

double trace(const Query& q,const Guide* guide,Seed& rng,bool connect) {
    V d,normal;
    float t=100;
    unsigned target=0,id=0;
    if (connect) {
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

bool compare(const Query& q,int point) {
    const Guide guide(q);
    const Integral coarse(q,guide,.0375),fine(q,guide,.01875);
    Seed rng=356781+point,other=934723+point;
    Samples raw,mis;
    std::vector<double> times[2];
    for (int j=0;j<8;++j) for (int k=0;k<2;++k) {
        const bool paired=(j+k)%2!=0;
        const int count=paired?512:8192;
        const auto start=Clock::now();
        for (int i=0;i<count;++i) {
            if (paired) {
                const Guide dynamic(q);
                const double a=trace(q,&dynamic,other,false);
                mis.add(a+trace(q,&dynamic,other,true));
            } else raw.add(trace(q,nullptr,rng,false));
        }
        const double us=std::chrono::duration<double,std::micro>(Clock::now()-start).count()/count;
        if (j) times[paired].push_back(us);
    }
    for (auto& t:times) std::sort(t.begin(),t.end());
    const double a=times[0][3],b=times[1][3];
    double fallback=0;
    for (auto& p:guide.patches) if (p.flat) fallback+=p.prob;
    // Independent wall-clock blocks. Check the clock once per small batch.
    Samples blocks[2];
    int counts[2]{};
    for (int j=0;j<32;++j) for (int k=0;k<2;++k) {
        const bool paired=(j+k)%2!=0;
        const auto end=Clock::now()+std::chrono::milliseconds(4);
        Samples batch;
        do {
            if (paired) {
                const Guide dynamic(q);
                const double v=trace(q,&dynamic,other,false);
                batch.add(v+trace(q,&dynamic,other,true));
            } else for (int i=0;i<32;++i) batch.add(trace(q,nullptr,rng,false));
        } while (Clock::now()<end);
        counts[paired]+=batch.n;
        blocks[paired].add(batch.mean());
    }
    for (int k=0;k<2;++k)
        printf("BLOCK %d %.2f %d %d %.9g %.9g\n",point,std::sqrt(q.alpha),k,counts[k],blocks[k].mean(),blocks[k].variance());
    printf("MIS %d %.2f %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
        point,std::sqrt(q.alpha),fine.mean,fine.variance(),fine.mis(),fine.tail,fallback,
        coarse.mean,coarse.variance(),coarse.mis(),a,b,raw.mean(),raw.variance(),mis.mean(),mis.variance(),
        fine.mis()*b/(fine.variance()*a));
    fflush(stdout);
    return fine.mean>0 && fine.variance()>0 && fine.mis()>0 && std::isfinite(raw.sq+mis.sq)
        && std::abs(mis.mean()-fine.mean)<8*std::sqrt(fine.mis()/mis.n)+.02*fine.mean;
}
