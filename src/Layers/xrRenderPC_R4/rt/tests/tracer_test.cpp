#include "stdafx.h"
#include "probe_tracer.h"
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <array>
#include <cmath>
#include <cstring>
CHW HW; int ps_r_rt_debug=1;
static ProbeTracer::Scene S; static std::vector<ProbeTracer::Picture> Pics; static u32 texture=ProbeTracer::kNoTexture;
static void Quad(Fvector o,Fvector u,Fvector v,Fvector n,float r,float g,float b_,float solid=1,bool twoSided=false){ // front face towards n
  Fvector c{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
  if(c.x*n.x+c.y*n.y+c.z*n.z<0) std::swap(u,v);
  ProbeTracer::Mesh m{u32(S.positions.size()/3),4,u32(S.indices.size()),6,solid<1};
  auto P=[&](float s,float t){S.positions.insert(S.positions.end(),{o.x+u.x*s+v.x*t,o.y+u.y*s+v.y*t,o.z+u.z*s+v.z*t});};
  P(0,0);P(1,0);P(1,1);P(0,1); for(u16 i:{0,1,2,0,2,3})S.indices.push_back(i); S.meshes.push_back(m); S.meshTextures.push_back(texture);
  {const float* p=&S.positions[size_t(m.firstVertex)*3];const float a[6]={0,0,1,0,1,1},b[6]={0,0,1,1,0,1};u32 d[4];ProbeTracer::Detail(p,p+3,p+6,a,d);S.details.insert(S.details.end(),d,d+4);ProbeTracer::Detail(p,p+6,p+9,b,d);S.details.insert(S.details.end(),d,d+4);}
  for(int i=0;i<2;++i)S.colours.push_back(ProbeTracer::TriangleColour(u8(r*255),u8(g*255),u8(b_*255),u8(solid*255),twoSided));
}
static void Quad(Fvector o,Fvector u,Fvector v,Fvector n,float a){Quad(o,u,v,n,a,a,a);}
static void EndModel(){u32 first=0;if(!S.models.empty())first=S.models.back().firstMesh+S.models.back().meshCount;S.models.push_back({first,u32(S.meshes.size())-first});}
static void Box(Fvector a,Fvector b,float c){float X=b.x-a.x,Y=b.y-a.y,Z=b.z-a.z;
  Quad(a,{0,Y,0},{0,0,Z},{-1,0,0},c);Quad({b.x,a.y,a.z},{0,Y,0},{0,0,Z},{1,0,0},c);
  Quad(a,{X,0,0},{0,0,Z},{0,-1,0},c);Quad({a.x,b.y,a.z},{X,0,0},{0,0,Z},{0,1,0},c);
  Quad(a,{X,0,0},{0,Y,0},{0,0,-1},c);Quad({a.x,a.y,b.z},{X,0,0},{0,Y,0},{0,0,1},c);}
// moving things: a sheet from (-w,0,0) to (w,h,0) with n x n cells, its lower half on bone 0 and the rest on bone 1
static std::vector<ProbeTracer::Body> Bodies; static float Bones[64][2][3][4];
static void Place(u32 slot,int model,float x,float y,float z,float topY=0){for(int b=0;b<2;++b){const float m[3][4]={{1,0,0,x},{0,1,0,y+(b?topY:0)},{0,0,1,z}};memcpy(Bones[slot][b],m,sizeof(m));}Bodies.push_back({slot,model,Bones[slot],2});}
static ProbeTracer::BodyModel Sheet(float w,float h,int n,u32 tex,bool cut){ProbeTracer::BodyModel m;for(int j=0;j<=n;++j)for(int i=0;i<=n;++i){ProbeTracer::BodyVertex v{};float s=float(i)/n,t=float(j)/n;v.position[0]=(s*2-1)*w;v.position[1]=t*h;v.bones[0]=j*2>n;v.bones[1]=1;v.bones[2]=0;v.bones[3]=v.bones[0];v.weights[0]=100;v.uv=ProbeTracer::PackUv(s,t);m.vertices.push_back(v);}
  for(int j=0;j<n;++j)for(int i=0;i<n;++i){u16 a=u16(j*(n+1)+i),b=u16(a+n+1);for(u16 k:{a,b,u16(a+1),u16(a+1),b,u16(b+1)})m.indices.push_back(k);} m.meshes.push_back({0,u32(m.vertices.size()),0,u32(m.indices.size()),tex,cut});return m;}
static bool Detail(ProbeTracer& t){if(!t.SetDetail(S.details,S.meshTextures))return false;for(u32 i=0;i<Pics.size();++i){auto p=Pics[i];t.SetPicture(i,std::move(p));}return true;}
static float H(u16 h){int e=h>>10&31;float m=(h&1023)/1024.f,v=e==31?NAN:e?ldexpf(1+m,e-15):ldexpf(m,-14);return h&0x8000?-v:v;}
static int scale=1;
static u16 Half(float v){u32 u;memcpy(&u,&v,4);int e=int(u>>23&255)-112;return e<=0?0:u16((u>>16&0x8000)|e<<10|(u>>13&1023));}
static bool Leaves=true; static float Kind=2; static u32 Columns=~0u,Rows=~0u; // what the ground is, and how much of the picture it fills
// Draws ground at height y (a puddle) seen from eye, looking along +z and down by pitch, and starts its trace. false = failed.
static bool Puddle(ProbeTracer& t,u32 w,u32 h,Fvector eye,float pitch,float y,bool& started){
  ID3D11RenderTargetView* v=nullptr; started=false; if(!t.ReflectInput(w,h,v))return false; if(!v)return true;
  ProbeTracer::ReflectView V{}; float s=sinf(pitch),c=cosf(pitch); V.tangent[0]=.8f;V.tangent[1]=.45f;
  const float m[4][4]={{1,0,0,0},{0,c,s,0},{0,-s,c,0},{eye.x,eye.y,eye.z,1}}; memcpy(V.invView,m,sizeof(m)); V.viewProj[0][0]=7; V.leaves=Leaves;
  std::vector<u16> px(w*h*4); for(u32 j=0;j<h;++j){float ty=(1-(j+.5f)/h*2)*V.tangent[1],dy=ty*c-s;if(dy>-1e-3f||h-j>Rows)continue;float z=(y-eye.y)/dy;for(u32 i=0;i<_min(w,Columns);++i){u16* p=&px[(j*w+i)*4];p[0]=p[1]=0;p[2]=Half(z);p[3]=Half(Kind);}}
  ID3D11Resource* res=nullptr; v->GetResource(&res); HW.pContext->UpdateSubresource(res,0,nullptr,px.data(),w*8,0); res->Release(); started=true; return t.Reflect(V,Bodies.data(),u32(Bodies.size()));}
// What a crowded place costs: 40 things of 9800 triangles, all moving, some coming and going, half of them with holes. The log lines tell.
static int Crowd(){ProbeTracer t; if(!t.Create()||!t.BuildScene(S)||!Detail(t)){puts("FAIL create");return 1;} ProbeTracer::Light L{{0,.8f,-.6f},{3,3,3},{1,1,1},true}; const Fvector eye{-20,1.7f,8}; int big[4],lost=0; for(int m=0;m<4;++m)big[m]=t.AddModel(t.PrepareModel(Sheet(.4f,1.8f,70,m&1,m&1)));
  const auto picture=[&](u32 k){ProbeTracer::Picture p;p.format=DXGI_FORMAT_R8G8B8A8_UNORM;p.width=p.height=256;p.mips=1;p.data.assign(256*256*4,u8(k*7));t.SetPicture(k,std::move(p));};
  for(int i=0;i<4500;++i){ if(i>=700&&i<875){picture(100+(i-700)*2);picture(101+(i-700)*2);} if(i>3000&&i%20==9){t.ClearPicture(100+i/20%50);picture(100+i/20%50);}
    if(i>3000&&i%200==199){int k=i/200%4;t.RemoveModel(big[k]);big[k]=t.AddModel(t.PrepareModel(Sheet(.4f,1.8f,70,0,k&1)));lost+=big[k]<0;}
    Bodies.clear(); if(i>1500)for(u32 b=0;b<40&&b<u32(i-1500);++b)if(big[b%4]>=0&&(i<3000||(b*5+i)%200>30))Place(b,big[b%4],-24+float(b%10)*.9f+sinf(i*.05f)*.2f,0,12+float(b/10)*1.5f);
    if(i==1500||i==3000)puts(i==1500?"  now 40 moving things":"  now some come and go"); bool st; if(!t.Frame(eye,L)){puts("FAIL frame");return 1;} ProbeTracer::Reflection R{}; t.CurrentReflection(R); if(!Puddle(t,1280,720,eye,.35f,0,st)){puts("FAIL reflect");return 1;} HW.pContext->Flush(); Sleep(4);}
  Bodies.clear(); printf("%s  models came and went\n",lost?"FAIL":"ok  "); return lost;}

#include "fog_test.inl"
#include "trees_test.inl"
#include "ahead_test.inl"
#include <d3d11shader.h>
#include <string>
#include "sun_test.inl"
#include "lamp_test.inl"
#include "detail_test.inl"
#include "streak_test.inl"
#include "full_test.inl"

static ID3D11Texture2D* SunGround(ProbeTracer&,ID3D11Texture2D*&,u32,u32,Fvector,float,Fvector,float,bool&);
// Turning Probe Light off while DX11 still has frames in flight that read its shared textures: DX11 must keep going.
static int ReleaseInFlight(int rounds,bool warp){
  static const char src[]="Texture2D<float4> T:register(t0);RWTexture2D<float4> O:register(u0);[numthreads(8,8,1)]void main(uint3 i:SV_DispatchThreadID){float4 c=0;[loop]for(uint k=0;k<LOOPS;++k)c+=T.Load(int3((i.xy+k*7)%uint2(3456,480),0));O[i.xy]=c;}";
  D3D_SHADER_MACRO m[]={{"LOOPS",warp?"8":"600"},{nullptr,nullptr}}; ID3DBlob* b=nullptr; if(FAILED(D3DCompile(src,sizeof(src)-1,"",m,nullptr,"main","cs_5_0",0,0,&b,nullptr))){puts("FAIL load shader");return 1;}
  ID3D11ComputeShader* cs=nullptr; HW.pDevice->CreateComputeShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&cs);
  D3D11_TEXTURE2D_DESC d{1920,1080,1,1,DXGI_FORMAT_R16G16B16A16_FLOAT,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,0,0}; ID3D11Texture2D* o=nullptr; HW.pDevice->CreateTexture2D(&d,nullptr,&o); ID3D11UnorderedAccessView* uav=nullptr; HW.pDevice->CreateUnorderedAccessView(o,nullptr,&uav);
  ID3D11Query* q[3]{}; D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT,0}; for(auto& x:q)HW.pDevice->CreateQuery(&qd,&x);
  auto wait=[&](ID3D11Query* x,DWORD ms){DWORD t=GetTickCount();while(HW.pContext->GetData(x,nullptr,0,0)!=S_OK){if(GetTickCount()-t>ms)return false;Sleep(1);}return true;};
  for(int n=0;n<rounds;++n){
    auto* t=new ProbeTracer; if(!t->Create()||!t->BuildScene(S)||!Detail(*t)){puts("FAIL create");return 1;}
    ProbeTracer::Light L{{0,1,0},{1,1,1},{1,1,1},true}; int frames=0; ProbeTracer::Fog F{{1,0,0},{0,1,0},{0,0,1},{.8f,.45f},1}; int sheet=t->AddModel(t->PrepareModel(Sheet(1,2,20,0,true)));if(sheet<0){puts("FAIL model");return 1;}
    for(;frames<40+n;++frames){ // three frames in flight, as in the game
      if(frames>=3&&!wait(q[frames%3],5000)){printf("FAIL round %d: DX11 stuck before the release\n",n);return 1;}
      L.fog=frames/8%2?&F:nullptr; // the light beams come and go while DX11 reads them
      if(!t->Frame({float(frames),1.7f,0},L)){puts("FAIL frame");return 1;}
      bool st; {static ID3D11Texture2D* g[2]{}; bool lit; const u32 k=frames/9%2; DetailOn=frames/11%2; if(!DetailOn&&frames%11==4)t->ReleaseDetail(); ID3D11Texture2D* sun=SunGround(*t,g[k],k?640:800,360,{0,1.7f,-20},.3f,{.5f,.7f,-.5f},.0047f,lit); // two sizes in turn, sometimes nobody waits
        if(lit&&frames%5){t->SunWait();if(DetailOn)t->DetailWait();} if(lit&&frames%5){ID3D11ShaderResourceView* v=nullptr;HW.pDevice->CreateShaderResourceView(sun,nullptr,&v);HW.pContext->CSSetShader(cs,nullptr,0);HW.pContext->CSSetShaderResources(0,1,&v);HW.pContext->CSSetUnorderedAccessViews(0,1,&uav,nullptr);HW.pContext->Dispatch(24,13,1);v->Release();ID3D11ShaderResourceView* none=nullptr;HW.pContext->CSSetShaderResources(0,1,&none);} if(frames==30)t->ReleaseSun();}
      Bodies.clear();for(u32 b=0;b<8;++b)Place(b,sheet,float(b)-4,0,-5+frames*.01f); if(!Puddle(*t,640,360,{0,1.7f,-20},.3f,0,st)){puts("FAIL reflect");return 1;} ProbeTracer::Reflection R{}; if(t->CurrentReflection(R)){ID3D11ShaderResourceView* v=nullptr;HW.pDevice->CreateShaderResourceView(R.color,nullptr,&v);HW.pContext->CSSetShader(cs,nullptr,0);HW.pContext->CSSetShaderResources(0,1,&v);HW.pContext->CSSetUnorderedAccessViews(0,1,&uav,nullptr);HW.pContext->Dispatch(24,13,1);v->Release();} if(frames==25){t->ReleaseReflections();if(!Detail(*t)){puts("FAIL detail");return 1;}sheet=t->AddModel(t->PrepareModel(Sheet(1,2,20,0,true)));}
      ProbeTracer::Result r{}; if(t->Current(r)){ID3D11ShaderResourceView* v=nullptr;HW.pDevice->CreateShaderResourceView(r.fog?r.fog:r.light,nullptr,&v);HW.pContext->CSSetShader(cs,nullptr,0);HW.pContext->CSSetShaderResources(0,1,&v);HW.pContext->CSSetUnorderedAccessViews(0,1,&uav,nullptr);HW.pContext->Dispatch(240,135,1);v->Release();}
      HW.pContext->End(q[frames%3]); HW.pContext->Flush();
    }
    delete t; HW.pContext->ClearState();
    for(int k=0;k<3;++k,++frames){HW.pContext->End(q[frames%3]);HW.pContext->Flush();if(!wait(q[frames%3],5000)){printf("FAIL round %d: DX11 stuck after the release\n",n);return 1;}}
  }
  Bodies.clear(); puts("ok    DX11 keeps going when released mid-frame"); return 0;
}
int main(int argc,char** argv){ bool warp=argc>1&&!strcmp(argv[1],"warp"); IDXGIAdapter* ad=nullptr; IDXGIFactory4* fac=nullptr; CreateDXGIFactory1(IID_PPV_ARGS(&fac)); if(warp){fac->EnumWarpAdapter(IID_PPV_ARGS(&ad));scale=6;}
  ID3D12Debug* dbg=nullptr; bool layer=SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))); if(layer)dbg->EnableDebugLayer(); printf("debug layer %d\n",layer);
  ID3D12Device* d12=nullptr; if(FAILED(D3D12CreateDevice(ad,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&d12)))){puts("no d3d12");return 1;}
  D3D_FEATURE_LEVEL fl=D3D_FEATURE_LEVEL_11_1; if(FAILED(D3D11CreateDevice(ad,ad?D3D_DRIVER_TYPE_UNKNOWN:D3D_DRIVER_TYPE_HARDWARE,nullptr,0,&fl,1,D3D11_SDK_VERSION,&HW.pDevice,nullptr,&HW.pContext))){puts("no d3d11");return 1;}
  HW.b.d=d12;
  // ground; a room 6 x 3 x 6 at x -3..3, z -3..3 with 0.3 m walls and a doorway at z = 3; a wall outside at z = 8
  Box({-80,-20,-80},{80,0,80},.6f);
  Box({-3.3f,0,-3.3f},{-3,3,3.3f},.7f); Box({3,0,-3.3f},{3.3f,3,3.3f},.7f); Box({-3,0,-3.3f},{3,3,-3},.7f); Box({-3.3f,3,-3.3f},{3.3f,3.3f,3.3f},.7f);
  Box({-3,0,3},{-.8f,3,3.3f},.7f); Box({.8f,0,3},{3,3,3.3f},.7f); Box({-.8f,2.2f,3},{.8f,3,3.3f},.7f);
  Box({-6,0,8},{6,4,8.3f},.8f);
  // a red wall lit by the sun, and a white one next to it, for the colour per triangle
  Quad({20,0,20},{3,0,0},{0,4,0},{0,0,-1},.8f,.05f,.05f); Quad({23,0,20},{3,0,0},{0,4,0},{0,0,-1},.8f,.8f,.8f);
  // a wall with a texture of four colours, and in front of it a sheet with a texture that has a hole on its upper half (u runs up: Quad swaps its edges here)
  { ProbeTracer::Picture p; p.format=DXGI_FORMAT_R8G8B8A8_UNORM; p.width=p.height=64; p.mips=7; Pics={p,p,p}; Pics[2].mips=0;
    const u8 q[4][4]={{230,10,10,255},{10,230,10,255},{10,10,230,255},{230,230,10,255}};
    for(int k=0;k<2;++k)for(int s=64;s;s/=2)for(int y=0;y<s;++y)for(int x=0;x<s;++x)for(int c=0;c<4;++c)Pics[k].data.push_back(k?(c<3?230:x*2<s?255:0):s>1?q[(y*2>=s)*2+(x*2>=s)][c]:120); }
  texture=0; Quad({-22,0,20},{4,0,0},{0,4,0},{0,0,-1},.5f); texture=1; Quad({-32,0,20},{4,0,0},{0,2,0},{0,0,-1},.9f,.9f,.9f,.5f,true); texture=2; Quad({-32,0,22},{4,0,0},{0,4,0},{0,0,-1},.05f,.05f,.8f); texture=ProbeTracer::kNoTexture;
  // two sealed rooms, 4 x 3 x 4 each, joined by a doorway at x 54 that a door can close
  Box({49.7f,0,39.7f},{50,3,44.3f},.7f); Box({58.2f,0,39.7f},{58.5f,3,44.3f},.7f); Box({50,0,39.7f},{58.2f,3,40},.7f); Box({50,0,44},{58.2f,3,44.3f},.7f); Box({49.7f,3,39.7f},{58.5f,3.3f,44.3f},.7f);
  Box({-66,3,50},{-60,3.2f,56},.7f); Box({-63.2f,0,54},{-62.8f,3,54.3f},.7f); // a roof on a post in the open
  Box({54,0,40},{54.2f,3,41.5f},.7f); Box({54,0,42.5f},{54.2f,3,44},.7f); Box({54,2.2f,41.5f},{54.2f,3,42.5f},.7f);
  EndModel(); S.instances.push_back({0,{{1,0,0,0},{0,1,0,0},{0,0,1,0}}});
  // a flat sheet of leaves, half of it solid, placed as a roof 3 m up at x 30, and once more turned upright as a wall
  Quad({-6,0,-6},{12,0,0},{0,0,12},{0,1,0},.5f,.5f,.5f,.5f,true); EndModel();
  S.instances.push_back({1,{{1,0,0,30},{0,1,0,3},{0,0,1,-30}}});
  // solid but seen from both sides, 12 x 12, scaled to a third in depth and turned: its top (0,1,0) looks towards -x
  Quad({-6,0,-6},{12,0,0},{0,0,12},{0,1,0},.8f,.8f,.8f,1,true); EndModel();
  S.instances.push_back({2,{{0,-1,0,-32.5f},{1,0,0,6},{0,0,.333f,-30}}});
  // the door leaf's model: the box from -1 to 1
  {u32 v=u32(S.positions.size()/3),i=u32(S.indices.size());for(int k=0;k<8;++k)for(int a=0;a<3;++a)S.positions.push_back(k>>a&1?1.f:-1.f);for(u16 k:{0,2,1,1,2,3,4,5,6,5,7,6,0,1,4,1,5,4,2,6,3,3,6,7,0,4,2,2,4,6,1,3,5,3,7,5})S.indices.push_back(k);
  S.colours.insert(S.colours.end(),12,ProbeTracer::TriangleColour(110,105,95,255,true));S.meshes.push_back({v,8,i,36,false});S.meshTextures.push_back(ProbeTracer::kNoTexture);S.details.insert(S.details.end(),48,0);EndModel();S.doorModel=u32(S.models.size())-1;}
  if(argc>1&&!strcmp(argv[argc-1],"fog")){int f=FogTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"trees")){int f=TreesTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"detail")){int f=DetailTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"streak")){int f=StreakTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"lamp")){int f=LampTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"sun")){int f=SunTest();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"ahead")){int f=Ahead();printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),f);return f;}
  if(argc>1&&!strcmp(argv[argc-1],"release"))return ReleaseInFlight(warp?3:30,warp);
  ID3D11Texture2D* rd=nullptr; int bad=0; const bool crowd=argc>1&&!strcmp(argv[argc-1],"crowd"); const bool full=argc>1&&!strcmp(argv[argc-1],"full"); if(crowd)bad+=Crowd(); else if(full)bad+=FullTest(); else
  {
  ProbeTracer t; if(!t.Create()||!t.BuildScene(S)){puts("FAIL create");return 1;}
  ProbeTracer::Light L{}; float l=sqrtf(.5f*.5f+.7f*.7f+.5f*.5f); L.sunDir={.5f/l,.7f/l,-.5f/l}; L.sunColor={3,3,3}; L.skyColor={1,1,1}; L.sun=true;
  Fvector cam{0,1.7f,0}; ProbeTracer::Result r{}; int frames=0;
  auto run=[&](int n){n/=scale;for(int i=0,last=-1;i<n;){ if(!t.Frame(cam,L)){puts("FAIL frame");++bad;return;} HW.pContext->Flush(); ++frames; Sleep(scale>1?1:4); t.Current(r); if(r.slot!=last){last=r.slot;++i;}} t.Current(r);};
  auto dump=[&]{ D3D11_TEXTURE2D_DESC d; r.light->GetDesc(&d); d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ; if(!rd)HW.pDevice->CreateTexture2D(&d,nullptr,&rd); HW.pContext->CopyResource(rd,r.light);};
  auto probe=[&](const char* n,int g,Fvector p,Fvector N,float out[4]){ // nearest probe and texel
    float s=r.grid[g].w; int c[3]={(int)lroundf(p.x/s),(int)lroundf(p.y/s),(int)lroundf(p.z/s)}; auto W=[](int v,int m){return((v%m)+m)%m;};
    float q=fabsf(N.x)+fabsf(N.y)+fabsf(N.z),ex=N.x/q,ez=N.z/q; if(N.y<0){float a=(1-fabsf(ez))*(ex>=0?1:-1),b=(1-fabsf(ex))*(ez>=0?1:-1);ex=a;ez=b;}
    int w=g?36:24; int tx=(W(c[0],w)+W(c[1],12)*w)*8+1+std::min(5,int((ex*.5f+.5f)*6)),ty=(W(c[2],w)+g*24)*8+1+std::min(5,int((ez*.5f+.5f)*6));
    D3D11_MAPPED_SUBRESOURCE m; HW.pContext->Map(rd,0,D3D11_MAP_READ,0,&m); const u16* x=(const u16*)((char*)m.pData+ty*m.RowPitch)+tx*4; for(int i=0;i<4;++i)out[i]=H(x[i]); HW.pContext->Unmap(rd,0);
    printf("  %-34s probe %5.2f %5.2f %5.2f  bounce %.3f %.3f %.3f  sky %.3f\n",n,c[0]*s,c[1]*s,c[2]*s,out[0],out[1],out[2],out[3]);};
  auto check=[&](const char* n,bool ok){printf("%s  %s\n",ok?"ok  ":"FAIL",n);bad+=!ok;};
  auto all=[&](int& invalid,int& nan){D3D11_MAPPED_SUBRESOURCE m;invalid=nan=0;HW.pContext->Map(rd,0,D3D11_MAP_READ,0,&m);for(int y=0;y<480;++y)for(int x=0;x<3456;++x){const u16* p=(const u16*)((char*)m.pData+y*m.RowPitch)+x*4;invalid+=H(p[3])<0;for(int i=0;i<4;++i)nan+=!(fabsf(H(p[i]))<2000);}HW.pContext->Unmap(rd,0);};
  run(300); dump(); float a[4],b[4],c[4],e[4],o[4]; int inv,nan; all(inv,nan); printf("after %d frames: %d invalid texels, %d bad values\n",frames,inv,nan);
  check("no NaN or huge values",nan==0);
  probe("open ground, up",0,{-10,1.25f,-10},{0,1,0},o); check("open ground sees the whole sky",o[3]>.93f&&o[3]+o[0]<=1.001f);
  probe("room, back, towards the door",0,{0,1.25f,-2.5f},{0,0,1},a); check("light reaches the room",a[0]>.005f); check("room sees little sky",a[3]>=0&&a[3]<.15f);
  probe("doorway, inwards wall side",0,{0,1.25f,2.5f},{0,0,1},b); check("doorway is lit by the wall outside",b[0]>a[0]*2);
  probe("below ground",0,{-10,-2.5f,-10},{0,1,0},c); check("a probe under the ground is unusable",c[3]<0);
  probe("far grid, open, up",1,{-30,5,30},{0,1,0},e); check("far grid works",e[3]>.93f); probe("far grid, near its edge",1,{75,5,-75},{0,1,0},e); check("far grid reaches 75 m",e[3]>.85f);
  // half-solid leaves let about half of the light through; a solid sheet seen from behind is not the inside of a wall
  cam={26,1.7f,-26}; run(300); dump(); float f[4],h[4]; probe("under the leaves, up",0,{30,1.25f,-30},{0,1,0},f); check("half-solid leaves dim the sky by half",f[3]>.35f&&f[3]<.75f);
  L.sunDir={0,.8f,.6f}; cam={23,1.7f,17}; run(300); dump(); probe("in front of the red wall",0,{21.25f,1.25f,18.75f},{0,0,1},f); check("nothing broken there",f[3]>=0);
  L.sunDir={0,.6f,-.8f}; run(300); dump(); probe("in front of the red wall",0,{21.25f,1.25f,18.75f},{0,0,1},f); probe("in front of the white wall",0,{25,1.25f,18.75f},{0,0,1},h);
  check("the red wall gives red light",f[0]>f[1]*1.5f); check("the white wall gives whiter light",h[1]/h[0]>f[1]/f[0]*1.3f);
  const float all_=.2126f*f[0]+.7152f*f[1]+.0722f*f[2];
  for(float b_:{1.f,2.f}){ float f1[4],h1[4]; L.bounce=b_; run(300); dump(); printf("r_rt_bounce %.0f\n",b_); probe("in front of the red wall",0,{21.25f,1.25f,18.75f},{0,0,1},f1); probe("in front of the white wall",0,{25,1.25f,18.75f},{0,0,1},h1);
    check("the red wall's light is redder and stronger",f1[0]/f1[1]>f[0]/f[1]*1.1f&&f1[0]>f[0]*1.2f); printf("  brightness in front of the red wall x %.2f, of the white one x %.2f\n",(.2126f*f1[0]+.7152f*f1[1]+.0722f*f1[2])/all_,h1[1]/h[1]); check("no light out of nothing",f1[0]<f[0]*3.5f&&h1[1]<h[1]*2); }
  L.bounce=0; run(900); dump(); { /* 300 leave 15 % of the old light */ float f1[4]; probe("r_rt_bounce 0 again",0,{21.25f,1.25f,18.75f},{0,0,1},f1); check("back as before",fabsf(f1[0]-f[0])<f[0]*.05f); }
  L.sunDir={-.8f,.6f,0}; cam={-34,1.7f,-26}; run(300); dump(); probe("lit side of a turned sheet",0,{-33.75f,1.25f,-30},{1,0,0},f); probe("its other side",0,{-31.25f,1.25f,-30},{-1,0,0},h);
  check("a turned model is lit on the right side",f[0]>h[0]*2&&f[0]>.2f); check("both of its sides are open space",f[3]>=0&&h[3]>=0);
  L.sunDir={.5f/l,.7f/l,-.5f/l}; cam={0,1.7f,0}; run(300); dump();
  // turning needs no test: the camera direction is no input. Moving away and back must keep the result.
  cam={7,1.7f,-9}; run(40); cam={0,1.7f,0}; run(300); dump(); all(inv,nan);
  float a2[4],b2[4]; probe("room again after a walk",0,{0,1.25f,-2.5f},{0,0,1},a2); probe("doorway again",0,{0,1.25f,2.5f},{0,0,1},b2);
  check("same light after a walk",fabsf(b2[0]-b[0])<.15f*b[0]&&fabsf(a2[0]-a[0])<.3f*a[0]&&nan==0);
  L.sun=false; run(1000); dump(); probe("doorway, sun off",0,{0,1.25f,2.5f},{0,0,1},c); check("light goes when the sun goes",c[0]<b[0]*.6f);
  // a lamp in the first of the two rooms, the door between them open, then closed
  ProbeTracer::Lamp lamp[33]; for(auto& x:lamp)x={{300,50,300},.01f,{1,1,1},1,{0,-1,0},-2}; lamp[0]={{52,2.6f,42},1/64.f,{1.5f,1.2f,.6f},1.22f,{0,-1,0},-2}; L.lamps=lamp; L.lampCount=1;
  const ProbeTracer::Door open{{{.5f,0,0,53.4f},{0,1.1f,0,1.1f},{0,0,.04f,41.4f}}},shut{{{.04f,0,0,54.1f},{0,1.1f,0,1.1f},{0,0,.52f,42}}}; L.doors=&open; L.doorCount=1; L.changed=false;
  float g[4],k1[4],k2[4],s1[4]; cam={52,1.7f,42}; run(400); dump(); probe("room with a lamp",0,{52.5f,1.25f,42.5f},{0,1,0},g); check("the lamp lights its room",g[0]>.1f); check("in its own colour",g[2]<g[0]*.6f);
  probe("next room, door open",0,{56.25f,1.25f,42.5f},{-1,0,0},k1); check("its light reaches the next room",k1[0]>.01f);
  probe("outside the lamp room's wall",0,{48.75f,1.25f,42.5f},{1,0,0},s1); check("but does not pass the wall (daylight there is grey, the lamp orange)",s1[0]>0&&s1[0]-s1[2]<(g[0]-g[2])*.02f);
  L.doors=&shut; L.changed=true; run(60); L.changed=false; run(300); dump(); probe("next room, door shut",0,{56.25f,1.25f,42.5f},{-1,0,0},k2); check("a shut door keeps the light out",k2[0]<k1[0]*.1f+.001f);
  L.doorCount=0; run(300); dump(); probe("next room, door gone",0,{56.25f,1.25f,42.5f},{-1,0,0},k2); check("and lets it in again when it goes",fabsf(k2[0]-k1[0])<k1[0]*.3f);
  lamp[0].cosHalfCone=.7f; lamp[0].direction={-1,0,0}; L.lampCount=33; run(300); dump(); probe("spot lamp turned away",0,{56.25f,1.25f,42.5f},{-1,0,0},s1); check("a spot lamp shines only ahead",s1[0]<k2[0]*.8f); all(inv,nan); check("more lamps than allowed do no harm",nan==0);
  L.lampCount=0; run(400); dump(); probe("lamp off",0,{52.5f,1.25f,42.5f},{0,1,0},s1); check("light goes when the lamp goes out",s1[0]<g[0]*.05f);
  // the flashlight, in the same two rooms: shone on the far wall of the first, through the open door, and away
  ProbeTracer::Torch T{};
  {
    T.tangent=1.428f; T.invRangeSq=1/2700.f; T.color={2,1.4f,.8f}; std::vector<float> tex(32*32); for(int y=0;y<32;++y)for(int x=0;x<32;++x){float u=x/16.f-.97f,v=y/16.f-.97f;tex[y*32+x]=_max(0.f,1-2*sqrtf(u*u+v*v));}
    check("a dark texture gives no flashlight",!ProbeTracer::AimTorch(std::vector<float>(32*32).data(),32,T)); check("the texture gives points",ProbeTracer::AimTorch(tex.data(),32,T)&&T.power>0&&T.patch>0);
    float mu=0,mv=0,far_=0; for(auto&a:T.aim){mu+=a[0]/64;mv+=a[1]/64;far_=_max(far_,sqrtf(a[0]*a[0]+a[1]*a[1]));} check("they follow its bright middle",fabsf(mu)<.05f&&fabsf(mv)<.05f&&far_<.55f&&far_>.3f);
    auto aim=[&](Fvector p,float x,float z){T.position=p;T.direction={x,0,z};T.right={z,0,-x};T.up={0,1,0};L.torch=&T;};
    ID3D11Texture2D* tt=nullptr; auto near_=[&](const char* n,Fvector p,Fvector N,float o[3]){ // like probe, from the flashlight's texture
      o[0]=o[1]=o[2]=0; if(!r.torch){printf("  %-34s off\n",n);return;} D3D11_TEXTURE2D_DESC d;r.torch->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;if(!tt)HW.pDevice->CreateTexture2D(&d,nullptr,&tt);HW.pContext->CopyResource(tt,r.torch);
      int c[3]={(int)lroundf(p.x/1.25f),(int)lroundf(p.y/1.25f),(int)lroundf(p.z/1.25f)};auto W=[](int v,int m){return((v%m)+m)%m;};float q=fabsf(N.x)+fabsf(N.y)+fabsf(N.z),ex=N.x/q,ez=N.z/q;if(N.y<0){float a=(1-fabsf(ez))*(ex>=0?1:-1),b=(1-fabsf(ex))*(ez>=0?1:-1);ex=a;ez=b;}
      int tx=(W(c[0],24)+W(c[1],12)*24)*8+1+std::min(5,int((ex*.5f+.5f)*6)),ty=W(c[2],24)*8+1+std::min(5,int((ez*.5f+.5f)*6));D3D11_MAPPED_SUBRESOURCE m;HW.pContext->Map(tt,0,D3D11_MAP_READ,0,&m);u32 v=((const u32*)((char*)m.pData+ty*m.RowPitch))[tx];HW.pContext->Unmap(tt,0);
      auto F=[](u32 b,int mb){int e=b>>mb;float f=float(b&((1<<mb)-1))/(1<<mb);return e?ldexpf(1+f,e-15):ldexpf(f,-14);};o[0]=F(v&2047,6);o[1]=F(v>>11&2047,6);o[2]=F(v>>22,5);printf("  %-34s torch %.4f %.4f %.4f\n",n,o[0],o[1],o[2]);};
    // one trace for one frame: the wait lets each finish before the next
    auto step=[&](int n){for(int i=0;i<n;++i){if(!t.Frame(cam,L)){puts("FAIL frame");++bad;return;}HW.pContext->Flush();Sleep(scale>1?250:12);}t.Current(r);};
    float w0[3],w1[3],w2[3],w3[3]; const Fvector inLeft{51.25f,1.25f,42.5f},next{56.25f,1.25f,42.5f};
    check("no flashlight texture while it is off",r.torch==nullptr);
    aim({52.5f,1.5f,42},-1,0); step(20); near_("facing the lit wall",inLeft,{-1,0,0},w0); near_("facing away from it",inLeft,{1,0,0},w1); check("the lit wall gives light",w0[0]>.005f&&w0[0]>w1[0]*3); check("in the flashlight's colour",w0[2]<w0[0]*.6f&&w0[2]>w0[0]*.2f);
    near_("outside, behind that wall",{48.75f,1.25f,42.5f},{1,0,0},w2); check("nothing passes the wall",w2[0]==0); near_("same place, 20 traces later",inLeft,{-1,0,0},w1); step(20); near_("",inLeft,{-1,0,0},w3); check("a still beam gives still light",w3[0]==w1[0]&&w3[1]==w1[1]);
    aim({52.5f,1.5f,42},1,0); step(5); near_("turned round: the old wall's side",inLeft,{-1,0,0},w1); check("the light follows within four traces",w1[0]<w0[0]*.12f);
    step(10); near_("through the open doorway",next,{1,0,0},w1); check("and reaches the next room",w1[0]>.001f);
    L.doors=&shut; L.doorCount=1; step(15); near_("the door shut",next,{1,0,0},w2); check("not through a shut door",w2[0]<w1[0]*.02f); L.doorCount=0;
    aim({52.5f,1.5f,42},-1,0); L.torch=nullptr; step(2); check("off at once",r.torch==nullptr); aim({52.5f,1.5f,42},-1,0); step(2); near_("on again",inLeft,{-1,0,0},w1); check("and on at once",fabsf(w1[0]-w0[0])<w0[0]*.05f);
    L.torchStrength=4; step(12); near_("four times as strong",inLeft,{-1,0,0},w1); check("its strength counts",fabsf(w1[0]-w0[0]*4)<w0[0]*.3f); L.torchStrength=1; step(12);
    cam={57,1.7f,42}; step(12); near_("after the grid moved",inLeft,{-1,0,0},w1); check("the light stays where it is",fabsf(w1[0]-w0[0])<w0[0]*.05f);
    aim({30,-3,30},0,1); step(40); near_("from inside the ground",inLeft,{-1,0,0},w1); check("nothing from inside the ground",w1[0]<1e-5f);
    aim({58.35f,1.5f,42},-1,0); step(20); near_("from inside the wall behind the player",next,{-1,0,0},w1); check("the wall behind the player does not block the light",w1[0]>.005f);
    aim({52.5f,1.5f,42},-1,0); step(5); probe("the lasting light",0,{52.5f,1.25f,42.5f},{0,1,0},s1); L.torch=nullptr; if(tt)tt->Release();
  }
  // reflections: a puddle in front of the red and the white wall
  {
    L.sun=true; L.sunDir={0,.6f,-.8f}; cam={23,1.7f,8}; run(200);
    if(!Detail(t)){puts("FAIL detail");++bad;}
    ID3D11Texture2D* rr=nullptr; const u32 W=320,Hh=180;
    auto look=[&](Fvector eye,float pitch,float y){ProbeTracer::Reflection R{};for(int i=0,n=0,last=-1;n<(scale>1?10:8)&&i<3000;++i){bool st;if(!t.Frame(cam,L)||!Puddle(t,W,Hh,eye,pitch,y,st)){puts("FAIL reflect");++bad;return;}HW.pContext->Flush();Sleep(3);if(t.CurrentReflection(R)&&(scale==1||R.slot!=last)){last=R.slot;++n;}}
      if(!R.color){puts("FAIL no reflection");++bad;return;} if(R.view.viewProj[0][0]!=7||R.width!=W){puts("FAIL view");++bad;}
      D3D11_TEXTURE2D_DESC d;R.color->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;if(!rr)HW.pDevice->CreateTexture2D(&d,nullptr,&rr);HW.pContext->CopyResource(rr,R.color);};
    auto at=[&](const char* n,u32 x,u32 y,float o[4]){D3D11_MAPPED_SUBRESOURCE m;HW.pContext->Map(rr,0,D3D11_MAP_READ,0,&m);const u16* p=(const u16*)((char*)m.pData+y*m.RowPitch)+x*4;for(int i=0;i<4;++i)o[i]=H(p[i]);HW.pContext->Unmap(rr,0);printf("  %-34s %.3f %.3f %.3f  distance %.2f\n",n,o[0],o[1],o[2],o[3]);};
    const float down=.18f; float c1[4],c2[4],c3[4],c4[4]; look({23,1.7f,8},down,0);
    at("puddle, left of the middle",150,90,c1); at("puddle, right of the middle",170,90,c2); at("above the horizon",160,2,c3);
    const float z=1.7f/sinf(down),want=(12-z*cosf(down))/cosf(down);
    check("the puddle mirrors the red wall",c1[3]>0&&c1[3]<100&&c1[0]>c1[1]*3&&c1[0]>.3f); check("and the white wall next to it",c2[1]>c2[0]*.7f&&c2[1]>.3f);
    check("at the right distance",fabsf(c1[3]-want)<.15f); check("no trace where nothing reflects",c3[3]==0);
    look({23,1.7f,8},down,-.1f); at("ground drawn below its mesh",150,90,c4); check("sees the same wall",c4[0]>c4[1]*3&&fabsf(c4[3]-want)<1.2f);
    look({23,1.7f,8},.9f,0); at("looking down",160,90,c4); check("a steep look mirrors the sky",c4[3]>1500);
    // pixels are 1.6 / 320 * depth wide: the wall is about 12.4 m away along the ray, x offsets +-1 m = +-16 pixels
    cam={-20,1.7f,8}; run(100); float q1[4],q2[4],q3[4],q4[4]; look({-20,1.7f,8},down,0);
    at("textured wall, low left",144,90,q1); at("low right",176,90,q2); check("the texture's colours are in place",q1[0]>q1[1]*4&&q1[0]>q1[2]*4&&q2[2]>q2[0]*4&&q2[2]>q2[1]*4);
    look({-20,1.7f,8},.33f,0); at("textured wall, high left",144,90,q3); at("high right",176,90,q4); check("above the middle as well",q3[1]>q3[0]*4&&q3[1]>q3[2]*4&&q4[0]>q4[2]*4&&q4[1]>q4[2]*4);
    // a sheet with the same texture 1 m in front of the wall, its u to the right; pixels 152 and 168 are half a metre left and right, 0.3 m up
    { const Fvector eye{-20,1.7f,8}; float b1[4],b2[4]; const int sheet=t.AddModel(t.PrepareModel(Sheet(1,1.2f,2,0,false))),cut=t.AddModel(t.PrepareModel(Sheet(1,1.2f,8,1,true))); check("models fit",sheet>=0&&cut>=0);
      auto see=[&](const char* n){look(eye,down,0);printf("  %s\n",n);at("left",152,90,b1);at("right",168,90,b2);}; const auto wall=[&]{return b1[0]>b1[1]*4&&b2[2]>b2[0]*4&&b2[2]>b2[1]*4;};
      see("nothing there"); check("the wall alone",wall()); const float far_=b2[3];
      Place(0,sheet,-20,0,19); see("a sheet in front of it"); check("a moving thing is mirrored with its texture",b1[0]>b1[1]*4&&b1[0]>b1[2]*4&&b2[1]>b2[0]*4&&b2[1]>b2[2]*4); check("at its own distance",fabsf(far_-b2[3]-1)<.15f); check("the trace saw pixels that reflect",t.SeesReflections());
      Bodies.clear(); Place(0,sheet,-15,0,19); see("moved away"); check("the wall is back",wall()&&fabsf(b2[3]-far_)<.1f);
      Bodies.clear(); Place(0,sheet,-20.f,-.75f,19); see("sunk: its upper half where the lower was"); check("its upper colours",b1[2]>b1[0]*4&&b2[0]>b2[2]*4&&b2[1]>b2[2]*4);
      Bodies.clear(); Place(0,sheet,-20.f,-.75f,19,-1); see("the same with its upper bone 1 m lower"); check("the bone takes that half away",wall()&&fabsf(b2[3]-far_)<.1f);
      Bodies.clear(); Place(1,cut,-20,0,19); see("a sheet that is half hole"); check("its hole lets the ray through",b1[3]<far_-.5f&&b1[2]>b1[0]*.7f&&b2[2]>b2[0]*4&&fabsf(b2[3]-far_)<.1f);
      Bodies.clear(); Place(0,sheet,-20,0,19); auto p=Pics[0]; for(size_t i=0;i<p.data.size();++i)p.data[i]=i%4>=2?230:10; t.SetPicture(0,std::move(p)); see("another copy of the texture"); check("is used at once",b1[2]>b1[0]*4&&b2[2]>b2[1]*4);
      t.ClearPicture(0); see("no texture"); check("falls back to a flat colour",b1[0]>.05f&&fabsf(b1[0]-b1[2])<b1[0]*.5f&&fabsf(b2[1]-b2[2])<b2[1]*.5f); {auto q=Pics[0];t.SetPicture(0,std::move(q));}
      t.RemoveModel(sheet); Bodies.clear(); Place(2,cut,-10,0,19); see("model removed"); check("the wall is back after that",wall());
      Bodies.clear(); bool st; for(int i=0;i<300&&t.SeesReflections();++i){ProbeTracer::Reflection R{};Puddle(t,W,Hh,eye,-.9f,0,st);HW.pContext->Flush();Sleep(3);t.CurrentReflection(R);} check("says when nothing reflects",!t.SeesReflections());
      const auto settle=[&](float kind,u32 columns){Kind=kind;Columns=columns;for(int i=0;i<60;++i){ProbeTracer::Reflection R{};Puddle(t,W,Hh,eye,.9f,0,st);HW.pContext->Flush();Sleep(3);t.CurrentReflection(R);}Kind=2;Columns=~0u;return t.SeesReflections();};
      check("a few shiny pixels get no rays",!settle(3,W/200)); Rows=8; check("nor does a tiny puddle",!settle(2,5)); Rows=~0u; check("a small puddle does",settle(2,W/50)); Rows=8; check("until it is tiny again",!settle(2,5)); Rows=~0u; check("a shiny floor does",settle(3,~0u)); check("and rests again when little is left",!settle(3,W/200));
      t.RemoveModel(cut); }
    cam={-30,1.7f,8}; run(100); look({-30,1.7f,8},down,0); at("lower, solid half of a sheet",160,90,q1); look({-30,1.7f,8},.253f,0); at("through its hole",160,90,q2);
    check("a texture's hole lets the ray through to the wall behind",q1[0]>q1[2]*.8f&&q2[2]>q2[0]*4&&q2[3]>q1[3]+1);
    cam={23,1.7f,8}; L.lamps=lamp; lamp[0]={{52,2.6f,42},1/64.f,{1.5f,1.2f,.6f},1.22f,{0,-1,0},-2}; L.lampCount=1; cam={52,1.7f,41}; run(200); look({51.5f,1.7f,40.2f},.6f,0); at("in a room with a lamp",160,90,c4); check("mirrors its lit wall or ceiling",c4[3]>0&&c4[3]<10&&c4[0]>.05f&&c4[2]<c4[0]*.7f);
    L.lampCount=0; run(300); look({51.5f,1.7f,40.2f},.6f,0); at("the lamp off",160,90,c3); T.position={51.5f,1.6f,40.2f};T.direction={0,0,1};T.right={1,0,0};T.up={0,1,0};L.torch=&T; run(5); look({51.5f,1.7f,40.2f},.6f,0); at("the flashlight on",160,90,c4); check("mirrors what the flashlight shines on",c4[0]>c3[0]+.05f&&c4[2]<c4[0]*.7f);
    L.lampCount=33; run(5); look({51.5f,1.7f,40.2f},.6f,0); at("among too many lamps",160,90,c4); check("also among too many lamps",c4[0]>c3[0]+.05f); L.torch=nullptr;
    // standing still, two pictures of the same place: what differs is grain
    { auto shot=[&](std::vector<float>& o){look({51.5f,1.7f,40.2f},.6f,0);D3D11_MAPPED_SUBRESOURCE m;HW.pContext->Map(rr,0,D3D11_MAP_READ,0,&m);o.clear();for(u32 y=0;y<Hh;++y){const u16* p=(const u16*)((char*)m.pData+y*m.RowPitch);for(u32 x=0;x<W;++x,p+=4)o.push_back(H(p[3])>0&&H(p[3])<1500?H(p[0]):0.f);}HW.pContext->Unmap(rr,0);};
      std::vector<float> a,b; for(int i=0;i<33;++i)lamp[i]={{(i&1?56.f:51.f)+(i%4)*.8f,2.6f,40.f+(i%5)*.8f},1/64.f,{.3f,.25f,.2f},.26f,{0,-1,0},-2}; run(150); shot(a); shot(b); double d=0,s=0; for(size_t i=0;i<a.size();++i){d+=fabsf(a[i]-b[i]);s+=a[i]+b[i];}
      const double grain=200*d/_max(s,1e-6); printf("  grain among 33 lamps, half of them next door: %.1f %% of a mean of %.4f\n",grain,s/2/a.size()); check("a still picture stays still",grain<3); }
    L.lampCount=1; cam={52,1.7f,41}; run(200); const float was=Kind; Kind=2; look({51.5f,1.7f,40.2f},.6f,0); at("a puddle in the room",160,90,c3); Kind=4; look({51.5f,1.7f,40.2f},.6f,0); look({51.5f,1.7f,40.2f},.6f,0); at("the held gun there",160,90,c4);
    check("the held gun mirrors the room, with nothing else that reflects",c4[3]>0&&c4[3]<10&&c4[0]>.05f&&c4[2]<c4[0]*.7f); check("alone it does not wake the rest",!t.SeesReflections());
    Kind=5; look({51.5f,1.7f,40.2f},.6f,0); look({51.5f,1.7f,40.2f},.6f,0); at("wet ground there",160,90,q2); check("wet ground mirrors what a puddle does",fabsf(q2[3]-c3[3])<.05f&&fabsf(q2[0]-c3[0])<.15f*c3[0]+.02f); check("enough wet ground wakes the rest",t.SeesReflections()); Kind=4; look({51.5f,1.7f,40.2f},.6f,0);
    look({51.5f,1.7f,40.2f},.6f,1.69f); at("held right at the eye",160,90,q1); check("its rays start at the eye",fabsf(q1[3]-c4[3])<.05f); Kind=was; L.lampCount=0;
    ID3D11RenderTargetView* v=nullptr; t.ReleaseReflections(); ProbeTracer::Reflection none; check("nothing left after release",!t.CurrentReflection(none)); (void)v;
    L.lampCount=0; if(!Detail(t)){puts("FAIL detail");++bad;} if(scale==1){cam={23,1.7f,8}; run(50); int sent=0,seen=0,last=-1;for(int i=0;i<1300;++i){bool st;t.Frame(cam,L);ProbeTracer::Reflection R{};if(t.CurrentReflection(R)&&R.slot!=last){last=R.slot;++seen;}Puddle(t,1280,720,{23,1.7f,8},.5f,0,st);sent+=st;HW.pContext->Flush();Sleep(4);} printf("  %d traces, %d seen\n",sent,seen);check("nearly every trace is seen",sent>1000&&seen>sent*9/10);}
  }
  // teleport every frame, then stop
  for(int i=0;i<60/scale;++i){cam={float(i*37%60-30),1.7f,float(i*53%60-30)};if(!t.Frame(cam,L)){++bad;break;}HW.pContext->Flush();Sleep(2);} cam={0,1.7f,0}; run(200); dump(); all(inv,nan); check("survives teleports",nan==0);
  Sleep(10); 
  }
  if(argc<2||(!full&&strcmp(argv[argc-1],"light")&&!crowd))bad+=FogTest()+ReleaseInFlight(warp?3:30,warp);
  ID3D12InfoQueue* q=nullptr; if(layer&&SUCCEEDED(d12->QueryInterface(IID_PPV_ARGS(&q)))){UINT64 n=q->GetNumStoredMessages();int shown=0,err=0;for(UINT64 i=0;i<n;++i){SIZE_T z=0;q->GetMessage(i,nullptr,&z);std::vector<char>v(z);auto*m=(D3D12_MESSAGE*)v.data();q->GetMessage(i,m,&z);if(m->Severity<=D3D12_MESSAGE_SEVERITY_WARNING){++err;if(shown++<12)printf("D3D12 %d: %s\n",m->Severity,m->pDescription);}}printf("debug layer messages (warning or worse): %d\n",err);bad+=err;}
  printf("device removed reason 0x%08X\nfailures: %d\n",(unsigned)d12->GetDeviceRemovedReason(),bad); return bad;
}
