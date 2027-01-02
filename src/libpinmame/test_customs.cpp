// license:BSD-3-Clause

// Checks the custom sets (customs.h): small zips made here, in a folder of their own, as versions of sets the library has.
// Needs no ROMs. Exits with 0 when all checks pass.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "libpinmame.h"

namespace fs = std::filesystem;

static int _failures = 0;

static void Expect(const std::string& label, const bool ok, const std::string& got = "")
{
	printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", label.c_str(), got.empty() ? "" : ": ", got.c_str());
	if (!ok)
		_failures++;
}

static uint32_t Crc(const std::string& s)
{
	uint32_t c = 0xffffffffu;
	for (const unsigned char b : s) {
		c ^= b;
		for (int i = 0; i < 8; i++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
	}
	return ~c;
}

static std::string Le(const uint32_t v, const int bytes)
{
	std::string s;
	for (int i = 0; i < bytes; i++)
		s += static_cast<char>((v >> (8 * i)) & 255);
	return s;
}

using Files = std::vector<std::pair<std::string, std::string>>;

// a zip of stored files
static void WriteZip(const fs::path& path, const Files& files)
{
	std::string body, directory;
	for (const auto& [name, data] : files) {
		const std::string common = Le(0, 2) + Le(0, 2) + Le(0, 2) + Le(0x21, 2) + Le(Crc(data), 4) + Le((uint32_t)data.size(), 4)
			+ Le((uint32_t)data.size(), 4) + Le((uint32_t)name.size(), 2) + Le(0, 2);
		directory += Le(0x02014b50, 4) + Le(20, 2) + Le(20, 2) + common + Le(0, 2) + Le(0, 2) + Le(0, 2) + Le(0, 4) + Le((uint32_t)body.size(), 4) + name;
		body += Le(0x04034b50, 4) + Le(20, 2) + common + name + data;
	}
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	f << body << directory << Le(0x06054b50, 4) << Le(0, 4) << Le((uint32_t)files.size(), 2) << Le((uint32_t)files.size(), 2)
	  << Le((uint32_t)directory.size(), 4) << Le((uint32_t)body.size(), 4) << Le(0, 2);
}

static std::string Info(const std::string& base, const std::string& title, const std::string& date, const Files& roms, const std::string& more = "")
{
	std::string s = "VPMU custom 1\nbase=" + base + "\ntitle=" + title + "\ndate=" + date + "\n" + more;
	for (const auto& [name, data] : roms) {
		char line[64];
		snprintf(line, sizeof(line), "rom=%u %08x ", (unsigned)data.size(), (unsigned)Crc(data));
		s += line + name + "\n";
	}
	return s;
}

static void WriteCustom(const fs::path& path, const std::string& info, const Files& roms)
{
	Files files = roms;
	files.emplace_back("vpmu/custom.txt", info);
	files.emplace_back("image.bin", "not a ROM");
	WriteZip(path, files);
}

struct Game
{
	std::string name, clone_of, description, year;
	int found = -1;
};

static void PINMAMECALLBACK OnGame(PinmameGame* p_game, void* const p_userData)
{
	Game g;
	g.name = p_game->name;
	g.clone_of = p_game->clone_of ? p_game->clone_of : "";
	g.description = p_game->description;
	g.year = p_game->year;
	g.found = p_game->found;
	(*(std::map<std::string, Game>*)p_userData)[g.name] = g;
}

static std::map<std::string, Game> Find(const char* const name)
{
	std::map<std::string, Game> games;
	PinmameGetGame(name, &OnGame, &games);
	return games;
}

static std::map<std::string, Game> List()
{
	std::map<std::string, Game> games;
	PinmameGetGames(&OnGame, &games);
	return games;
}

static void PINMAMECALLBACK OnCustom(PinmameCustom* p_custom, void* const p_userData)
{
	(*(std::map<std::string, std::string>*)p_userData)[p_custom->name] = p_custom->problem ? p_custom->problem : "";
}

static std::map<std::string, std::string> Customs()
{
	std::map<std::string, std::string> customs;
	PinmameGetCustoms(&OnCustom, &customs);
	return customs;
}

static void PINMAMECALLBACK OnRom(PinmameRom* p_rom, void* const p_userData)
{
	char line[256];
	snprintf(line, sizeof(line), "%s %u %08x\n", p_rom->name, p_rom->expLength, p_rom->expChecksum);
	*(std::string*)p_userData += line;
}

static std::string Roms(const char* const name)
{
	std::string roms;
	PinmameGetGameRoms(name, &OnRom, &roms);
	return roms;
}

int main()
{
	const fs::path dir = fs::temp_directory_path() / "pinmame_test_customs";
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir / "roms");
	fs::create_directories(dir / "second");
	const fs::path roms = dir / "roms";

	PinmameConfig config = { PINMAME_AUDIO_FORMAT_FLOAT, 44100, "" };
	snprintf((char*)config.vpmPath, PINMAME_MAX_PATH, "%s", (dir.string() + "/").c_str());
	PinmameSetConfig(&config);

	const size_t own = List().size();
	Expect("the library's own games", own > 50, std::to_string(own));
	Expect("no customs in an empty folder", Customs().empty());
	Expect("a name nobody has", Find("jpark_mygame").empty());

	// a custom of a set that is no clone
	const Files a = { { "game", std::string(5000, 'g') }, { "root/lib/a b.so", "library" } };
	WriteCustom(roms / "jpark_mygame.zip", Info("jpark_116h", "Jurassic Park, mine", "2026-12-30", a), a);
	auto found = Find("jpark_mygame");
	Expect("found by its name", found.count("jpark_mygame") == 1);
	Expect("its title", found["jpark_mygame"].description == "Jurassic Park, mine", found["jpark_mygame"].description);
	Expect("its year", found["jpark_mygame"].year == "2026", found["jpark_mygame"].year);
	Expect("its parent", found["jpark_mygame"].clone_of == "jpark_116h", found["jpark_mygame"].clone_of);
	Expect("it is there", found["jpark_mygame"].found == 1);
	Expect("its name in capitals", Find("JPARK_MyGame").count("jpark_mygame") == 1);
	char want[128];
	snprintf(want, sizeof(want), "game 5000 %08x\nroot/lib/a b.so 7 %08x\n", (unsigned)Crc(a[0].second), (unsigned)Crc(a[1].second));
	Expect("its ROMs", Roms("jpark_mygame") == want, Roms("jpark_mygame"));
	PinmameRom rom = {};
	Expect("a ROM's check", PinmameAuditGameRom("jpark_mygame", "game", 1, &rom) == PINMAME_STATUS_OK && rom.state == PINMAME_ROM_STATE_OK, std::to_string(rom.state));
	Expect("the system script's file", PinmameGetGameSourceFile("jpark_mygame") && !strcmp(PinmameGetGameSourceFile("jpark_mygame"), "spike2.c"));
	auto list = List();
	Expect("in the list once, with the library's own", list.size() == own + 1 && list.count("jpark_mygame") == 1, std::to_string(list.size()));
	Expect("the base is as it was", Find("jpark_116h")["jpark_116h"].found == 0);

	// a clone's custom has the clone's parent
	WriteCustom(roms / "jpark_other.zip", Info("jpark_116hc", "Another", "", a), a);
	Expect("a clone's custom", Find("jpark_other")["jpark_other"].clone_of == "jpark_116h", Find("jpark_other")["jpark_other"].clone_of);

	// an update: the same name, another zip. Its info file has a key unknown here, and coil numbers, two without a name or number
	const Files b = { { "game", std::string(6000, 'h') } };
	WriteCustom(roms / "jpark_mygame.zip", Info("jpark_116h", "Jurassic Park, newer", "2027-01-01", b, "version=2\nsomething=new\ncoil=41 Trough\ncoil=none\ncoil=7\n"), b);
	Expect("updated", Find("jpark_mygame")["jpark_mygame"].description == "Jurassic Park, newer", Find("jpark_mygame")["jpark_mygame"].description);
	snprintf(want, sizeof(want), "game 6000 %08x\n", (unsigned)Crc(b[0].second));
	Expect("its new ROMs", Roms("jpark_mygame") == want, Roms("jpark_mygame"));
	list = List();
	Expect("still in the list once", list.size() == own + 2, std::to_string(list.size()));

	// another folder first on the ROM path
	WriteCustom(dir / "second" / "jpark_mygame.zip", Info("jpark_116h", "From the second folder", "", a), a);
	PinmameSetPath(PINMAME_FILE_TYPE_ROMS, ((dir / "second").string() + ";" + roms.string()).c_str());
	Expect("the first folder's", Find("jpark_mygame")["jpark_mygame"].description == "From the second folder");
	PinmameSetPath(PINMAME_FILE_TYPE_ROMS, nullptr);
	Expect("and the other one again", Find("jpark_mygame")["jpark_mygame"].description == "Jurassic Park, newer");

	// what does not run, and why
	WriteCustom(roms / "jpark_wrongfile.zip", Info("jpark_116h", "x", "", a), b);
	WriteCustom(roms / "jpark_missing.zip", Info("jpark_116h", "x", "", a), { a[0] });
	WriteCustom(roms / "jpark_nobase.zip", Info("jpark_999h", "x", "", a), a);
	WriteCustom(roms / "iron_wronggame.zip", Info("jpark_116h", "x", "", a), a);
	WriteCustom(roms / "jpark_newer.zip", "VPMU custom 2\nbase=jpark_116h\n", a);
	WriteCustom(roms / "jpark_nofiles.zip", Info("jpark_116h", "x", "", {}), a);
	WriteCustom(roms / "jpark_damaged.zip", Info("jpark_116h", "x", "", a) + "rom=12 zz\n", a);
	WriteZip(roms / "jpark_nocustom.zip", a);                                                       // no info file
	WriteCustom(roms / "jpark_117h.zip", Info("jpark_116h", "a version's name", "", a), a);         // not a custom's name
	WriteCustom(roms / "jpark_116.zip", Info("jpark_116h", "the library's own name", "", a), a);
	{ std::ofstream f(roms / "jpark_nozip.zip", std::ios::binary); f << "no zip at all"; }
	auto customs = Customs();
	for (const auto& [name, problem] : customs)
		printf("     %s: %s\n", name.c_str(), problem.empty() ? "runs" : problem.c_str());
	Expect("nine customs, seven with a problem", customs.size() == 9, std::to_string(customs.size()));
	Expect("another file", customs["jpark_wrongfile"].find("game is not the one") != std::string::npos);
	Expect("a missing file", customs["jpark_missing"].find("is missing") != std::string::npos);
	Expect("no such base", customs["jpark_nobase"].find("jpark_999h") != std::string::npos);
	Expect("another game's name", customs["iron_wronggame"].find("jpark_") != std::string::npos);
	Expect("a newer VPMU's", customs["jpark_newer"].find("newer VPMU") != std::string::npos);
	Expect("no files", customs["jpark_nofiles"].find("names no files") != std::string::npos);
	Expect("a damaged line", customs["jpark_damaged"].find("damaged") != std::string::npos);
	Expect("none of them runs", List().size() == own + 2 && Find("jpark_wrongfile").empty() && Find("jpark_117h").empty(), std::to_string(List().size()));
	Expect("the library's own name stays its own", Find("jpark_116")["jpark_116"].description != "the library's own name");

	// gone
	fs::remove(roms / "jpark_mygame.zip");
	Expect("gone", Find("jpark_mygame").empty());
	list = List();
	Expect("gone from the list, the other still there", list.size() == own + 1 && list.count("jpark_other") == 1, std::to_string(list.size()));

	// an alias: a table's set plays the custom
	{ std::ofstream f(dir / "alias.txt"); f << "# tables\njpark_116h,jpark_other\n"; }
	Expect("an alias for a set of the library's", Find("jpark_116h").count("jpark_other") == 1);

	fs::remove_all(dir, ec);
	printf("%s (%d failure%s)\n", _failures ? "FAILED" : "OK", _failures, _failures == 1 ? "" : "s");
	return _failures ? 1 : 0;
}
