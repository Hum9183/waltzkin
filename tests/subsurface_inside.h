// Conditional proposal on a selected triangle. Use a first-order map
// at the smooth refraction direction into unit GGX slope coordinates.
// Axis alignment holds for the two test panels (light in the XZ plane).
struct Inside {
    double x,y,dx,dy,stretchX,stretchY,center;
    double mass,maximum;
    bool uniform;
    Point point(double a,double b) const { return {x+a*dx,y+b*dy,1}; }

    Inside(const Panel& f,int id,bool flat) : uniform(flat) {
        const auto l=f.light();
        const double s=double(inv)*l.x, z=std::sqrt(1-s*s);
        center=s/z;
        stretchX=z*z*z/(f.alpha*(z-inv*l.z));
        stretchY=z/(f.alpha*(z-inv*l.z));
        const int flip=id%2, sign=1-2*flip;
        const double u=double(id/2%side+flip)/side,v=double(id/(2*side)%side+flip)/side;
        x=(f.slope(f.start+u*(f.end-f.start))-center)*stretchX;
        y=(4*v-2)*f.norm()/f.b*stretchY;
        dx=sign*(f.end-f.start)*f.norm()*f.norm()/f.b/side*stretchX;
        dy=sign*4*f.norm()/f.b/side*stretchY;
        const auto a=point(0,0),b=point(1,0),c=point(0,1);
        mass=std::abs(edge(a,b)+edge(b,c)+edge(c,a))/(2*circlePi);
        // Distance to closest point on the filled triangle.
        const double u0=-x/dx,v0=-y/dy;
        Point p=point(std::max(0.,u0),std::max(0.,v0));
        if (std::max(0.,u0)+std::max(0.,v0)>1) {
            const double t=std::clamp((dx*dx*u0+dy*dy*(1-v0))/(dx*dx+dy*dy),0.,1.);
            p=point(t,1-t);
        }
        maximum=density(p.x,p.y);
        if (!(mass>1.e-12)) uniform=true;
    }
    static double density(double a,double b) {
        const double d=1+a*a+b*b;
        return 1/(circlePi*d*d);
    }
    double pdf(V v) const {
        const double a=(double(v.x)/v.z-center)*stretchX,b=double(v.y)/v.z*stretchY;
        const double q=uniform ? 2/(dx*dy) : density(a,b)/mass;
        return q*stretchX*stretchY/(double(v.z)*v.z*v.z);
    }
    Proposal draw(std::uint32_t& seed,long long& attempts) const {
        auto u=[&] {return (double(randomBits(seed))+.5)/4294967296.;};
        // Both envelopes yield the same normalized law. Use the cheaper
        // one. These are proposal draws, never ray or visibility retries.
        const bool global=!uniform && .5*dx*dy*maximum>1;
        for (;;) {
            ++attempts;
            Point p;
            if (global) {
                const double q=u(),r=std::sqrt(q/(1-q)),phi=2*circlePi*u();
                p={r*std::cos(phi),r*std::sin(phi),1};
                const double a=(p.x-x)/dx,b=(p.y-y)/dy;
                if (a<0 || b<0 || a+b>1) continue;
            } else {
                double a=u(),b=u();
                if (a+b>1) { a=1-a; b=1-b; }
                p=point(a,b);
                if (!uniform && u()*maximum>density(p.x,p.y)) continue;
            }
            const V v=unitVector({float(center+p.x/stretchX),float(p.y/stretchY),1});
            return {v,pdf(v)};
        }
    }
};
