#pragma once
#include <string>

// In-EXE runtime shader auto-patcher for scope_glass_shading.h (Classic 0.7.6 Mirror Glass option).
// Injects the exact 0.7.6 single-surface real-time VSLR mirror path behind scope_glass_deferred_control.x > 0.5
// (controlled live by r__svp_glass_style) while leaving r__svp_glass_style 0 bit-for-bit identical.
static constexpr u32 kSvpClassicMirrorShaderCrcSalt = 0x534C4D37u;

static inline bool svp_classic_mirror_patch_header(std::string& text)
{
	if (text.find("scope_glass_classic_coating_hue") != std::string::npos)
		return false;

	const size_t pos_edge = text.find("#include \"scope_glass_edge.h\"");
	const size_t pos_display = text.find("#include \"scope_glass_display.h\"");
	const size_t pos_front = text.find("scope_glass_front_surface(g);");
	if (pos_edge == std::string::npos || pos_display == std::string::npos || pos_front == std::string::npos)
		return false;
	if (!(pos_edge < pos_display && pos_display < pos_front))
		return false;

	static const char* kClassicFilmHelpers =
		"\n// [Slop-Ray] Classic 0.7.6 Mirror Glass helpers (r__svp_glass_style 1)\n"
		"float3 scope_glass_classic_film_rgb(float cosIncidence)\n"
		"{\n"
		" float ci=saturate(cosIncidence);\n"
		" const float3 a0 =float3(.007119539,.009629619,.006387995);\n"
		" const float3 a15=float3(.008003071,.008630801,.007761649);\n"
		" const float3 a30=float3(.012402306,.006061269,.012849918);\n"
		" const float3 a45=float3(.026549474,.005489650,.024435959);\n"
		" const float3 a60=float3(.072131552,.024636896,.058506852);\n"
		" const float3 a65=float3(.106109870,.046303592,.085662290);\n"
		" const float3 a70=float3(.160093307,.086766298,.131351862);\n"
		" const float3 a725=float3(.198350065,.118420432,.165153452);\n"
		" const float3 a75=float3(.247024532,.161289147,.209486443);\n"
		" const float3 a775=float3(.309094630,.219261366,.267786372);\n"
		" const float3 a80=float3(.388398287,.297584850,.344647470);\n"
		" const float3 a825=float3(.489876137,.403353437,.446247692);\n"
		" const float3 a85=float3(.619871445,.546178915,.580958348);\n"
		" const float3 a86=float3(.681601586,.616468006,.646549736);\n"
		" const float3 a87=float3(.749777033,.695751030,.720132968);\n"
		" const float3 a88=float3(.825067687,.785191755,.802746538);\n"
		" const float3 a89=float3(.908207736,.886109305,.895579981);\n"
		" if(ci>=.965925826) return lerp(a15,a0,(ci-.965925826)/(1-.965925826));\n"
		" if(ci>=.866025404) return lerp(a30,a15,(ci-.866025404)/(.965925826-.866025404));\n"
		" if(ci>=.707106781) return lerp(a45,a30,(ci-.707106781)/(.866025404-.707106781));\n"
		" if(ci>=.5) return lerp(a60,a45,(ci-.5)/(.707106781-.5));\n"
		" if(ci>=.422618262) return lerp(a65,a60,(ci-.422618262)/(.5-.422618262));\n"
		" if(ci>=.342020143) return lerp(a70,a65,(ci-.342020143)/(.422618262-.342020143));\n"
		" if(ci>=.300705800) return lerp(a725,a70,(ci-.300705800)/(.342020143-.300705800));\n"
		" if(ci>=.258819045) return lerp(a75,a725,(ci-.258819045)/(.300705800-.258819045));\n"
		" if(ci>=.216439614) return lerp(a775,a75,(ci-.216439614)/(.258819045-.216439614));\n"
		" if(ci>=.173648178) return lerp(a80,a775,(ci-.173648178)/(.216439614-.173648178));\n"
		" if(ci>=.130526192) return lerp(a825,a80,(ci-.130526192)/(.173648178-.130526192));\n"
		" if(ci>=.087155743) return lerp(a85,a825,(ci-.087155743)/(.130526192-.087155743));\n"
		" if(ci>=.069756474) return lerp(a86,a85,(ci-.069756474)/(.087155743-.069756474));\n"
		" if(ci>=.052335956) return lerp(a87,a86,(ci-.052335956)/(.069756474-.052335956));\n"
		" if(ci>=.034899497) return lerp(a88,a87,(ci-.034899497)/(.052335956-.034899497));\n"
		" if(ci>=.017452406) return lerp(a89,a88,(ci-.017452406)/(.034899497-.017452406));\n"
		" return lerp(float3(1,1,1),a89,ci/.017452406);\n"
		"}\n"
		"float3 scope_glass_classic_coating_hue(float3 sourceCoefficient,float cosIncidence)\n"
		"{\n"
		" const float3 y=float3(.2126,.7152,.0722);\n"
		" float sourceLuma=dot(max(sourceCoefficient,0),y);\n"
		" float3 spectrum=scope_glass_classic_film_rgb(cosIncidence);\n"
		" float spectralLuma=dot(spectrum,y);\n"
		" return sourceLuma>0 ? svp_lens_authored_reflectance(spectrum*(sourceLuma/max(spectralLuma,1.e-6))) : 0;\n"
		"}\n"
		"float3 scope_glass_classic_coated_direct(float3 baseColor,float metallic,float specular,float roughness,float3 N,float3 V,float3 L)\n"
		"{\n"
		" float nl=saturate(dot(N,L)),nv=saturate(dot(N,V));\n"
		" if(nl<=0 || nv<=0) return 0;\n"
		" float3 H=normalize(L+V);\n"
		" float nh=saturate(dot(N,H)),vh=saturate(dot(V,H));\n"
		" float r=clamp(roughness,scope_reference_min_roughness,1);\n"
		" float3 f0=scope_reference_f0(baseColor,specular,metallic);\n"
		" float f90=scope_reference_f90(specular,metallic);\n"
		" float3 spec=scope_reference_ggx_specular(f0,f90,r,nl,nv,nh,vh)*nl;\n"
		" return scope_glass_classic_coating_hue(spec,vh);\n"
		"}\n";

	static const char* kClassicDirectHelpers =
		"\nfloat3 scope_glass_classic_local_direct(ScopeGlassPixel g,float4 position,float4 color,float4 direction)\n"
		"{\n"
		" float3 delta=position.xyz-g.P;\n"
		" float d2=dot(delta,delta);\n"
		" if(position.w<=0 || color.w<=0 || d2<=1.e-12) return 0;\n"
		" float3 L=delta*rsqrt(d2);\n"
		" return scope_glass_classic_coated_direct(g.material.baseColor,g.material.metallic,g.material.specular,g.envRoughness,g.N,g.V,L)\n"
		"  *scope_reference_light_incident(color,direction,position.w,d2,L)*scope_glass_head_light_visibility(g.P,L,sqrt(d2));\n"
		"}\n"
		"float3 scope_glass_classic_direct(ScopeGlassPixel g)\n"
		"{\n"
		" float3 result=0;\n"
		" float sunLength2=dot(L_sun_dir_w,L_sun_dir_w);\n"
		" if(sunLength2>1.e-12)\n"
		" {\n"
		"  float3 sun=-L_sun_dir_w*rsqrt(sunLength2);\n"
		"  result+=scope_glass_classic_coated_direct(g.material.baseColor,g.material.metallic,g.material.specular,g.envRoughness,\n"
		"   g.N,g.V,sun)*L_sun_color.rgb*svp_optic_sun_visibility()*scope_glass_head_light_visibility(g.P,sun,1.e6);\n"
		" }\n"
		" result+=scope_glass_classic_local_direct(g,scope_glass_light0_position,scope_glass_light0_color,scope_glass_light0_direction);\n"
		" result+=scope_glass_classic_local_direct(g,scope_glass_light1_position,scope_glass_light1_color,scope_glass_light1_direction);\n"
		" return result*svp_lens_glint_scale();\n"
		"}\n";

	static const char* kClassicRadianceBranch =
		"\n [branch] if(scope_glass_deferred_control.x>.5)\n"
		" {\n"
		"  scope_glass_pixel_lights(g);\n"
		"  float shooter=0;\n"
		"  float lookupRoughness=svp_lens_blur_roughness(g.envRoughness);\n"
		"  float3 reflected=reflect(-g.V,g.N);\n"
		"  float3 radiance=scope_glass_reflected_radiance(g,reflected,lookupRoughness);\n"
		"  radiance=scope_glass_shooter_radiance(g,reflected,scope_glass_head_lobe(lookupRoughness),radiance,shooter);\n"
		"  float3 single,multi,diffuseWeight;\n"
		"  scope_reference_glass_specular(g.material,g.N,g.V,0,single,multi,diffuseWeight);\n"
		"  float3 frontTerm=radiance*scope_glass_classic_coating_hue(single,saturate(dot(g.N,g.V)))*svp_lens_environment_scale();\n"
		"  float3 diffuseTerm=ambient ? (multi*scope_glass_gamma_irradiance(g.N,g.hemi)*svp_lens_environment_scale()) : 0;\n"
		"  if(debug>10.5) return scope_glass_mirror_origin.w>.5 ? scope_glass_mirror_ray(g.P,reflected,0).rgb : 0;\n"
		"  if(debug>9.5) return scope_glass_vslr.w>0 ? vslr_lobe(-g.V,0,0) : 0;\n"
		"  if(debug>=6.5 && debug<9.5)\n"
		"   return debug<7.5 ? frontTerm : debug<8.5 ? 0 : diffuseTerm;\n"
		"  float shown=svp_lens_ads_visibility();\n"
		"  frontTerm*=shown;\n"
		"  float3 direct=scope_glass_classic_direct(g)*shown;\n"
		"  float3 screen=scope_glass_display(g,edge);\n"
		"  return scope_glass_resolve(screen+frontTerm+diffuseTerm*shown+direct,frontTerm+direct,shooter,edge,image);\n"
		" }\n ";

	// Insert back-to-front so earlier offsets stay valid.
	text.insert(pos_front, kClassicRadianceBranch);
	text.insert(pos_display, kClassicDirectHelpers);
	text.insert(pos_edge, kClassicFilmHelpers);
	return true;
}
