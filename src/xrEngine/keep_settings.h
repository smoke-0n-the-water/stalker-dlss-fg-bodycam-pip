#pragma once
#include <string>
#include <string_view>

// The DX11 and the DX12 exe share user.ltx, but each knows renderer settings the other does not (frame generation, HDR).
// Saving wrote only its own, so the other's fell back to defaults. This gives the lines of the old file to write again.
// Plain logic, Layers/xrRenderPC_R4/rt/tests/keep_settings_test.cpp runs it without the game.
template <class Known> // bool(const char* name): this exe has that setting
std::string KeepUnknownSettings(std::string_view file, const Known& known)
{
	std::string kept;
	while (!file.empty())
	{
		const size_t end = file.find_first_of("\r\n");
		const std::string_view line = file.substr(0, end);
		file.remove_prefix(end == file.npos ? file.size() : end + 1);
		const size_t space = line.find(' ');
		if (line.substr(0, 2) != "r_" || space == line.npos) continue;
		if (known(std::string(line.substr(0, space)).c_str())) continue;
		kept.append(line).append("\r\n");
	}
	return kept;
}
