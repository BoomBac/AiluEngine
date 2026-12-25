"""CPU-only numerical reference for height_fog_common.hlsli. No engine build or GPU work.
The radial tests use a bounded 32 km segment and compare against dense midpoint quadrature.
"""
import math, itertools, json
MIN,MAX=-80.,10.
def integ(ea,eb,ds):
 lo,hi=sorted((ea,eb));span=hi-lo
 if span<1e-3:return ds*math.exp(min(MAX,max(MIN,.5*(lo+hi))))
 ca,cb=max(lo,MIN),min(hi,MAX)
 out=max(min(hi,MIN)-lo,0.)*math.exp(MIN)+max(hi-max(lo,MAX),0.)*math.exp(MAX)
 if cb>ca: out+=math.exp(cb)*(-math.expm1(ca-cb))
 return ds*out/span
def ref(ea,eb,ds):
 # independently evaluate piecewise integral at clamp crossings
 if ea==eb:return ds*math.exp(min(MAX,max(MIN,ea)))
 cuts=[0.,1.]
 for k in (MIN,MAX):
  t=(k-ea)/(eb-ea)
  if 0<t<1:cuts.append(t)
 cuts.sort();s=0.
 for a,b in zip(cuts,cuts[1:]):
  x=min(MAX,max(MIN,ea+(eb-ea)*a));y=min(MAX,max(MIN,ea+(eb-ea)*b));d=y-x
  s+=ds*(b-a)*math.exp(x)*(math.expm1(d)/d if d else 1.)
 return s
errs=[]
values=[-160.,-81.,-80.00001,-80.,-12.,-1.,-.000001,0.,.0001,3.,10.,10.00001,20.,150.]
maxerr=0.; maxpart=0.
for ea,eb in itertools.product(values,repeat=2):
 for ds in (0.001,50.,3200.,2000000.):
  a,b=integ(ea,eb,ds),ref(ea,eb,ds)
  maxerr=max(maxerr,abs(a-b)/max(1e-30,abs(b)))
  em=ea+.23*(eb-ea)
  q=integ(ea,em,ds*.23)+integ(em,eb,ds*.77)
  maxpart=max(maxpart,abs(q-a)/max(1e-30,abs(a)))
assert maxerr<1e-4 and maxpart<1e-4,(maxerr,maxpart)
# Layering and far boundary: same constant source, T and L must be identical to direct two-layer integral.
for u in (.01,.25,.5,.99):
 for e0,e1 in [(-1.,2.),(5.,-5.),(-80.3,-79.7),(9.9,10.1)]:
  x=.000045*integ(e0,e1,3200)+.0002*integ(e1,e0,3200)
  m=e0+u*(e1-e0);n=e1+u*(e0-e1)
  a=.000045*integ(e0,m,3200*u)+.0002*integ(e1,n,3200*u)
  b=.000045*integ(m,e1,3200*(1-u))+.0002*integ(n,e0,3200*(1-u))
  ta,tb=math.exp(-a),math.exp(-b)
  assert abs(ta*tb-math.exp(-x))<1e-7
  assert abs(.15*(1-ta)+ta*.15*(1-tb)-.15*(1-math.exp(-x)))<1e-7
print("Planar integral:",len(values)**2*4,"cases, max normalized error",maxerr,"max partition error",maxpart)
# Radial altitude from radius and camera elevation plus angle
def altitude(R,h,s,angle):
 y=math.sin(angle)
 return (h*(2*R+h)+2*(R+h)*y*s+s*s)/(math.sqrt((R+h)**2+2*(R+h)*y*s+s*s)+R)
def domain(R,h,ang,H=60000):
 y=math.sin(ang);b=(R+h)*y
 q=b*b+(R+H)**2-(R+h)**2
 if q<0:return None
 a=max(0.,-b-math.sqrt(q));z=-b+math.sqrt(q)
 disc=b*b+R*R-(R+h)**2
 if disc>0:
  g=-b-math.sqrt(disc)
  if g>=a:z=min(z,g)
 return a,z
def radial_segment(R,h,a,b,ang,k):
 count=min(8,max(4 if b-a>2000 else 2,math.ceil(math.sqrt((b-a)**2*k/(8*max(R,1.))/.01))))
 return sum(integ(-k*altitude(R,h,a+(b-a)*i/count,ang),-k*altitude(R,h,a+(b-a)*(i+1)/count,ang),(b-a)/count) for i in range(count))
def radial_far(R,h,a,b,ang,k):
 tangent=min(b,max(a,-(R+h)*math.sin(ang)))
 tau=0.
 for side,(start,end) in enumerate(((a,tangent),(tangent,b))):
  if end<=start:continue
  last=start
  for i in range(1,9):
   u=i/8.; f=1-(1-u)**2 if side==0 else u*u
   nxt=start+(end-start)*f
   tau+=radial_segment(R,h,last,nxt,ang,k)
   last=nxt
 return tau
records=[]
for R,h,deg,k in itertools.product([6360000.,800000.,10000.],[20.,2000.],[-10.,-1.,0.,1.,10.],[.0015,.02]):
 ang=math.radians(deg); span=domain(R,h,ang)
 if not span:continue
 a,b=span;a=max(a,200.);b=min(b,32000.)
 if b<=a:continue
 approx=radial_far(R,h,a,b,ang,k)
 n=32768;ds=(b-a)/n
 exact=sum(math.exp(max(MIN,min(MAX,-k*altitude(R,h,a+(i+.5)*ds,ang)))) for i in range(n))*ds
 # Compare transmittance in addition to tau to avoid misleading enormous relative error in very weak medium.
 ta,tr=math.exp(-.00045*approx),math.exp(-.00045*exact)
 records.append(dict(R=R,h=h,deg=deg,k=k,tau_relative=abs(approx-exact)/max(exact,1e-18),T_error=abs(ta-tr)))
print("Radial cases",len(records),"max T error",max(x["T_error"] for x in records))
for x in sorted(records,key=lambda x:x["T_error"],reverse=True)[:5]:print(x)
for R in sorted(set(x["R"] for x in records)): print(R,max(x["T_error"] for x in records if x["R"]==R))


assert max(x['T_error'] for x in records)<.0015

