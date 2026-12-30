#pragma once
#define NOMINMAX
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <cstdio>
#include <cstdarg>
#include <chrono>
#include <vector>
#define ECORE_API
typedef unsigned u32; typedef unsigned char u8; typedef unsigned short u16;
struct Fvector{float x,y,z;}; struct Fvector4{float x,y,z,w; void set(float a,float b,float c,float d){x=a;y=b;z=c;w=d;}};
#define PI_MUL_2 6.2831853f
#define PI 3.1415927f
template<class T> T _max(T a,T b){return a>b?a:b;}
template<class T> T _min(T a,T b){return a<b?a:b;}
template<class T> T* xr_new(){return new T();}
template<class T> void xr_delete(T*& p){delete p;p=nullptr;}
inline void Msg(const char* f,...){va_list a;va_start(a,f);vprintf(f,a);va_end(a);printf("\n");fflush(stdout);}
struct CTimer{std::chrono::steady_clock::time_point t;void Start(){t=std::chrono::steady_clock::now();}float GetElapsed_ms_f(){return std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-t).count();}};
struct D3D12PresentBridge{ID3D12Device* d;ID3D12Device* GetDevice(){return d;}};
struct CHW{ID3D11Device* pDevice;ID3D11DeviceContext* pContext;D3D12PresentBridge b;D3D12PresentBridge* PresentationBridge(){return &b;}};
extern CHW HW;
