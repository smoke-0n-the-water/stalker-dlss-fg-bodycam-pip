// Bounce of the real flashlight (110 degree cone, the mod's light texture) in a closed grey box: exact one-bounce light on the
// walls against probes 1.25 m apart filled from K hit points each frame, and against those K points added up per pixel.
#include <cstdio>
#include <cmath>
#include <vector>
#include <algorithm>
#include <random>
using namespace std; struct V{double x,y,z;}; V operator+(V a,V b){return{a.x+b.x,a.y+b.y,a.z+b.z};}V operator-(V a,V b){return{a.x-b.x,a.y-b.y,a.z-b.z};}V operator*(V a,double s){return{a.x*s,a.y*s,a.z*s};}
double dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}V cross(V a,V b){return{a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}V norm(V a){return a*(1/sqrt(dot(a,a)));}
double cookie[64][64]; struct Vpl{V p,n;double f;}; V R;
double tex(double u,double v){double x=(u*.5+.5)*64-.5,y=(v*.5+.5)*64-.5;int i=(int)floor(x),j=(int)floor(y);double fx=x-i,fy=y-j;auto at=[&](int a,int b){return a<0||b<0||a>63||b>63?0.:cookie[b][a];};return (at(i,j)*(1-fx)+at(i+1,j)*fx)*(1-fy)+(at(i,j+1)*(1-fx)+at(i+1,j+1)*fx)*fy;}
Vpl hit(V o,V d){double t=1e9;V n{};auto ax=[&](double oo,double dd,double r,V nn){if(fabs(dd)<1e-9)return;double q=dd>0?(r-oo)/dd:-oo/dd;if(q<t){t=q;n=nn*(dd>0?-1:1);}};ax(o.x,d.x,R.x,{1,0,0});ax(o.y,d.y,R.y,{0,1,0});ax(o.z,d.z,R.z,{0,0,1});return{o+d*t,n,0};}
// K directions picked by the brightness of the texture (so each carries the same light), from a fixed low-discrepancy set
struct Pick{double u,v;};vector<Pick> table(int K){ // over the image plane: weight = texture * solid angle of the texel
  const double T=tan(55*3.14159265/180);vector<double>row(64),cdf;double all=0;vector<vector<double>>c(64,vector<double>(64));for(int j=0;j<64;j++){double s=0;for(int i=0;i<64;i++){double u=(i+.5)/32-1,v=(j+.5)/32-1,q=1+T*T*(u*u+v*v);s+=cookie[j][i]/(q*sqrt(q));c[j][i]=s;}all+=s;row[j]=all;}
  vector<Pick>r;for(int k=0;k<K;k++){double a=(k+.5)/K*all,b=fmod((k+.5)*.6180339887,1);int j=int(lower_bound(row.begin(),row.end(),a)-row.begin());double lo=j?row[j-1]:0;double v=(j+(a-lo)/max(row[j]-lo,1e-12))/32-1;double t=b*c[j][63];int i=int(lower_bound(c[j].begin(),c[j].end(),t)-c[j].begin());double l=i?c[j][i-1]:0;r.push_back({(i+(t-l)/max(c[j][i]-l,1e-12))/32-1,v});}return r;}
vector<Vpl> shine(V o,V a,const vector<Pick>&pk){a=norm(a);V up=fabs(a.y)>.95?V{0,0,1}:V{0,1,0};V r=norm(cross(up,a)),u=cross(a,r);const double T=tan(55*3.14159265/180);vector<Vpl>v;for(auto&p:pk){Vpl h=hit(o,norm(a+r*(p.u*T)+u*(p.v*T)));h.f=.5/pk.size();v.push_back(h);}return v;}
double at(V p,V n,const vector<Vpl>&v,double soft){double s=0;for(auto&q:v){V d=q.p-p;double r2=dot(d,d),r=sqrt(r2)+1e-9;double a=dot(n,d)/r,b=-dot(q.n,d)/r;if(a>0&&b>0)s+=a*b*q.f/max(r2,soft*soft);}return s;}
struct Grid{double s;V off;int n[3];};
double probe(V p,V n,const vector<Vpl>&v,double s,V off){V b=(p+n*(.18*s)-off)*(1/s);double B[3]={floor(b.x),floor(b.y),floor(b.z)},f[3]={b.x-B[0],b.y-B[1],b.z-B[2]},sw=0,sv=0;for(int i=0;i<8;i++){int o[3]={i&1,i>>1&1,i>>2&1};V c{(B[0]+o[0])*s+off.x,(B[1]+o[1])*s+off.y,(B[2]+o[2])*s+off.z};if(c.x<=0||c.y<=0||c.z<=0||c.x>=R.x||c.y>=R.y||c.z>=R.z)continue;V t=c-p;double w=dot(norm(t),n)*.5+.5;w=w*w+.2;w*=(o[0]?f[0]:1-f[0])*(o[1]?f[1]:1-f[1])*(o[2]?f[2]:1-f[2])+1e-4;sw+=w;sv+=w*at(c,n,v,.3);}return sw?sv/sw:0;}
int main(int,char**a){FILE*f=fopen(a[1],"rb");vector<unsigned char>px(4096);fread(px.data(),1,4096,f);fclose(f);double mid=0,edge=0;for(int j=0;j<64;j++)for(int i=0;i<64;i++){cookie[j][i]=pow(px[j*64+i]/255.,2.2);}for(int i=28;i<36;i++){mid+=cookie[32][i]/8;edge+=cookie[32][i-24]/8;}printf("texture: middle %.3f, 3/4 out %.3f\n",mid,edge);
 struct Sc{const char*n;V R,o,d;}sc[]={{"small room 4x3x5",{4,3,5},{2,1.6,1},{.05,-.05,1}},{"hall 10x4x14",{10,4,14},{5,1.6,2},{.1,-.05,1}},{"0.7 m from a wall",{6,3,6},{3,1.6,5.3},{.05,0,1}},{"at the floor",{6,3,8},{3,1.6,2},{0,-1,.8}}};
 auto P32=table(32),P64=table(64),P256=table(256),Pref=table(20000);printf("%-18s %8s | average error / worst 5%% start at, in %% of the mean light: probes K=64, K=256 | per pixel K=32, K=64 | jumps while turning: probes K=64, per pixel K=64\n","","light");
 for(auto&s:sc){R=s.R;mt19937 g(3);uniform_real_distribution<double>U(0,1);vector<V>p,n;auto ref=shine(s.o,s.d,Pref);while(p.size()<500){double q[3]={U(g)*R.x,U(g)*R.y,U(g)*R.z};int x=int(U(g)*3);bool hi=U(g)<.5;q[x]=hi?(x==0?R.x:x==1?R.y:R.z):0;double m[3]={};m[x]=hi?-1:1;p.push_back({q[0],q[1],q[2]});n.push_back({m[0],m[1],m[2]});}
  vector<double>e;double mean=0;for(size_t i=0;i<p.size();i++){e.push_back(at(p[i],n[i],ref,.02));mean+=e.back()/p.size();}
  auto err=[&](auto fn){vector<double>d;double m=0;for(size_t i=0;i<p.size();i++){d.push_back(fabs(fn(p[i],n[i])-e[i])/mean);m+=d.back()/p.size();}sort(d.begin(),d.end());printf(" %3.0f/%3.0f",m*100,d[size_t(d.size()*.95)]*100);};const V off{.3,.4,.2};
  printf("%-18s %.5f |",s.n,mean);for(auto*k:{&P64,&P256}){auto v=shine(s.o,s.d,*k);err([&](V q,V m){return probe(q,m,v,1.25,off);});}printf(" |");for(auto*k:{&P32,&P64}){auto v=shine(s.o,s.d,*k);err([&](V q,V m){return at(q,m,v,.5);});}
  auto jump=[&](auto fn){double w=0;vector<double>last;auto P5=table(3000);for(int i=0;i<6;i++){double t=i*.3*3.14159/180;V d{s.d.x*cos(t)+s.d.z*sin(t),s.d.y,s.d.z*cos(t)-s.d.x*sin(t)};auto v=shine(s.o,d,P64),r=shine(s.o,d,P5);vector<double>c;for(size_t j=0;j<150;j++)c.push_back(fn(p[j],n[j],v)-at(p[j],n[j],r,.3));if(i)for(size_t j=0;j<150;j++)w+=fabs(c[j]-last[j])/150/5/mean;last=c;}printf(" %.1f",w*100);};
  printf(" |");jump([&](V q,V m,vector<Vpl>&v){return probe(q,m,v,1.25,off);});jump([&](V q,V m,vector<Vpl>&v){return at(q,m,v,.5);});printf("\n");}}
