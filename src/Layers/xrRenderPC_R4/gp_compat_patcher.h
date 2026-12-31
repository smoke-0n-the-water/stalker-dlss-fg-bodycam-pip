#pragma once
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

// Universal runtime shader compatibility auto-patcher for Glossy Puddles Overhaul (all versions)
// and Convergence (current & future versions).
//
// Operates purely in memory during HLSL compilation (never modifies files on disk):
//   1. deffer_impl_flat.ps:
//      If the shader does not already output temporal motion vectors (O.velocity / ssfx_mv_calc),
//      injects `#include "screenspace_mvectors.h"` and `O.velocity = ssfx_mv_calc(I.vel_curr, I.vel_prev, 0, 0);`
//      before `return O;` so DLSS / FSR3 / Frame Generation work cleanly with any terrain/puddle mod.
//   2. gp_debris* and gp_leaf* pixel shaders & included headers:
//      If the shader defines `main(...)` and does not already declare `scope_reference_particle_transfer`,
//      injects `#include "scope_reference_particle_transfer.h"` and clamps negative RGB on SV_Target0
//      during PiP reference particle replay so debris, duckweed, scum, and falling leaves render
//      correctly inside 3D PiP scopes across every version of Glossy Puddles and Convergence.
//
// Text-only, no engine types, so standalone test harnesses can include and verify it directly.
namespace
{
inline bool gpc_is_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
inline bool gpc_is_hws(char c) { return c == ' ' || c == '\t'; }
inline bool gpc_is_ident(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
inline bool gpc_is_ident_start(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

inline std::string gpc_strip_basename(const char* name)
{
	if (!name) return {};
	const char* start = name;
	for (const char* p = name; *p; ++p)
		if (*p == '/' || *p == '\\') start = p + 1;
	const char* end = start;
	while (*end && *end != '(' && *end != '@') ++end;
	std::string out(start, static_cast<size_t>(end - start));
	for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return out;
}

inline bool gpc_starts_with(const std::string& s, const char* prefix)
{
	const size_t n = std::strlen(prefix);
	return s.size() >= n && s.compare(0, n, prefix) == 0;
}

inline bool gpc_ends_with(const std::string& s, const char* suffix)
{
	const size_t n = std::strlen(suffix);
	return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

inline bool gpc_is_mv_ps(const char* shaderName)
{
	const std::string base = gpc_strip_basename(shaderName);
	return base == "deffer_impl_flat" || base == "deffer_impl_flat.ps";
}

inline bool gpc_is_pip_ps(const char* shaderName)
{
	const std::string base = gpc_strip_basename(shaderName);
	if (gpc_ends_with(base, ".vs")) return false;
	return gpc_starts_with(base, "gp_debris") || gpc_starts_with(base, "gp_leaf");
}

inline bool gpc_is_pip_include(const char* fileName)
{
	const std::string base = gpc_strip_basename(fileName);
	if (gpc_ends_with(base, ".vs")) return false;
	return gpc_starts_with(base, "gp_debris") || gpc_starts_with(base, "gp_leaf");
}

// Produces a same-length copy of `text` where comments (`//...` and `/*...*/`) and string literals
// are replaced with spaces (preserving newlines) so token scanning never matches commented-out code.
inline std::string gpc_mask_comments(const std::string& text)
{
	std::string out = text;
	const size_t n = out.size();
	size_t i = 0;
	while (i < n)
	{
		if (out[i] == '/' && i + 1 < n && out[i + 1] == '/')
		{
			out[i] = ' ';
			out[i + 1] = ' ';
			i += 2;
			while (i < n && out[i] != '\n' && out[i] != '\r')
				out[i++] = ' ';
		}
		else if (out[i] == '/' && i + 1 < n && out[i + 1] == '*')
		{
			out[i] = ' ';
			out[i + 1] = ' ';
			i += 2;
			while (i < n)
			{
				if (out[i] == '*' && i + 1 < n && out[i + 1] == '/')
				{
					out[i] = ' ';
					out[i + 1] = ' ';
					i += 2;
					break;
				}
				if (out[i] != '\n' && out[i] != '\r') out[i] = ' ';
				++i;
			}
		}
		else if (out[i] == '"')
		{
			out[i++] = ' ';
			while (i < n && out[i] != '"')
			{
				if (out[i] == '\\' && i + 1 < n)
				{
					out[i] = ' ';
					if (out[i + 1] != '\n' && out[i + 1] != '\r') out[i + 1] = ' ';
					i += 2;
				}
				else
				{
					if (out[i] != '\n' && out[i] != '\r') out[i] = ' ';
					++i;
				}
			}
			if (i < n && out[i] == '"') out[i++] = ' ';
		}
		else
		{
			++i;
		}
	}
	return out;
}

inline size_t gpc_skip_ws(const std::string& s, size_t i)
{
	while (i < s.size() && gpc_is_ws(s[i])) ++i;
	return i;
}

inline size_t gpc_skip_ws_back(const std::string& s, size_t i)
{
	while (i > 0 && gpc_is_ws(s[i - 1])) --i;
	return i;
}

inline bool gpc_match_word_at(const std::string& s, size_t i, const char* word)
{
	const size_t len = std::strlen(word);
	if (i + len > s.size() || s.compare(i, len, word) != 0) return false;
	if (i > 0 && gpc_is_ident(s[i - 1])) return false;
	if (i + len < s.size() && gpc_is_ident(s[i + len])) return false;
	return true;
}

inline std::string gpc_read_ident(const std::string& s, size_t& i)
{
	if (i >= s.size() || !gpc_is_ident_start(s[i])) return {};
	const size_t start = i;
	while (i < s.size() && gpc_is_ident(s[i])) ++i;
	return s.substr(start, i - start);
}

inline std::string gpc_read_ident_before(const std::string& s, size_t endPos, size_t* outStart = nullptr)
{
	size_t e = gpc_skip_ws_back(s, endPos);
	size_t b = e;
	while (b > 0 && gpc_is_ident(s[b - 1])) --b;
	if (b == e || !gpc_is_ident_start(s[b])) return {};
	if (outStart) *outStart = b;
	return s.substr(b, e - b);
}

// Finds the matching `}` for the `{` at `openBrace`, operating on the comment-masked string `m`.
inline size_t gpc_find_matching_brace(const std::string& m, size_t openBrace)
{
	if (openBrace >= m.size() || m[openBrace] != '{') return std::string::npos;
	int depth = 0;
	for (size_t i = openBrace; i < m.size(); ++i)
	{
		if (m[i] == '{') ++depth;
		else if (m[i] == '}')
		{
			if (--depth == 0) return i;
		}
	}
	return std::string::npos;
}

// Locates the `main(...)` function body in comment-masked `m`.
// Handles `#ifdef ... main(...) #else ... main(...) #endif { ... }` cleanly by finding the
// `{` that opens the body of `main`.
struct GpcMainInfo
{
	bool found = false;
	std::string returnType;
	std::string firstParamName;
	std::string semantic;
	size_t bodyOpen = std::string::npos;
	size_t bodyClose = std::string::npos;
};

inline GpcMainInfo gpc_find_main(const std::string& m)
{
	GpcMainInfo info;
	size_t pos = 0;
	while ((pos = m.find("main", pos)) != std::string::npos)
	{
		if (!gpc_match_word_at(m, pos, "main"))
		{
			pos += 4;
			continue;
		}
		const std::string retType = gpc_read_ident_before(m, pos);
		if (retType.empty() || retType == "return")
		{
			pos += 4;
			continue;
		}
		size_t p = gpc_skip_ws(m, pos + 4);
		if (p >= m.size() || m[p] != '(')
		{
			pos += 4;
			continue;
		}
		// Find matching ')'
		int pdepth = 0;
		size_t closeParen = std::string::npos;
		for (size_t i = p; i < m.size(); ++i)
		{
			if (m[i] == '(') ++pdepth;
			else if (m[i] == ')')
			{
				if (--pdepth == 0) { closeParen = i; break; }
			}
		}
		if (closeParen == std::string::npos)
		{
			pos += 4;
			continue;
		}

		// Extract first parameter identifier name (e.g. `p_bumped I` -> `I`)
		std::string paramName;
		{
			size_t q = gpc_skip_ws(m, p + 1);
			// Skip optional modifiers like `in`, `out`, `inout`
			std::string tok1 = gpc_read_ident(m, q);
			if (tok1 == "in" || tok1 == "out" || tok1 == "inout")
			{
				q = gpc_skip_ws(m, q);
				tok1 = gpc_read_ident(m, q);
			}
			q = gpc_skip_ws(m, q);
			paramName = gpc_read_ident(m, q);
		}

		// Scan after `)` for optional `: SEMANTIC` and `{` (skipping preprocessor directives like `#else ... #endif`)
		size_t q = closeParen + 1;
		std::string sem;
		size_t brace = std::string::npos;
		while (q < m.size())
		{
			q = gpc_skip_ws(m, q);
			if (q >= m.size()) break;
			if (m[q] == '{')
			{
				brace = q;
				break;
			}
			if (m[q] == ';') break; // forward declaration, not definition
			if (m[q] == ':')
			{
				q = gpc_skip_ws(m, q + 1);
				sem = gpc_read_ident(m, q);
				continue;
			}
			if (m[q] == '#')
			{
				// Skip preprocessor line (e.g. `#else`, `#endif` between `#ifdef USE_4_BUMP` signatures)
				while (q < m.size() && m[q] != '\n') ++q;
				continue;
			}
			// If we encounter an alternate `#else` branch signature before `{`, skip tokens until `{`
			if (gpc_is_ident_start(m[q]))
			{
				gpc_read_ident(m, q);
				continue;
			}
			if (m[q] == '(')
			{
				int d = 0;
				while (q < m.size())
				{
					if (m[q] == '(') ++d;
					else if (m[q] == ')') { if (--d == 0) { ++q; break; } }
					++q;
				}
				continue;
			}
			break;
		}

		if (brace != std::string::npos)
		{
			const size_t closeBrace = gpc_find_matching_brace(m, brace);
			if (closeBrace != std::string::npos)
			{
				info.found = true;
				info.returnType = retType;
				info.firstParamName = paramName;
				info.semantic = sem;
				info.bodyOpen = brace;
				info.bodyClose = closeBrace;
				return info;
			}
		}
		pos += 4;
	}
	return info;
}

// Finds the member field name with semantic `SV_Target0` or `SV_Target` inside `struct <structName> { ... };`.
inline std::string gpc_find_struct_sv_target0_field(const std::string& m, const std::string& structName)
{
	if (structName.empty()) return {};
	size_t pos = 0;
	while ((pos = m.find("struct", pos)) != std::string::npos)
	{
		if (!gpc_match_word_at(m, pos, "struct")) { pos += 6; continue; }
		size_t p = gpc_skip_ws(m, pos + 6);
		const std::string name = gpc_read_ident(m, p);
		if (name != structName) { pos += 6; continue; }
		p = gpc_skip_ws(m, p);
		if (p >= m.size() || m[p] != '{') { pos += 6; continue; }
		const size_t closeBrace = gpc_find_matching_brace(m, p);
		if (closeBrace == std::string::npos) return {};

		// Parse member declarations separated by `;`
		size_t cur = p + 1;
		while (cur < closeBrace)
		{
			size_t semi = m.find(';', cur);
			if (semi == std::string::npos || semi > closeBrace) break;
			size_t colon = m.find(':', cur);
			if (colon != std::string::npos && colon < semi)
			{
				size_t sp = gpc_skip_ws(m, colon + 1);
				std::string sem = gpc_read_ident(m, sp);
				std::string semLower = sem;
				for (char& c : semLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				if (semLower == "sv_target0" || semLower == "sv_target" || semLower == "color0" || semLower == "color")
				{
					const std::string field = gpc_read_ident_before(m, colon);
					if (!field.empty()) return field;
				}
			}
			cur = semi + 1;
		}
		return {};
	}
	return {};
}

// Finds line-start offset for a position in `text` (so injected statements keep indentation cleanly).
inline size_t gpc_line_start(const std::string& text, size_t pos)
{
	size_t ls = pos;
	while (ls > 0 && text[ls - 1] != '\n') --ls;
	return ls;
}

inline std::string gpc_line_indent(const std::string& text, size_t ls)
{
	size_t p = ls;
	while (p < text.size() && gpc_is_hws(text[p])) ++p;
	return text.substr(ls, p - ls);
}

// Patch 1: Universal DLSS / FSR3 / FG temporal motion vector injection for deffer_impl_flat.ps.
inline bool gpc_patch_deffer_mv(std::string& text)
{
	const std::string masked = gpc_mask_comments(text);
	if (masked.find("ssfx_mv_calc") != std::string::npos || masked.find(".velocity") != std::string::npos)
		return false;

	const GpcMainInfo mainInfo = gpc_find_main(masked);
	if (!mainInfo.found || mainInfo.returnType != "f_deffer")
		return false;

	const std::string param = mainInfo.firstParamName.empty() ? "I" : mainInfo.firstParamName;

	// Collect all `return <ident>;` inside main()
	struct RetHit { size_t retPos; std::string varName; };
	std::vector<RetHit> rets;
	for (size_t pos = mainInfo.bodyOpen + 1; pos < mainInfo.bodyClose; )
	{
		pos = masked.find("return", pos);
		if (pos == std::string::npos || pos >= mainInfo.bodyClose) break;
		if (!gpc_match_word_at(masked, pos, "return")) { pos += 6; continue; }
		size_t p = gpc_skip_ws(masked, pos + 6);
		const std::string var = gpc_read_ident(masked, p);
		p = gpc_skip_ws(masked, p);
		if (!var.empty() && p < mainInfo.bodyClose && masked[p] == ';')
			rets.push_back({ pos, var });
		pos += 6;
	}
	if (rets.empty()) return false;

	const char* eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
	std::string out = text;

	// Apply return injections in reverse offset order so earlier offsets stay valid
	for (size_t idx = rets.size(); idx-- > 0; )
	{
		const size_t ls = gpc_line_start(out, rets[idx].retPos);
		const std::string indent = gpc_line_indent(out, ls);
		const std::string inject = indent + rets[idx].varName
			+ ".velocity = ssfx_mv_calc(" + param + ".vel_curr, " + param + ".vel_prev, 0, 0); // [GP Compat]" + eol;
		out.insert(ls, inject);
	}

	// Inject `#include "screenspace_mvectors.h"` after `#include "common.h"` if not already included
	if (out.find("screenspace_mvectors.h") == std::string::npos)
	{
		size_t incPos = out.find("#include \"common.h\"");
		if (incPos == std::string::npos) incPos = out.find("#include\"common.h\"");
		if (incPos != std::string::npos)
		{
			size_t lineEnd = out.find('\n', incPos);
			size_t insertAt = (lineEnd == std::string::npos) ? out.size() : lineEnd + 1;
			std::string incLine = std::string("#include \"screenspace_mvectors.h\"") + eol;
			if (lineEnd == std::string::npos) incLine = std::string(eol) + incLine;
			out.insert(insertAt, incLine);
		}
		else
		{
			out.insert(0, std::string("#include \"screenspace_mvectors.h\"") + eol);
		}
	}

	text.swap(out);
	return true;
}

// Patch 2: Universal PiP Scope particle transfer guard for gp_debris* and gp_leaf* shaders/headers.
inline bool gpc_patch_pip_particle(std::string& text)
{
	if (text.find("scope_reference_particle_transfer") != std::string::npos)
		return false;

	const std::string masked = gpc_mask_comments(text);
	const GpcMainInfo mainInfo = gpc_find_main(masked);
	if (!mainInfo.found)
		return false;

	const char* eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";

	// Case 1: struct return type (e.g. gpd_leaf_out, gpd_mat_out, gpd_scum_out, gpl_out, or any future struct)
	if (mainInfo.returnType != "float4" && mainInfo.returnType != "half4")
	{
		const std::string colorField = gpc_find_struct_sv_target0_field(masked, mainInfo.returnType);
		if (colorField.empty())
			return false;

		struct RetHit { size_t retPos; std::string varName; };
		std::vector<RetHit> rets;
		for (size_t pos = mainInfo.bodyOpen + 1; pos < mainInfo.bodyClose; )
		{
			pos = masked.find("return", pos);
			if (pos == std::string::npos || pos >= mainInfo.bodyClose) break;
			if (!gpc_match_word_at(masked, pos, "return")) { pos += 6; continue; }
			size_t p = gpc_skip_ws(masked, pos + 6);
			const std::string var = gpc_read_ident(masked, p);
			p = gpc_skip_ws(masked, p);
			if (!var.empty() && p < mainInfo.bodyClose && masked[p] == ';')
				rets.push_back({ pos, var });
			pos += 6;
		}
		if (rets.empty()) return false;

		std::string out = text;
		for (size_t idx = rets.size(); idx-- > 0; )
		{
			const size_t ls = gpc_line_start(out, rets[idx].retPos);
			const std::string indent = gpc_line_indent(out, ls);
			const std::string ref = rets[idx].varName + "." + colorField + ".rgb";
			const std::string inject = indent + ref + " = lerp(" + ref + ", max(" + ref
				+ ", 0), step(0.5, scope_reference_particle_transfer.x)); // [GP Compat]" + eol;
			out.insert(ls, inject);
		}
		out.insert(0, std::string("#include \"scope_reference_particle_transfer.h\"") + eol);
		text.swap(out);
		return true;
	}

	// Case 2: direct float4/half4 main(...) : SV_Target / SV_Target0 (older Glossy Puddles versions)
	struct RetSpan { size_t exprStart; size_t semiPos; };
	std::vector<RetSpan> rets;
	for (size_t pos = mainInfo.bodyOpen + 1; pos < mainInfo.bodyClose; )
	{
		pos = masked.find("return", pos);
		if (pos == std::string::npos || pos >= mainInfo.bodyClose) break;
		if (!gpc_match_word_at(masked, pos, "return")) { pos += 6; continue; }
		size_t exprStart = gpc_skip_ws(masked, pos + 6);
		size_t semi = masked.find(';', exprStart);
		if (semi != std::string::npos && semi < mainInfo.bodyClose && semi > exprStart)
			rets.push_back({ exprStart, semi });
		pos += 6;
	}
	if (rets.empty()) return false;

	std::string out = text;
	for (size_t idx = rets.size(); idx-- > 0; )
	{
		out.insert(rets[idx].semiPos, ")");
		out.insert(rets[idx].exprStart, "_gpc_pip_clamp(");
	}
	std::string header = std::string("#include \"scope_reference_particle_transfer.h\"") + eol
		+ "float4 _gpc_pip_clamp(float4 c) { c.rgb = lerp(c.rgb, max(c.rgb, 0), step(0.5, scope_reference_particle_transfer.x)); return c; }" + eol;
	out.insert(0, header);
	text.swap(out);
	return true;
}

// ============================================================================
// Universal Atmospherics 2.69 / Hotfix 2 / Hotfix 3 <-> Convergence Runtime Bridge
// ============================================================================
// Automatically resolves shader ABI mismatches between Atmospherics 2.69 (base, HF2, HF3+)
// and mods that override terrain/SSR/water headers (such as Convergence / Glossy Puddles):
//   1. Virtual `atmos_frame.h` fallback when missing on disk (Atmos 2.69 base + Convergence).
//   2. `pbr_brdf_terrain.h`:
//      - On Atmos 2.69 HF3+ (`atmos_wet_tune.h` present) when a mod overrides `pbr_brdf_terrain.h`
//        with a 3-param `obj_film`, injects `#include "atmos_wet_tune.h"`, upgrades `obj_film_flat`,
//        and adds HF3's full 4-param `obj_film(N, V, z, N_geo)` inside the include guard.
//      - On Atmos 2.69 base (`atmos_object_wet.h` absent) when a mod references `g_obj_film`,
//        provides `g_obj_film` + `obj_wet_setup(...)` fallbacks so both terrain and SSR gloss compile.
//   3. `pbr_terrain_pseudo.h`:
//      - On Atmos 2.69 base when `pbr_brdf_terrain.h` requires HF2+ terrain helpers, injects
//        `TERRAIN_GLOSS_REMAP`, `terrain_pseudo_albedo_inv`, `terrain_cover_load`, etc. before `#endif`.
//   4. `screenspace_reflections.h`:
//      - On Atmos 2.69 HF3+ upgrades Convergence/HF2's `rain_params.y` object-film term to `atmos_wet_film_drive()`.
//   5. `ssfx_water.ps`:
//      - Fixes the Atmos 2.69 / HF2 / Convergence `#else` low-water-quality `float2 tc_parallax` bug
//        (upgraded to HF3's `float3 tc_parallax`).

inline const char* gpc_atmos_virtual_include(const char* fileName)
{
	if (gpc_strip_basename(fileName) == "atmos_frame.h")
	{
		return
			"#ifndef ATMOS_FRAME_H\n"
			"#define ATMOS_FRAME_H\n"
			"uniform float4 ssfx_timedelta;\n"
			"uint atmos_frame() { return uint(ssfx_timedelta.y); }\n"
			"#endif\n";
	}
	return nullptr;
}

inline bool gpc_patch_atmos_pbr_terrain(std::string& text, bool hasWetTune, bool hasObjWet)
{
	bool changed = false;
	const std::string eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";

	// HF3+ bridge: upgrade 3-param obj_film override (e.g. Convergence) to full HF3 4-param obj_film + WT_WD_SLOPE.
	if (hasWetTune &&
		text.find("TerrainFilm obj_film(float3 N, float3 V, float z)") != std::string::npos &&
		text.find("obj_film(float3 N, float3 V, float z, float3") == std::string::npos)
	{
		if (text.find("\"atmos_wet_tune.h\"") == std::string::npos)
		{
			const size_t incPos = text.find("#include \"pbr_terrain_pseudo.h\"");
			if (incPos != std::string::npos)
			{
				const size_t lineEnd = text.find('\n', incPos);
				const size_t ins = (lineEnd != std::string::npos) ? (lineEnd + 1) : text.size();
				text.insert(ins, std::string("#include \"atmos_wet_tune.h\" // [Atmos Compat]") + eol);
			}
		}

		const std::string oldFlat = "return smoothstep(0.75f, 0.92f, dot(N, m_inv_V._m10_m11_m12));";
		const size_t flatPos = text.find(oldFlat);
		if (flatPos != std::string::npos)
		{
			const std::string newFlat =
				"float lo = lerp(0.75f, 0.32f, saturate(WT_WD_SLOPE));" + eol +
				"    float hi = lerp(0.92f, 0.68f, saturate(WT_WD_SLOPE));" + eol +
				"    return smoothstep(lo, hi, dot(N, m_inv_V._m10_m11_m12)); // [Atmos Compat]";
			text.replace(flatPos, oldFlat.size(), newFlat);
		}

		const size_t guardEnd = text.rfind("#endif");
		const size_t insPos = (guardEnd != std::string::npos) ? guardEnd : text.size();
		const std::string hf3Overload =
			eol +
			"// [Atmos Compat] HF3+ 4-parameter obj_film overload preserving Convergence G_PUDDLES_* overrides" + eol +
			"TerrainFilm obj_film(float3 N, float3 V, float z, float3 N_geo)" + eol +
			"{" + eol +
			"    float3      up_v       = m_inv_V._m10_m11_m12;" + eol +
			"    float       ndu        = dot(N, up_v);" + eol +
			"    float       flatness   = smoothstep(0.75f, 0.92f, ndu);" + eol +
			"    float       slope_thin = lerp(0.86f, 1.0f, flatness);" + eol +
			"    float       amt        = WATER_FILM_OBJ_AMOUNT * atmos_wet_film_drive() * g_obj_film * slope_thin;" + eol +
			"    float2      wxz        = terrain_world_xz(V, z);" + eol +
			"    float       d_flat     = water_depth(wxz, 0.5f, 0.0f, amt);" + eol +
			"    float       n_sl       = 0.6f * terrain_vnoise(wxz * 0.75f) + 0.4f * terrain_vnoise(wxz * 2.3f);" + eol +
			"    float       d_slope    = amt * 1.35f + (n_sl - 0.5f) * WATER_FILM_PATCH - 0.18f - 1.5f * (1.0f - saturate(amt * 2.5f));" + eol +
			"    float       d_eff      = lerp(d_slope, d_flat, flatness);" + eol +
			"    TerrainFilm F          = terrain_film_at(N, V, z, 0.0f, d_eff, 0.5f, 0.0f);" + eol +
			"    if (flatness < 0.999f)" + eol +
			"    {" + eol +
			"        float  pool   = smoothstep(0.50f, 1.05f, d_eff);" + eol +
			"        float  s_sl   = lerp(0.38f, 0.80f, pool);" + eol +
			"        F.s           = lerp(s_sl, F.s, flatness);" + eol +
			"        float3 n_lvl  = normalize(lerp(N_geo, up_v, flatness));" + eol +
			"        F.n           = normalize(lerp(N, n_lvl, F.s));" + eol +
			"        float  r1     = (1.0f - F.s) * (1.0f - F.s);" + eol +
			"        float  a      = WATER_FILM_ROUGH * (1.25f - 0.75f * smoothstep(0.0f, 0.90f, d_eff));" + eol +
			"        float  r_sl   = lerp(clamp(WT_WD_ROUGH * 0.45f, 0.11f, 0.20f), 0.085f, pool);" + eol +
			"        F.rough       = lerp(min(a, r_sl), F.rough, flatness);" + eol +
			"        float  ry     = dot(reflect(-V, F.n), up_v);" + eol +
			"        float  oc     = (ry > 0.0f) ? ry / (ry + 0.28f * r1 + 1e-4f) : 0.0f;" + eol +
			"        F.occ         = lerp(oc, F.occ, flatness);" + eol +
			"        float  nv_f   = max(1e-5f, saturate(dot(F.n, V)));" + eol +
			"        float2 AB     = GGXEnvironmentBRDFScaleBias(nv_f, F.rough);" + eol +
			"        float  f90    = lerp(1.0f - 0.35f * r1, 1.0f, flatness);" + eol +
			"        F.c           = smoothstep(-0.10f, 0.38f, d_eff) * smoothstep(0.22f, 0.62f, ndu);" + eol +
			"        F.w           = F.c * (TERRAIN_FILM_F0 * AB.x + AB.y * f90);" + eol +
			"    }" + eol +
			"    float up = obj_film_flat(N);" + eol +
			"    F.c *= up;" + eol +
			"    F.w *= up;" + eol +
			"    return F;" + eol +
			"}" + eol;
		text.insert(insPos, hf3Overload);
		changed = true;
	}

	// Atmos 2.69 base bridge: when atmos_object_wet.h is absent, supply g_obj_film + obj_wet_setup no-op.
	if (!hasObjWet && text.find("g_obj_film") != std::string::npos &&
		text.find("static float g_obj_film") == std::string::npos)
	{
		const size_t incPos = text.find("#include \"pbr_terrain_pseudo.h\"");
		const size_t lineEnd = (incPos != std::string::npos) ? text.find('\n', incPos) : std::string::npos;
		const size_t ins = (lineEnd != std::string::npos) ? (lineEnd + 1) : 0;
		const std::string fallback =
			"// [Atmos Compat] Fallback object-wetness stubs for Atmos 2.69 base" + eol +
			"static float g_obj_film = 0.0f;" + eol +
			"void obj_wet_setup(float gloss, float z) {}" + eol;
		text.insert(ins, fallback);
		changed = true;
	}

	return changed;
}

inline bool gpc_patch_atmos_pseudo_terrain(std::string& text)
{
	if (text.find("terrain_cover_load(") != std::string::npos)
		return false;
	const std::string eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
	const size_t guardEnd = text.rfind("#endif");
	const size_t insPos = (guardEnd != std::string::npos) ? guardEnd : text.size();

	std::string helpers = eol + "// [Atmos Compat] HF2+ terrain helpers for Atmos 2.69 base" + eol;
	if (text.find("TERRAIN_GLOSS_REMAP") == std::string::npos)
		helpers += "#ifndef TERRAIN_GLOSS_REMAP" + eol + "#define TERRAIN_GLOSS_REMAP 0.447f" + eol + "#endif" + eol;
	if (text.find("terrain_pseudo_albedo_inv(") == std::string::npos)
	{
		helpers +=
			"float3 terrain_pseudo_albedo_inv(float3 a) {" + eol +
			"    float3 x = a;" + eol +
			"    [unroll] for (int i = 0; i < 3; i++) x = saturate(x + a - terrain_pseudo_albedo(x));" + eol +
			"    return x;" + eol +
			"}" + eol;
	}
	helpers +=
		"float3 terrain_level_put(float3 c, float level, float kind, float noise) {" + eol +
		"    uint  v = min((uint)floor(saturate(level) * 15.0f + noise), 15u);" + eol +
		"    uint  s = min((uint)floor(max(kind, 0.0f) + noise * 0.998f + 0.001f), 3u);" + eol +
		"    uint  r = (uint)round(saturate(c.r) * 255.0f);" + eol +
		"    int   u = (int)((r & ~3u) | s);" + eol +
		"    int   e = (int)r - u;" + eol +
		"    u += (e > 2 && u <= 251) ? 4 : (e < -2 && u >= 4) ? -4 : 0;" + eol +
		"    c.r = (float)u / 255.0f;" + eol +
		"    uint2 k = (uint2)round(saturate(c.gb) * 255.0f);" + eol +
		"    int2  t = int2((k & ~3u) | uint2(v & 3u, v >> 2));" + eol +
		"    int2  d = int2(k) - t;" + eol +
		"    t += int2((d.x > 2 && t.x <= 251) ? 4 : (d.x < -2 && t.x >= 4) ? -4 : 0," + eol +
		"              (d.y > 2 && t.y <= 251) ? 4 : (d.y < -2 && t.y >= 4) ? -4 : 0);" + eol +
		"    return float3(c.r, float2(t) / 255.0f);" + eol +
		"}" + eol +
		"uint terrain_kind_load(float3 c) { return (uint)round(saturate(c.r) * 255.0f) & 3u; }" + eol +
		"float terrain_soak_load(float3 c) { return saturate(1.0f - 0.5f * (float)terrain_kind_load(c)); }" + eol +
		"bool terrain_is_litter(float3 c) { return terrain_kind_load(c) == 3u; }" + eol +
		"float terrain_kind(float3 avg_srgb) { float3 a = pow(max(avg_srgb, 1e-3f), 2.2f); float lum = dot(a, float3(0.2125f, 0.7154f, 0.0721f)); if (2.0f * a.g > 1.043f * (a.r + a.b)) return 3.0f; return floor(2.5f - 2.0f * smoothstep(0.12f, 0.20f, lum)); }" + eol +
		"float terrain_level_kind(float level, float kind) { return (level + 0.5f * saturate(kind - 2.0f)) / 1.5f; }" + eol +
		"float terrain_level_load(float3 c) { uint2 k = (uint2)round(saturate(c.gb) * 255.0f) & 3u; return (float)(k.x | (k.y << 2)) / 10.0f; }" + eol +
		"bool terrain_no_water(float3 c) { uint3 k = (uint3)round(saturate(c) * 255.0f) & 3u; return k.x == 2u && k.y == 3u && k.z == 3u; }" + eol +
		"float terrain_gap(float3 c) { return saturate(1.0f - terrain_level_load(c) + 0.5f * saturate((float)terrain_kind_load(c) - 2.0f)); }" + eol +
		"float terrain_soak_amount(float3 c) { return max(terrain_soak_load(c), 0.7f * terrain_gap(c)); }" + eol +
		"float terrain_gap_occ(float3 c) { return 0.35f + 0.65f * smoothstep(0.0f, 0.7f, 1.0f - terrain_gap(c)); }" + eol +
		"float terrain_puddle_keep(float x, float water, float noise) { bool full; return terrain_puddle_put(x, water, noise, full); }" + eol +
		"float terrain_share_enc(float s) { return sqrt(sqrt(saturate(s))); }" + eol +
		"float terrain_cover_clear(float y) { return f16tof32(terrain_half_lsb(f32tof16(y), 0u, 4u)); }" + eol +
		"float terrain_cover_put(float y, float cover, float noise) { uint c = min((uint)floor(saturate(cover) * 7.0f + saturate(noise) * 0.998f + 0.001f), 7u); return f16tof32(terrain_half_lsb(f32tof16(y), 8u | c, 4u)); }" + eol +
		"float terrain_cover_load(float2 n) { uint b = f32tof16(n.y) & 15u; return ((b & 8u) != 0u) ? (float)(b & 7u) / 7.0f : 1.0f; }" + eol;

	text.insert(insPos, helpers);
	return true;
}

inline bool gpc_patch_atmos_ssr(std::string& text, bool hasWetTune)
{
	if (!hasWetTune) return false;
	const std::string target = "WATER_FILM_OBJ_AMOUNT * rain_params.y * 2.5f";
	const size_t pos = text.find(target);
	if (pos == std::string::npos) return false;
	const std::string eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
	text.replace(pos, target.size(), "WATER_FILM_OBJ_AMOUNT * atmos_wet_film_drive() * 2.5f");
	if (text.find("\"atmos_wet_tune.h\"") == std::string::npos)
	{
		const size_t incPos = text.find("#include \"atmos_frame.h\"");
		const size_t lineEnd = (incPos != std::string::npos) ? text.find('\n', incPos) : std::string::npos;
		const size_t ins = (lineEnd != std::string::npos) ? (lineEnd + 1) : 0;
		text.insert(ins, std::string("#include \"atmos_wet_tune.h\" // [Atmos Compat]") + eol);
	}
	return true;
}

inline bool gpc_patch_atmos_water(std::string& text)
{
	const std::string oldExpr = "float2 tc_parallax = (w_tc * 0.5 / ssfx_water.w) + (ssfx_wind_anim.ww * float2(0.065f, 0.445f) * TimeSpeed);";
	const size_t pos = text.find(oldExpr);
	if (pos == std::string::npos) return false;
	const std::string eol = (text.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
	const std::string fixed =
		"float2 tc_p = (w_tc * 0.5 / ssfx_water.w) + (ssfx_wind_anim.ww * float2(0.065f, 0.445f) * TimeSpeed);" + eol +
		"\tfloat3 tc_parallax = float3(tc_p, s_water_height2.SampleLevel(smp_base, tc_p * 0.75f, 0).z); // [Atmos Compat]";
	text.replace(pos, oldExpr.size(), fixed);
	return true;
}

inline bool gpc_is_water_ps(const char* shaderName)
{
	const std::string base = gpc_strip_basename(shaderName);
	return base == "ssfx_water" || base == "ssfx_water.ps";
}
}

// Engine-side Atmospherics 2.69 / HF2 / HF3 <-> Convergence bridge (implemented in r4.cpp, shared with r4_shader_warmup.cpp).
unsigned int atmos_compat_crc();
bool atmos_compat_patch_header(const char* fileName, std::string& text);
bool atmos_compat_patch_source(const char* shaderName, std::string& text);
const char* atmos_compat_virtual_include(const char* fileName);
