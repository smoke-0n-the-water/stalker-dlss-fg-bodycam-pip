#pragma once
#include <cstring>
#include <string>
#include <vector>

// Runtime GPU blood patcher, by Trohm: adds the wound code to the body shaders the game loads, in memory, when the
// installer's deffer_body_*.ps files are not there. Text only, no engine types, so a test tool can include it.
namespace
{
inline bool gpub_is_ws(char c) { return c == ' ' || c == '\t'; }
inline bool gpub_is_ident(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
inline size_t gpub_skip_ws(const std::string& s, size_t i)
{
	while (i < s.size() && gpub_is_ws(s[i])) ++i;
	return i;
}
inline bool gpub_match_word(const std::string& s, size_t& i, const char* word)
{
	const size_t len = strlen(word);
	if (i + len > s.size() || s.compare(i, len, word) != 0) return false;
	if (i > 0 && gpub_is_ident(s[i - 1])) return false;
	if (i + len < s.size() && gpub_is_ident(s[i + len])) return false;
	i += len;
	return true;
}

bool gpub_is_target_vs(const char* fileName)
{
	if (!fileName) return false;
	return 0 == _stricmp(fileName, "deffer_model_bump.vs") || 0 == _stricmp(fileName, "deffer_model_flat.vs");
}

bool gpub_is_target_ps(const char* fileName)
{
	if (!fileName) return false;
	return 0 == _stricmp(fileName, "deffer_base_bump.ps")
		|| 0 == _stricmp(fileName, "deffer_base_aref_bump.ps")
		|| 0 == _stricmp(fileName, "deffer_base_flat.ps")
		|| 0 == _stricmp(fileName, "deffer_base_aref_flat.ps")
		|| 0 == _stricmp(fileName, "deffer_base_bump-hq.ps")
		|| 0 == _stricmp(fileName, "deffer_base_aref_bump-hq.ps");
}

bool gpub_patch_vs(std::string& text)
{
	if (text.find("bind_data") != std::string::npos || text.find("gpu_blood_wounds.h") != std::string::npos)
		return false;

	std::string out = text;
	const char* eol = (out.find("\r\n") != std::string::npos) ? "\r\n" : "\n";

	// 1. Replace single `_main( v_model I )` signature
	size_t main_pos = std::string::npos, main_end = 0;
	int main_hits = 0;
	for (size_t pos = 0; (pos = out.find("_main", pos)) != std::string::npos; pos += 5)
	{
		size_t p = pos;
		if (!gpub_match_word(out, p, "_main")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != '(') continue;
		p = gpub_skip_ws(out, p + 1);
		if (!gpub_match_word(out, p, "v_model")) continue;
		p = gpub_skip_ws(out, p);
		if (!gpub_match_word(out, p, "I")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != ')') continue;
		++p;
		main_pos = pos;
		main_end = p;
		++main_hits;
	}
	if (main_hits != 1) return false;
	out.replace(main_pos, main_end - main_pos, "_main( v_model I, float4 bind_data )");

	// 2. Replace single `v2p_bumped O;` or `v2p_flat O;` declaration line
	size_t decl_pos = std::string::npos, decl_end = 0;
	std::string decl_indent, decl_type;
	int decl_hits = 0;
	for (size_t ls = 0; ls < out.size(); )
	{
		size_t le = out.find('\n', ls);
		if (le == std::string::npos) le = out.size();
		size_t content_end = (le > ls && out[le - 1] == '\r') ? le - 1 : le;
		size_t p = gpub_skip_ws(out, ls);
		size_t indent_end = p;
		std::string ty;
		if (gpub_match_word(out, p, "v2p_bumped")) ty = "v2p_bumped";
		else if (gpub_match_word(out, p, "v2p_flat")) ty = "v2p_flat";
		if (!ty.empty())
		{
			p = gpub_skip_ws(out, p);
			if (gpub_match_word(out, p, "O"))
			{
				p = gpub_skip_ws(out, p);
				if (p < content_end && out[p] == ';')
				{
					size_t tail = gpub_skip_ws(out, p + 1);
					if (tail == content_end || (tail + 1 < content_end && out[tail] == '/' && out[tail + 1] == '/'))
					{
						decl_pos = ls;
						decl_end = content_end;
						decl_indent = out.substr(ls, indent_end - ls);
						decl_type = ty;
						++decl_hits;
					}
				}
			}
		}
		ls = (le < out.size()) ? le + 1 : out.size();
	}
	if (decl_hits != 1) return false;
	{
		std::string repl = decl_indent + decl_type + " O = (" + decl_type + ")0;" + eol
			+ decl_indent + "O.RDrops = bind_data; // GPU Blood: bind-pose position";
		out.replace(decl_pos, decl_end - decl_pos, repl);
	}

	// 3. Replace single `return _main(v);`
	size_t stat_pos = std::string::npos, stat_end = 0;
	int stat_hits = 0;
	for (size_t pos = 0; (pos = out.find("return", pos)) != std::string::npos; pos += 6)
	{
		size_t p = pos;
		if (!gpub_match_word(out, p, "return")) continue;
		p = gpub_skip_ws(out, p);
		if (!gpub_match_word(out, p, "_main")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != '(') continue;
		p = gpub_skip_ws(out, p + 1);
		if (!gpub_match_word(out, p, "v")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != ')') continue;
		p = gpub_skip_ws(out, p + 1);
		if (p >= out.size() || out[p] != ';') continue;
		stat_pos = pos;
		stat_end = p + 1;
		++stat_hits;
	}
	if (stat_hits != 1) return false;
	out.replace(stat_pos, stat_end - stat_pos, "return _main(v, float4(0, 0, 0, 0));");

	// 4. Replace all 5 `return _main(skinning_0..4(v));`
	struct Span { size_t start, end; char digit; };
	std::vector<Span> skins;
	for (size_t pos = 0; (pos = out.find("return", pos)) != std::string::npos; pos += 6)
	{
		size_t p = pos;
		if (!gpub_match_word(out, p, "return")) continue;
		p = gpub_skip_ws(out, p);
		if (!gpub_match_word(out, p, "_main")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != '(') continue;
		p = gpub_skip_ws(out, p + 1);
		if (p + 10 > out.size() || out.compare(p, 9, "skinning_") != 0) continue;
		char d = out[p + 9];
		if (d < '0' || d > '4') continue;
		if (p + 10 < out.size() && gpub_is_ident(out[p + 10])) continue;
		p = gpub_skip_ws(out, p + 10);
		if (p >= out.size() || out[p] != '(') continue;
		p = gpub_skip_ws(out, p + 1);
		if (!gpub_match_word(out, p, "v")) continue;
		p = gpub_skip_ws(out, p);
		if (p >= out.size() || out[p] != ')') continue;
		p = gpub_skip_ws(out, p + 1);
		if (p >= out.size() || out[p] != ')') continue;
		p = gpub_skip_ws(out, p + 1);
		if (p >= out.size() || out[p] != ';') continue;
		skins.push_back({ pos, p + 1, d });
	}
	if (skins.size() != 5) return false;
	for (int i = int(skins.size()) - 1; i >= 0; --i)
	{
		std::string repl = std::string("return _main(skinning_") + skins[i].digit + "(v), float4(u_position(v.P).xyz, 1));";
		out.replace(skins[i].start, skins[i].end - skins[i].start, repl);
	}

	text.swap(out);
	return true;
}

bool gpub_insert_include(std::string& out, const char* eol)
{
	size_t insert_at = std::string::npos;
	for (size_t ls = 0; ls < out.size(); )
	{
		size_t le = out.find('\n', ls);
		if (le == std::string::npos) le = out.size();
		size_t content_end = (le > ls && out[le - 1] == '\r') ? le - 1 : le;
		size_t p = gpub_skip_ws(out, ls);
		if (p + 8 <= content_end && out.compare(p, 8, "#include") == 0)
		{
			size_t q = gpub_skip_ws(out, p + 8);
			if ((q + 9 <= content_end && out.compare(q, 9, "\"sload.h\"") == 0)
				|| (q + 23 <= content_end && out.compare(q, 23, "\"screenspace_mvectors.h\"") == 0))
			{
				insert_at = content_end;
			}
		}
		ls = (le < out.size()) ? le + 1 : out.size();
	}
	if (insert_at == std::string::npos) return false;
	out.insert(insert_at, std::string(eol) + "#include \"gpu_blood_wounds.h\"");
	return true;
}

bool gpub_patch_ps(const char* fileName, std::string& text)
{
	if (text.find("gpu_blood_wounds.h") != std::string::npos)
		return false;
	// Skip wrapper files that just #include "deffer_base_*.ps" (includer patches the target file)
	if (text.find("\"deffer_base_") != std::string::npos)
		return false;

	std::string out = text;
	const char* eol = (out.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
	const bool is_flat = fileName && (strstr(fileName, "_flat") != nullptr);

	if (is_flat)
	{
		// Find single `float ms = xmaterial;` line
		size_t anchor_pos = std::string::npos;
		std::string indent;
		int anchor_hits = 0;
		for (size_t ls = 0; ls < out.size(); )
		{
			size_t le = out.find('\n', ls);
			if (le == std::string::npos) le = out.size();
			size_t content_end = (le > ls && out[le - 1] == '\r') ? le - 1 : le;
			size_t p = gpub_skip_ws(out, ls);
			size_t indent_end = p;
			if (gpub_match_word(out, p, "float"))
			{
				p = gpub_skip_ws(out, p);
				if (gpub_match_word(out, p, "ms"))
				{
					p = gpub_skip_ws(out, p);
					if (p < content_end && out[p] == '=')
					{
						p = gpub_skip_ws(out, p + 1);
						if (gpub_match_word(out, p, "xmaterial"))
						{
							p = gpub_skip_ws(out, p);
							if (p < content_end && out[p] == ';')
							{
								anchor_pos = ls;
								indent = out.substr(ls, indent_end - ls);
								++anchor_hits;
							}
						}
					}
				}
			}
			ls = (le < out.size()) ? le + 1 : out.size();
		}
		if (anchor_hits != 1) return false;

		// Replace `float4( D.rgb, def_gloss` -> `float4( D.rgb, wound_gloss`
		std::vector<size_t> gloss_positions;
		for (size_t pos = 0; (pos = out.find("float4", pos)) != std::string::npos; pos += 6)
		{
			size_t p = pos;
			if (!gpub_match_word(out, p, "float4")) continue;
			p = gpub_skip_ws(out, p);
			if (p >= out.size() || out[p] != '(') continue;
			p = gpub_skip_ws(out, p + 1);
			if (p + 5 > out.size() || out.compare(p, 5, "D.rgb") != 0) continue;
			p = gpub_skip_ws(out, p + 5);
			if (p >= out.size() || out[p] != ',') continue;
			p = gpub_skip_ws(out, p + 1);
			size_t gpos = p;
			if (!gpub_match_word(out, p, "def_gloss")) continue;
			gloss_positions.push_back(gpos);
		}
		if (gloss_positions.empty()) return false;
		for (int i = int(gloss_positions.size()) - 1; i >= 0; --i)
		{
			out.replace(gloss_positions[i], 9, "wound_gloss");
			if (gloss_positions[i] < anchor_pos) anchor_pos += 2;
		}

		std::string inject = indent + "float wound_gloss = def_gloss;" + eol
			+ indent + "apply_gpu_blood_wounds_flat(I.RDrops, D.rgb, wound_gloss);" + eol;
		out.insert(anchor_pos, inject);
		if (!gpub_insert_include(out, eol)) return false;
		text.swap(out);
		return true;
	}

	// Bumped PS: verify `surface_bumped S` exists
	bool has_surface = false;
	for (size_t pos = 0; (pos = out.find("surface_bumped", pos)) != std::string::npos; pos += 14)
	{
		size_t p = pos;
		if (!gpub_match_word(out, p, "surface_bumped")) continue;
		p = gpub_skip_ws(out, p);
		if (gpub_match_word(out, p, "S")) { has_surface = true; break; }
	}
	if (!has_surface) return false;

	// Find single `float3 Ne = mul(` line, else single `float3 Ne;` line (Atmospherics 2.69 Hotfix 2, option Alpha: set in two branches)
	size_t anchor_pos = std::string::npos, decl_pos = std::string::npos;
	std::string indent, decl_indent;
	int anchor_hits = 0, decl_hits = 0;
	for (size_t ls = 0; ls < out.size(); )
	{
		size_t le = out.find('\n', ls);
		if (le == std::string::npos) le = out.size();
		size_t content_end = (le > ls && out[le - 1] == '\r') ? le - 1 : le;
		size_t p = gpub_skip_ws(out, ls);
		size_t indent_end = p;
		if (gpub_match_word(out, p, "float3"))
		{
			p = gpub_skip_ws(out, p);
			if (gpub_match_word(out, p, "Ne"))
			{
				p = gpub_skip_ws(out, p);
				if (p < content_end && out[p] == ';')
				{
					decl_pos = ls;
					decl_indent = out.substr(ls, indent_end - ls);
					++decl_hits;
				}
				else if (p < content_end && out[p] == '=')
				{
					p = gpub_skip_ws(out, p + 1);
					if (gpub_match_word(out, p, "mul"))
					{
						p = gpub_skip_ws(out, p);
						if (p < content_end && out[p] == '(')
						{
							anchor_pos = ls;
							indent = out.substr(ls, indent_end - ls);
							++anchor_hits;
						}
					}
				}
			}
		}
		ls = (le < out.size()) ? le + 1 : out.size();
	}
	if (anchor_hits == 0)
	{
		anchor_pos = decl_pos;
		indent = decl_indent;
		anchor_hits = decl_hits;
	}
	if (anchor_hits != 1) return false;

	// Atmospherics PBR damping on lines calling atmos_world_encode_pbr(
	for (size_t ls = 0; ls < out.size(); )
	{
		size_t le = out.find('\n', ls);
		if (le == std::string::npos) le = out.size();
		size_t call = out.find("atmos_world_encode_pbr", ls);
		if (call != std::string::npos && call < le)
		{
			std::string line = out.substr(ls, le - ls);
			auto damp_member = [&](const char* member)
			{
				const size_t mlen = strlen(member);
				for (size_t mp = 0; (mp = line.find(member, mp)) != std::string::npos; )
				{
					const bool left_ok = (mp == 0 || !gpub_is_ident(line[mp - 1]));
					const bool right_ok = (mp + mlen >= line.size() || !gpub_is_ident(line[mp + mlen]));
					if (left_ok && right_ok)
					{
						std::string repl = std::string("(") + member + " * wound_damp)";
						line.replace(mp, mlen, repl);
						mp += repl.size();
					}
					else
					{
						mp += mlen;
					}
				}
			};
			damp_member("S.metal");
			damp_member("S.cloth");
			const ptrdiff_t diff = ptrdiff_t(line.size()) - ptrdiff_t(le - ls);
			out.replace(ls, le - ls, line);
			if (ls < anchor_pos) anchor_pos = size_t(ptrdiff_t(anchor_pos) + diff);
			le = size_t(ptrdiff_t(le) + diff);
		}
		ls = (le < out.size()) ? le + 1 : out.size();
	}

	std::string inject = indent + "float wound_damp = 1.0f - 0.85f * apply_gpu_blood_wounds_view(I.RDrops, I.position.xyz, S.base.xyz, S.gloss, S.normal);" + eol;
	out.insert(anchor_pos, inject);
	if (!gpub_insert_include(out, eol)) return false;
	text.swap(out);
	return true;
}

} // namespace

// The shaders that must all take the patch, else none is patched: most bodies' pixel shader, and both vertex shaders, because a
// patched pixel shader reads what they pass on.
static const char* const gpub_required[] = { "deffer_model_bump.vs", "deffer_model_flat.vs", "deffer_base_bump.ps" };
// One that does not take it stays as it is; a body that uses only such ones has the CPU blood (CKinematics::SupportsGpuWounds).
static const char* const gpub_optional[] = { "deffer_base_aref_bump.ps", "deffer_base_flat.ps", "deffer_base_aref_flat.ps",
	"deffer_base_bump-hq.ps", "deffer_base_aref_bump-hq.ps" };

// patched, or needs no patch: it includes a file that is patched, or carries the wound code already
inline bool gpub_accepts(const char* name, std::string text)
{
	if (text.find("bind_data") != std::string::npos || text.find("gpu_blood_wounds.h") != std::string::npos)
		return true;
	if (gpub_is_target_vs(name))
		return gpub_patch_vs(text);
	return text.find("\"deffer_base_") != std::string::npos || gpub_patch_ps(name, text);
}
