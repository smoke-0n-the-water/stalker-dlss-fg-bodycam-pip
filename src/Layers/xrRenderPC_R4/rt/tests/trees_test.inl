// Trees in the mirror: every leaf cut out by the texture (ReflectView::leaves) against as few whole triangles, 1129 x 635.
// Checks what a puddle under a forest shows, leaves tree_*.bmp, and the log lines tell the cost. Alone, for its timings.
static float Rnd(){static u32 s=7;s=s*1664525u+1013904223u;return float(s>>8)/16777216.f;}
// 400 cards of 1.6 m in a ball 3 m wide, 6 m up. every = all of them with holes, else 45 % of them solid
static void Tree(const std::vector<std::array<Fvector,3>>& cards,bool every){
  ProbeTracer::Mesh m{u32(S.positions.size()/3),0,u32(S.indices.size()),0,every}; float owed=0;
  for(const auto& k:cards){ if(!every){owed+=.45f;if(owed<.5f)continue;owed-=1;} const u16 v=u16(S.positions.size()/3-m.firstVertex);
    for(int c=0;c<4;++c){float s=c==1||c==2,t=c>1;S.positions.insert(S.positions.end(),{k[0].x+k[1].x*s+k[2].x*t,k[0].y+k[1].y*s+k[2].y*t,k[0].z+k[1].z*s+k[2].z*t});}
    for(u16 i:{0,1,2,0,2,3})S.indices.push_back(u16(v+i)); const float* p=&S.positions[size_t(m.firstVertex+v)*3]; const float a[6]={0,0,1,0,1,1},b[6]={0,0,1,1,0,1};u32 d[4];
    ProbeTracer::Detail(p,p+3,p+6,a,d);S.details.insert(S.details.end(),d,d+4);ProbeTracer::Detail(p,p+6,p+9,b,d);S.details.insert(S.details.end(),d,d+4);
    for(int i=0;i<2;++i)S.colours.push_back(ProbeTracer::TriangleColour(60,90,30,every?115:255,true)); }
  m.vertexCount=u32(S.positions.size()/3)-m.firstVertex; m.indexCount=u32(S.indices.size())-m.firstIndex; S.meshes.push_back(m); S.meshTextures.push_back(0); EndModel(); }
static void Forest(){
  S=ProbeTracer::Scene{}; Box({-120,-20,-120},{120,0,120},.5f); EndModel(); S.instances.push_back({0,{{1,0,0,0},{0,1,0,0},{0,0,1,0}}});
  std::vector<std::array<Fvector,3>> cards; const auto dir=[]{Fvector v;float l;do{v={Rnd()*2-1,Rnd()*2-1,Rnd()*2-1};l=v.x*v.x+v.y*v.y+v.z*v.z;}while(l>1||l<.01f);l=1/sqrtf(l);v.x*=l;v.y*=l;v.z*=l;return v;};
  for(int i=0;i<400;++i){Fvector c=dir(),u=dir(),w=dir(),v; float r=3*cbrtf(Rnd()); v={u.y*w.z-u.z*w.y,u.z*w.x-u.x*w.z,u.x*w.y-u.y*w.x}; float l=1.6f/_max(sqrtf(v.x*v.x+v.y*v.y+v.z*v.z),.05f); v.x*=l;v.y*=l;v.z*=l;u.x*=1.6f;u.y*=1.6f;u.z*=1.6f;
    cards.push_back({Fvector{c.x*r-(u.x+v.x)/2,6+c.y*r-(u.y+v.y)/2,c.z*r-(u.z+v.z)/2},u,v});}
  Tree(cards,false); Tree(cards,true);
  for(int z=-15;z<15;++z)for(int x=-15;x<15;++x){const float px=x*7+Rnd()*3,pz=z*7+Rnd()*3; ProbeTracer::Instance i{1,{{1,0,0,px},{0,1,0,0},{0,0,1,pz}},ProbeTracer::kLightRays}; S.instances.push_back(i); i.model=2;i.rays=ProbeTracer::kLeafRays; S.instances.push_back(i);}
  // 512 x 512, round leaves on 45 % of it; each smaller copy keeps that share
  ProbeTracer::Picture p; p.format=DXGI_FORMAT_R8G8B8A8_UNORM; p.width=p.height=512; p.mips=10; std::vector<float> a(512*512); for(int y=0;y<512;++y)for(int x=0;x<512;++x){float fx=(x%64-31.5f)/32,fy=(y%64-31.5f)/32;a[y*512+x]=fx*fx+fy*fy<.573f;}
  for(int s=512;s;s/=2){for(float v:a)p.data.insert(p.data.end(),{60,110,25,u8(v*255)}); std::vector<float> b(s/2*(s/2)); for(int y=0;y<s/2;++y)for(int x=0;x<s/2;++x)b[y*(s/2)+x]=(a[y*2*s+x*2]+a[y*2*s+x*2+1]+a[(y*2+1)*s+x*2]+a[(y*2+1)*s+x*2+1])/4; a=b;}
  Pics={p}; }
// Most walls of the game's levels are two triangles in the same place, one for each side. A puddle has to show them without holes.
static int TwinTest()
{
	S = ProbeTracer::Scene{};
	Pics.clear();
	Box({-120, -20, -120}, {120, 0, 120}, .5f);
	const size_t first = S.meshes.size();
	Box({-60, 0, 30}, {60, 60, 30.5f}, .7f); // fills all the puddle shows
	const size_t end = S.meshes.size();
	for (size_t k = first; k < end; ++k)
	{
		ProbeTracer::Mesh m = S.meshes[k];
		const u32 from = m.firstIndex;
		m.firstIndex = u32(S.indices.size());
		for (u32 i = 0; i < m.indexCount; i += 3)
		{
			for (u32 c : {0u, 2u, 1u}) { const u16 v = S.indices[from + i + c]; S.indices.push_back(v); }
			S.colours.push_back(ProbeTracer::TriangleColour(255, 0, 0, 255, false));
			S.details.insert(S.details.end(), 4, 0);
		}
		S.meshes.push_back(m);
		S.meshTextures.push_back(ProbeTracer::kNoTexture);
	}
	EndModel();
	S.instances.push_back({0, {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}});
	ProbeTracer t;
	if (!t.Create() || !t.BuildScene(S) || !Detail(t)) { puts("FAIL create"); return 1; }
	ProbeTracer::Light L{{.4f, .8f, -.45f}, {3, 3, 3}, {1, 1, 1}, true};
	const Fvector eye{1, 1.7f, 1};
	const u32 W = 1129, Hh = 635;
	ID3D11Texture2D *read = nullptr, *color = nullptr;
	for (int i = 0; i < 900; ++i)
	{
		bool st;
		ProbeTracer::Reflection r{};
		if (!t.Frame(eye, L) || !Puddle(t, W, Hh, eye, .6f, 0, st)) { puts("FAIL trace"); return 1; }
		HW.pContext->Flush();
		Sleep(4);
		if (t.CurrentReflection(r)) color = r.color;
	}
	if (!color) { puts("FAIL no result"); return 1; }
	D3D11_TEXTURE2D_DESC d;
	color->GetDesc(&d);
	d.Usage = D3D11_USAGE_STAGING; d.BindFlags = d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	HW.pDevice->CreateTexture2D(&d, nullptr, &read);
	HW.pContext->CopyResource(read, color);
	D3D11_MAPPED_SUBRESOURCE m;
	HW.pContext->Map(read, 0, D3D11_MAP_READ, 0, &m);
	int all = 0, holes = 0, wrong = 0;
	for (u32 y = 0; y < Hh; ++y)
		for (u32 x = 0; x < W; ++x)
		{
			const u16* q = (const u16*)((const u8*)m.pData + y * m.RowPitch) + x * 4;
			const float dist = H(q[3]);
			++all;
			holes += dist <= 0 || dist > 200;
			wrong += dist > 0 && dist <= 200 && H(q[0]) > 3 * H(q[1]); // the side that faces away is red
		}
	HW.pContext->Unmap(read, 0);
	read->Release();
	printf("  a wall with two faces: %d of %d mirror pixels miss it, %d show the wrong face\n", holes, all, wrong);
	const bool ok = !holes && !wrong;
	printf("%s  a wall of two faces has no holes in the mirror\n", ok ? "ok  " : "FAIL");
	return !ok;
}
static int TreesTest(){ const int twins=TwinTest();
  Forest(); ProbeTracer t; if(!t.Create()||!t.BuildScene(S)||!Detail(t)){puts("FAIL create");return 1;}
  ProbeTracer::Light L{{.4f,.8f,-.45f},{3,3,3},{1,1,1},true}; const Fvector eye{1,1.7f,1}; const u32 W=1129,Hh=635; float sky[2],edges[2]; ID3D11Texture2D* rd=nullptr;
  for(int k=0;k<4;++k){ Leaves=k&1; printf("  %s\n",Leaves?"every leaf":"whole triangles"); fflush(stdout); ProbeTracer::Reflection R{},last{}; const DWORD from=GetTickCount();
    while(GetTickCount()-from<7000){bool st; if(!t.Frame(eye,L)||!Puddle(t,W,Hh,eye,k<2?.9f:.25f,0,st)){puts("FAIL trace");return 1;} HW.pContext->Flush();Sleep(4); if(t.CurrentReflection(R))last=R;}
    if(!last.color){puts("FAIL no result");return 1;}
    D3D11_TEXTURE2D_DESC d; last.color->GetDesc(&d); if(!rd){d.Usage=D3D11_USAGE_STAGING;d.BindFlags=d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;HW.pDevice->CreateTexture2D(&d,nullptr,&rd);} HW.pContext->CopyResource(rd,last.color);
    D3D11_MAPPED_SUBRESOURCE m; HW.pContext->Map(rd,0,D3D11_MAP_READ,0,&m); std::vector<u8> bmp(W*Hh*4); int n=0,open=0,edge=0;
    for(u32 y=0;y<Hh;++y){bool was=false;for(u32 x=0;x<W;++x){const u16* q=(const u16*)((const u8*)m.pData+y*m.RowPitch)+x*4;const float dist=H(q[3]);const bool s=dist>1500; if(dist>0){++n;open+=s;edge+=x&&s!=was;}was=s;for(int c=0;c<3;++c)bmp[(y*W+x)*4+c]=s?u8(200-c*50):u8(255*powf(_min(1.f,H(q[2-c])),1/2.2f));}}
    HW.pContext->Unmap(rd,0); char name[32]; sprintf_s(name,"tree_%d.bmp",k); FILE* f=nullptr; fopen_s(&f,name,"wb"); BITMAPFILEHEADER h{0x4D42,DWORD(54+bmp.size()),0,0,54}; BITMAPINFOHEADER b{40,LONG(W),-LONG(Hh),1,32,0}; fwrite(&h,14,1,f);fwrite(&b,40,1,f);fwrite(bmp.data(),bmp.size(),1,f);fclose(f);
    printf("  sky in %.1f %% of the puddle, %d edges\n",100.f*open/n,edge); if(k<2){sky[k]=float(open)/n;edges[k]=float(edge);} }
  Leaves=true; if(rd)rd->Release(); int bad=0; const auto check=[&](const char* w,bool ok){printf("%s  %s\n",ok?"ok  ":"FAIL",w);bad+=!ok;};
  check("leaves have fine edges",edges[1]>edges[0]*2); check("a crown hides about as much sky either way",fabsf(sky[0]-sky[1])<.15f); return bad+twins; }
