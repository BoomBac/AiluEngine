#ifndef AILU_ATMOSPHERE_GEOMETRY
#define AILU_ATMOSPHERE_GEOMETRY
// The LUT generator has its own parameters because its initial dispatch has no scene CB.
#ifndef AILU_ATMOSPHERE_LUT_GENERATOR
#define AILU_ATMOSPHERE_PLANET _AtmospherePlanet
#define AILU_ATMOSPHERE_PLANET_EXTRA _AtmospherePlanetExtra
#endif
float AtmosphereGroundRadius(){return AILU_ATMOSPHERE_PLANET.w>0?AILU_ATMOSPHERE_PLANET.w:6360000.;}
float AtmosphereTopHeight(){return AILU_ATMOSPHERE_PLANET_EXTRA.x>0?AILU_ATMOSPHERE_PLANET_EXTRA.x:60000.;}
float3 AtmosphereAnchor(){return AILU_ATMOSPHERE_PLANET.xyz;}
float AtmosphereGroundAlbedo(){return AILU_ATMOSPHERE_PLANET_EXTRA.x>0?AILU_ATMOSPHERE_PLANET_EXTRA.y:.4;}
bool AtmosphereAnalyticSurface(){return AILU_ATMOSPHERE_PLANET_EXTRA.z>.5;}
#define kAtmosphereGroundRadius AtmosphereGroundRadius()
#define kAtmosphereTopHeight AtmosphereTopHeight()
#define groundRadiusMM (AtmosphereGroundRadius()*1e-6)
#define atmosphereRadiusMM ((AtmosphereGroundRadius()+AtmosphereTopHeight())*1e-6)
// Error-free transforms in binary32. Only used when the local equation
// nearly cancels on remote/on-shell coordinates; the common ground-local path
// remains the original inexpensive stable expression.
void AtmosphereTwoSum(float a,float b,out float hi,out float lo)
{
    precise float t=a+b;
    precise float v=t-a;
    precise float err=(a-(t-v))+(b-v);
    hi=t;lo=err;
}
void AtmosphereSquare(float x,out float hi,out float lo)
{
    // Dekker split (24-bit binary32 mantissa). Avoid requiring FP64 support.
    precise float t=4097.*x;
    precise float xh=t-(t-x),xl=x-xh;
    precise float h=x*x;
    precise float l=((xh*xh-h)+2.*xh*xl)+xl*xl;
    hi=h;lo=l;
}
float AtmosphereCompensatedSphereTerm(float3 p,float radius,float altitude)
{
    float y,yl,rt,rtl;
    AtmosphereTwoSum(p.y,radius,y,yl);
    AtmosphereTwoSum(radius,altitude,rt,rtl);
    float x2,xerr,y2,yerr,z2,zerr,r2,rerr;
    AtmosphereSquare(p.x,x2,xerr);
    AtmosphereSquare(y,y2,yerr);
    AtmosphereSquare(p.z,z2,zerr);
    AtmosphereSquare(rt,r2,rerr);
    float d,de,q,qe,s,se;
    AtmosphereTwoSum(y2,-r2,d,de);
    AtmosphereTwoSum(d,x2,q,qe);
    AtmosphereTwoSum(q,z2,s,se);
    return s+(de+qe+se+xerr+yerr+zerr-rerr+2.*(y*yl-rt*rtl)+yl*yl-rtl*rtl);
}
float AtmosphereLocalSphereTerm(float3 p,float altitude)
{
    float R=AtmosphereGroundRadius();
    float xx=dot(p.xz,p.xz), yy=(p.y-altitude)*(p.y+altitude+2*R);
    float c=xx+yy;
    // At a remote tangent, xx and yy are very large nearly opposite signed quantities.
    // Recompute their small residual, not the entire ray integration, with compensated products.
    if(abs(c)<1e-4*max(abs(xx),abs(yy)) && abs(p.y)>R*.001)
        return AtmosphereCompensatedSphereTerm(p,R,altitude);
    return c;
}
float AtmosphereSphereTerm(float3 p,float altitude)
{
    return AtmosphereLocalSphereTerm(p-AtmosphereAnchor(),altitude);
}
bool AtmosphereSphereInterval(float3 o,float3 d,float altitude,out float2 t)
{
    o-=AtmosphereAnchor();
    t=0;float a=dot(d,d),b=dot(o,d)+AtmosphereGroundRadius()*d.y,c=AtmosphereLocalSphereTerm(o,altitude);
    float disc=b*b-a*c;
    if(a<1e-8||disc<0)return false;
    float q=-b-(b>=0?1:-1)*sqrt(max(disc,0));
    if(abs(q)<1e-8)t=(-b/a).xx;
    else {float x=q/a,y=c/q;t=float2(min(x,y),max(x,y));}
    return true;
}
float3 AtmosphereCentreRelative(float3 world)
{
    return world-AtmosphereAnchor()+float3(0,AtmosphereGroundRadius(),0);
}
float3 AtmosphereLocalUp(float3 world)
{
    float3 p=AtmosphereCentreRelative(world);
    float d=dot(p,p);
    return d>1e-6?p*rsqrt(d):float3(0,1,0);
}
// Below-ground observers are projected to the nearest surface, not to +Y on the other hemisphere.
float3 AtmosphereObserver(float3 world)
{
    float3 p=world-AtmosphereAnchor();
    const float R=AtmosphereGroundRadius();
    if(AtmosphereLocalSphereTerm(p,0)<0.)
    {
        float3 up=AtmosphereLocalUp(world);
        if(p.y>=-R && dot(p.xz,p.xz)<R*R)
        {
            const float xz2=dot(p.xz,p.xz);
            // Stable north/ground-local path avoids subtracting two large radii.
            p.y=max(p.y,-xz2/(R+sqrt(max(R*R-xz2,0)))+.25);
        }
        else p=up*(R+.25)-float3(0,R,0);
        return p+AtmosphereAnchor();
    }
    return world;
}
struct AtmosphereRayDomain { float start_m,end_m; bool ground; };
AtmosphereRayDomain AtmosphereDomain(float3 o,float3 ray)
{
    AtmosphereRayDomain d; d.start_m=0;d.end_m=0;d.ground=false;
    float2 top,ground;
    if(!AtmosphereSphereInterval(o,ray,AtmosphereTopHeight(),top)||top.y<=0)return d;
    d.start_m=max(top.x,0);d.end_m=top.y;
    if(AtmosphereSphereInterval(o,ray,0,ground)&&ground.y>0&&ground.x>=0&&ground.x<d.end_m)
    {d.end_m=ground.x;d.ground=true;}
    d.end_m=max(d.end_m,d.start_m);return d;
}
float3 AtmospherePlanetPositionMM(float3 world)
{
    return (world-AtmosphereAnchor())*1e-6+float3(0,groundRadiusMM,0);
}
float AtmosphereHeight(float3 observer)
{
    // Rationalised altitude, stable in the original metre-scale ground coordinate.
    return AtmosphereSphereTerm(observer,0)/max(length(AtmosphereCentreRelative(observer))+AtmosphereGroundRadius(),1.);
}
float AtmosphereHorizonDip(float3 observer)
{
    return asin(saturate(sqrt(max(AtmosphereSphereTerm(observer,0),0))/max(length(AtmosphereCentreRelative(observer)),1.)));
}
float3 AtmosphereReferenceObserver(){return AtmosphereAnchor()+float3(0,200,0);}
#endif
