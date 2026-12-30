// Settings of the other exe stay in user.ltx. cl -nologo -std:c++17 -EHsc keep_settings_test.cpp && keep_settings_test user.ltx
// With a real user.ltx: the DX11 exe saves it, then the DX12 exe.
#include "../../../../xrEngine/keep_settings.h"
#include <cstdio>
#include <fstream>
#include <cstring>
#include <iterator>
#include <set>
static int failures = 0;
static void Check(bool ok, const char* what) { failures += !ok; printf("%s  %s\n", ok ? "ok  " : "FAIL", what); }

typedef std::set<std::string> Names;
// what cfg_save leaves of a file: the exe's own settings, then the kept lines
static std::string Save(const std::string& old, const Names& own)
{
	std::string out;
	for (const std::string& n : own) out += n + " own\r\n";
	return out + KeepUnknownSettings(old, [&](const char* n) { return own.count(n) != 0; });
}
static size_t Count(const std::string& s, const std::string& what)
{
	size_t n = 0;
	for (size_t at = 0; (at = s.find(what, at)) != s.npos; at += what.size()) ++n;
	return n;
}

int main(int argc, char** argv)
{
	const Names dx11 = {"r_upscaler", "g_god"}, dx12 = {"r_upscaler", "g_god", "r_frame_generation"};
	const std::string file = "r_upscaler dlss\r\nr_frame_generation dlss4x\r\nbind_xy a\r\nold_thing 1\r\nr_alone\r\n\r\nr_hdr_white 200.";
	std::string s = Save(file, dx11);
	Check(Count(s, "r_frame_generation dlss4x\r\n") == 1, "DX11 keeps the frame generation setting");
	Check(Count(s, "r_hdr_white 200.\r\n") == 1, "also the last line without a line end");
	Check(Count(s, "r_upscaler") == 1 && Count(s, "r_upscaler own") == 1, "a setting it knows is written once, with its own value");
	Check(!Count(s, "bind_xy") && !Count(s, "old_thing") && !Count(s, "r_alone"), "nothing but renderer settings with a value is kept");
	for (int i = 0; i < 5; ++i) s = Save(s, dx11);
	Check(Count(s, "r_frame_generation") == 1, "saving again and again does not repeat lines");
	s = Save(s, dx12);
	Check(Count(s, "r_frame_generation") == 1 && Count(s, "r_frame_generation own") == 1, "DX12 owns it again, one line");
	Check(KeepUnknownSettings("", [](const char*) { return false; }).empty(), "an empty file");
	if (argc > 1)
	{
		std::ifstream f(argv[1], std::ios::binary);
		const std::string real((std::istreambuf_iterator<char>(f)), {});
		const std::string kept = KeepUnknownSettings(real, [](const char* n) {
			const std::string s = n;
			for (const char* p : {"r_dlss_dx12", "r_fg_", "r_frame_generation", "r_hdr", "r_nnr_", "r_smart_frame_cap", "r_upscaler_allow"})
				if (!s.compare(0, strlen(p), p)) return false;
			return true;
		});
		printf("%zu lines kept of the real file\n", Count(kept, "\r\n"));
		Check(Count(kept, "\r\n") == 47, "all 47 that the DX11 exe dropped on 2026-12-30");
	}
	printf("failures: %d\n", failures);
	return failures != 0;
}
