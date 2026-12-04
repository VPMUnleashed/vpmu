// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a test of cgc_pinsound: the folder-id cipher against ids read
// off the two FunHouse 2.0 packs (the kit's own, checksum version 2; the classic game's, version 3),
// and, given pack files, each one's config and how its members' ids read as instructions.
// Exit 0 when every check holds. Builds on its own:
//
//     g++ -std=c++20 -O2 -static -I src/cgc src/cgc/cgc_pinsound_test.cpp src/cgc/cgc_pinsound.cpp -o cgc_pinsound_test.exe
//     cgc_pinsound_test [pack.pspack ...]

#include "cgc_pinsound.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static int g_failed = 0;
static void check(bool ok, const char *what)
{
	std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) g_failed++;
}

static void pack(const char *path)
{
	std::ifstream in(path, std::ios::binary);
	std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (data.size() < 64) { std::printf("FAIL  %s: not read\n", path); g_failed++; return; }
	const uint8_t key = uint8_t(data[0] ^ 'P');
	std::string text(std::min<size_t>(data.size(), 4u << 20), '\0');
	for (size_t i = 0; i < text.size(); i++) text[i] = char(data[i] ^ key);
	const size_t eom = text.find("\nEOM\n");
	if (text.rfind("PINSOUNDPSPACK", 0) != 0 || eom == std::string::npos) { std::printf("FAIL  %s: not a pack\n", path); g_failed++; return; }
	const size_t base = eom + 5;
	auto field = [](const std::string &line, const char *name) {
		const size_t at = line.find(std::string(name) + "\t");
		if (at == std::string::npos) return std::string();
		const size_t from = at + std::strlen(name) + 1, to = line.find('|', from);
		return line.substr(from, to == std::string::npos ? std::string::npos : to - from);
	};
	std::string config, checksum;
	int version = 0;
	std::vector<std::string> lines;
	for (size_t p = 0; p < eom; ) {
		size_t nl = text.find('\n', p);
		if (nl == std::string::npos || nl > eom) nl = eom;
		lines.push_back(text.substr(p, nl - p));
		p = nl + 1;
	}
	for (const auto &line : lines) {
		if (field(line, "filepath") != "/config.pinsound" || field(line, "type") != "1") continue;
		const size_t off = std::strtoull(field(line, "offset").c_str(), nullptr, 10), len = std::strtoull(field(line, "size").c_str(), nullptr, 10);
		if (base + off + len > data.size()) continue;
		std::vector<uint8_t> box(data.begin() + base + off, data.begin() + base + off + len);
		for (auto &b : box) b ^= key;
		config = cgc_pinsound_config(box.data(), box.size());
	}
	std::printf("%s\n  config: %.200s%s\n", path, config.c_str(), config.size() > 200 ? "..." : "");
	check(!config.empty(), "the pack's config opens");
	for (size_t p = 0; p < config.size(); ) {
		size_t bar = config.find('|', p);
		if (bar == std::string::npos) bar = config.size();
		const std::string item = config.substr(p, bar - p);
		p = bar + 1;
		if (item.rfind("checksum_version ", 0) == 0) version = std::atoi(item.c_str() + 17);
		else if (item.rfind("checksum ", 0) == 0) checksum = item.substr(9);
	}
	const cgc_pinsound_ids ids(checksum, version);
	unsigned members = 0, low = 0, numbered = 0, agree = 0, least = ~0u, most = 0;
	for (const auto &line : lines) {
		const std::string path2 = field(line, "filepath");
		if (field(line, "type") != "1" || path2.find('/', 1) == std::string::npos) continue;
		const uint32_t addr = uint32_t(std::strtoul(field(line, "addr").c_str(), nullptr, 10)), n = ids.instruction(addr);
		members++;
		if (n < 0x10000) low++;
		least = std::min(least, n);
		most = std::max(most, n);
		// the kit's own pack names the cue in the folder too: <id>-<cue>_<name>
		const size_t dash = path2.find('-'), under = path2.find('_', dash);
		if (dash != std::string::npos && under == dash + 5 && std::isdigit(static_cast<unsigned char>(path2[dash + 1]))) {
			numbered++;
			if (unsigned(std::atoi(path2.substr(dash + 1, 4).c_str())) == n) agree++;
		}
	}
	std::printf("  checksum %s, version %d: %u members, instructions %u to %u, %u below 0x10000; %u of %u folder numbers agree\n",
		checksum.c_str(), version, members, least, most, low, agree, numbered);
	check(members > 0 && low == members, "every member's id reads as an instruction below 0x10000");
	check(agree == numbered, "where the folder names the cue, it is the instruction");
}

int main(int argc, char **argv)
{
	const cgc_pinsound_ids kit("PedrettiGaming", 2), classic("FhOrigPS17", 3), one("abc", 1), none;
	check(kit.encode(1) == 0xbffa1a7e && kit.encode(701) == 0x193e83ee, "the kit's pack: cues 1 and 701 to their folder ids");
	check(kit.decode(0xbffa1a7e) == 1 && kit.decode(0x5b6aafe5) == 2 && kit.decode(0x4e9b75bb) == 3, "... and its ids back to cues 1, 2, 3");
	check(classic.encode(1) == 1261314123u && classic.encode(0x7a52) == 746728080u, "the classic pack: commands 01 and 7A 52 to their ids");
	check(classic.decode(229509) == 31276, "... and get_yourself_a_hot_dog's id back to 7A 2C");
	check(one.encode(5) == 0x47880a2e && one.decode(0x47880a2e) == 5, "version 1: the table's first byte as it is");
	bool round = true;
	for (uint32_t v = 0; v < 70000; v += 7) round = round && classic.decode(classic.encode(v)) == v && kit.decode(kit.encode(v)) == v;
	check(round, "decode undoes encode");
	check(kit.instruction(701) == 701 && kit.instruction(0xbffa1a7e) == 1, "an addr below 0x10000 is the instruction itself");
	check(none.instruction(0xbffa1a7e) == 0xbffa1a7e && cgc_pinsound_ids("PedrettiGaming", 4).instruction(0xbffa1a7e) == 0xbffa1a7e, "no checksum, or a version above 3: no cipher");
	const uint8_t junk[40] = { 1, 2, 3 };
	check(cgc_pinsound_config(junk, sizeof(junk)).empty() && cgc_pinsound_config(nullptr, 0).empty(), "bytes that are no config give no text");
	for (int i = 1; i < argc; i++) pack(argv[i]);
	std::printf("%s\n", g_failed ? "FAILED" : "all passed");
	return g_failed ? 1 : 0;
}
