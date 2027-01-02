// license:BSD-3-Clause

// Custom sets (customs.h)

#include "customs.h"

extern "C" {
#include "driver.h"
#include "unzip.h"
extern void libpinmame_log_info(const char* format, ...);
extern void libpinmame_log_error(const char* format, ...);
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace
{

// what the library's name buffers hold with an extension after it (spike2.c, fast.c: 64)
constexpr size_t max_name = 48;
constexpr UINT32 max_info = 1 << 20;
constexpr UINT32 rom_align = 0x1000;

struct rom_line
{
	std::string path;
	UINT32 size = 0, crc = 0;
	std::string hash; // as a driver's ROM list has it
};

// A custom that is, or was, in drivers[]. What a caller got of it (names, the driver itself) stays valid: one whose zip
// is replaced gets a new one of these, and the old one is kept
struct custom
{
	std::string zip, info; // where it was found and its info file: as long as both are the same it is the same custom
	std::string name, title, year, version, date;
	const GameDriver* base = nullptr;
	std::vector<rom_line> roms;
	std::vector<std::pair<std::string, int>> coils;
	std::vector<customs_coil> coil_list; // the same, for a caller
	std::vector<RomModule> rom;
	GameDriver driver {};
};

struct listed
{
	std::string name, base, title, version, date, problem;
	customs_entry entry {};
};

std::mutex customs_mutex;
std::list<std::unique_ptr<custom>> made;
std::list<listed> on_path;
std::vector<customs_entry> entries;

std::string lower(std::string s)
{
	for (char& c : s)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return s;
}

int own_drivers()
{
	static const int count = [] {
		int n = 0;
		while (drivers[n])
			n++;
		return n;
	}();
	return count;
}

const GameDriver* own_driver(const std::string& name)
{
	const int n = own_drivers();
	for (int i = 0; i < n; i++)
		if (lower(drivers[i]->name) == name)
			return drivers[i];
	return nullptr;
}

// a name's part before the '_': the game
std::string game_of(const std::string& name) { return name.substr(0, name.find('_')); }

// <game>_<name>, the name starting with a letter: no set of the library's own, now or later, is named so
bool custom_name(const std::string& name)
{
	const size_t at = name.find('_');
	if (at == std::string::npos || at == 0 || at + 2 >= name.size() || name.size() > max_name)
		return false;
	for (const char c : name)
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
			return false;
	return name[at + 1] >= 'a' && name[at + 1] <= 'z';
}

struct zip_closer
{
	void operator()(ZIP* zip) const { closezip(zip); }
};

// The info file, and the size and CRC-32 of everything in the zip, from its directory. false: not a custom's zip
bool read_zip(const int path, const std::string& name, std::string& info, std::map<std::string, std::pair<UINT32, UINT32>>& files)
{
	const std::unique_ptr<ZIP, zip_closer> zip(openzip(FILETYPE_ROM, path, (name + ".zip").c_str()));
	if (!zip)
		return false;
	bool found = false;
	while (zipent* ent = readzip(zip.get()))
	{
		files[lower(ent->name)] = { ent->uncompressed_size, ent->crc32 }; // PinMAME finds a ROM in a zip ignoring case
		if (strcmp(ent->name, CUSTOMS_INFO) == 0 && ent->uncompressed_size > 0 && ent->uncompressed_size <= max_info)
		{
			info.resize(ent->uncompressed_size);
			if (readuncompresszip(zip.get(), ent, info.data()) != 0)
				return false;
			found = true;
		}
	}
	return found;
}

// The info file's lines, into c. "" or why it can not be used
std::string read_info(custom& c, std::string& base)
{
	size_t at = 0;
	bool first = true;
	while (at < c.info.size())
	{
		size_t end = c.info.find('\n', at);
		if (end == std::string::npos)
			end = c.info.size();
		std::string line = c.info.substr(at, end - at);
		at = end + 1;
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (first)
		{
			if (line != "VPMU custom 1")
				return "it was made for a newer VPMU";
			first = false;
			continue;
		}
		const size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
		if (key == "base")
			base = lower(value);
		else if (key == "title")
			c.title = value;
		else if (key == "version")
			c.version = value;
		else if (key == "date")
			c.date = value;
		else if (key == "coil")
		{
			int number = 0, used = 0;
			if (sscanf(value.c_str(), "%d %n", &number, &used) == 1 && used && static_cast<size_t>(used) < value.size() && number > 0 && number < 0x10000)
				c.coils.emplace_back(value.substr(used), number);
		}
		else if (key == "rom")
		{
			unsigned long long size = 0;
			unsigned int crc = 0;
			int used = 0;
			if (sscanf(value.c_str(), "%llu %x %n", &size, &crc, &used) != 2 || !used || static_cast<size_t>(used) >= value.size()
				|| !size || size > 0x40000000)
				return "its list of files is damaged (" + line + ")";
			rom_line r;
			r.path = value.substr(used);
			r.size = static_cast<UINT32>(size);
			r.crc = crc;
			char hash[16];
			snprintf(hash, sizeof(hash), "c:%08x#", crc);
			r.hash = hash;
			c.roms.push_back(std::move(r));
		}
	}
	return first ? "its info file is empty" : "";
}

// The driver: the base's machine, the custom's name and ROMs. They go one after the other in the region the base's are
// in, each at a page's start, as the library's own sets have them
std::string make_driver(custom& c)
{
	const RomModule* const region = rom_first_region(c.base);
	if (!region || rom_next_region(region) || ROMREGION_GETTYPE(region) < REGION_USER1 || ROMREGION_GETTYPE(region) > REGION_USER8)
		return "VPMU does not run customs of this game";
	UINT64 end = 0;
	c.rom.push_back(*region);
	for (const rom_line& r : c.roms)
	{
		c.rom.push_back({ r.path.c_str(), static_cast<UINT32>(end), r.size, 0, r.hash.c_str() });
		end = (end + r.size + rom_align - 1) & ~static_cast<UINT64>(rom_align - 1);
		if (end > 0x40000000)
			return "its files are too large";
	}
	c.rom[0]._length = static_cast<UINT32>(end);
	c.rom.push_back({ ROMENTRY_END, 0, 0, 0, nullptr });

	for (const auto& [name, number] : c.coils)
		c.coil_list.push_back({ name.c_str(), number });

	c.driver = *c.base;
	c.driver.name = c.name.c_str();
	c.driver.description = c.title.c_str();
	if (!c.year.empty())
		c.driver.year = c.year.c_str();
	c.driver.rom = c.rom.data();
	// a clone's base is its parent, as MAME has it: no clone of a clone
	if (!c.base->clone_of || (c.base->clone_of->flags & NOT_A_DRIVER))
		c.driver.clone_of = c.base;
	return "";
}

// The custom of that name in the ROM path's folder `path`: the one in drivers[] when its zip is still the same. null:
// not a custom (problem empty), or one that can not run
custom* load(const int path, const std::string& name, listed& out)
{
	out.name = name;
	auto c = std::make_unique<custom>();
	std::map<std::string, std::pair<UINT32, UINT32>> files;
	if (!read_zip(path, name, c->info, files))
		return nullptr;
	char zip[1024];
	if (osd_get_full_path(FILETYPE_ROM, path, (name + ".zip").c_str(), zip, sizeof(zip)))
		zip[0] = 0;
	c->zip = zip;
	c->name = name;
	out.problem = read_info(*c, out.base);
	if (c->title.empty())
		c->title = name;
	out.title = c->title;
	out.version = c->version;
	out.date = c->date;
	if (!out.problem.empty())
		return nullptr;
	c->base = own_driver(out.base);
	if (!c->base)
	{
		out.problem = "it is a version of the set " + out.base + ", which this VPMU does not have";
		return nullptr;
	}
	if (game_of(lower(c->base->name)) != game_of(name))
	{
		out.problem = "its name must start with " + game_of(lower(c->base->name)) + "_, the game's";
		return nullptr;
	}
	if (c->roms.empty())
	{
		out.problem = "its info file names no files";
		return nullptr;
	}
	for (const rom_line& r : c->roms)
	{
		const auto f = files.find(lower(r.path));
		if (f == files.end() || f->second != std::make_pair(r.size, r.crc))
		{
			out.problem = "its file " + r.path + (f == files.end() ? " is missing" : " is not the one it was made with") + ": add the custom again";
			return nullptr;
		}
	}
	for (const auto& m : made)
		if (m->name == name && m->zip == c->zip && m->info == c->info)
			return m.get();
	if (c->date.size() >= 4 && c->date.find_first_not_of("0123456789") >= 4)
		c->year = c->date.substr(0, 4);
	out.problem = make_driver(*c);
	if (!out.problem.empty())
		return nullptr;
	made.push_back(std::move(c));
	return made.back().get();
}

// the custom's place in drivers[], the one of an earlier zip of that name if there is one. -1: no room
int put(custom* c)
{
	const int first = own_drivers();
	int i = first;
	while (drivers[i] && lower(drivers[i]->name) != c->name)
		i++;
	if (!drivers[i] && i >= first + CUSTOM_DRIVERS)
	{
		libpinmame_log_error("custom %s: no room, VPMU takes %d customs", c->name.c_str(), CUSTOM_DRIVERS);
		return -1;
	}
	if (drivers[i] != &c->driver)
	{
		drivers[i] = &c->driver;
		libpinmame_log_info("custom %s: %s, on the machine of %s (%s)", c->name.c_str(), c->title.c_str(), c->base->name, c->zip.c_str());
	}
	return i;
}

// the first folder of the ROM path that has <name>.zip, as PinMAME's loader takes it; -1: none
int folder_of(const std::string& name)
{
	const std::string zip = name + ".zip";
	const int n = osd_get_path_count(FILETYPE_ROM);
	for (int i = 0; i < n; i++)
		if (osd_get_path_info(FILETYPE_ROM, i, zip.c_str()) == PATH_IS_FILE)
			return i;
	return -1;
}

} // namespace

extern "C" int customs_first(void) { return own_drivers(); }

extern "C" int customs_find(const char* const p_name)
{
	const std::string name = lower(p_name ? p_name : "");
	if (!custom_name(name) || own_driver(name))
		return -1;
	const std::lock_guard lock(customs_mutex);
	const int path = folder_of(name);
	if (path < 0)
		return -1;
	listed l;
	custom* const c = load(path, name, l);
	if (!c)
	{
		if (!l.problem.empty())
			libpinmame_log_error("custom %s does not run: %s", name.c_str(), l.problem.c_str());
		return -1;
	}
	return put(c);
}

extern "C" void customs_scan(void)
{
	const std::lock_guard lock(customs_mutex);
	// the games the library has: only a zip named after one of them is opened (a ROM folder can hold thousands)
	static const std::set<std::string> games = [] {
		std::set<std::string> g;
		const int n = own_drivers();
		for (int i = 0; i < n; i++)
			g.insert(game_of(lower(drivers[i]->name)));
		return g;
	}();
	std::set<std::string> names;
	const int n = osd_get_path_count(FILETYPE_ROM);
	for (int i = 0; i < n; i++)
	{
		char folder[1024];
		if (osd_get_full_path(FILETYPE_ROM, i, "", folder, sizeof(folder)))
			continue;
		std::error_code ec;
		const std::filesystem::path dir(reinterpret_cast<const char8_t*>(folder));
		for (std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
		{
			const std::u8string u8 = it->path().filename().u8string();
			const std::string file = lower(std::string(u8.begin(), u8.end()));
			if (file.size() < 5 || file.compare(file.size() - 4, 4, ".zip") != 0)
				continue;
			const std::string name = file.substr(0, file.size() - 4);
			if (custom_name(name) && games.count(game_of(name)) && !own_driver(name))
				names.insert(name);
		}
	}
	on_path.clear();
	std::vector<custom*> there;
	for (const std::string& name : names)
	{
		const int path = folder_of(name);
		if (path < 0)
			continue;
		listed l;
		if (custom* const c = load(path, name, l))
			there.push_back(c);
		else if (l.problem.empty())
			continue; // not a custom
		else
			libpinmame_log_error("custom %s does not run: %s", name.c_str(), l.problem.c_str());
		on_path.push_back(std::move(l));
	}
	// those that are gone leave the list
	int at = own_drivers();
	for (int i = at; drivers[i]; i++)
	{
		bool stays = false;
		for (const custom* const c : there)
			stays = stays || lower(drivers[i]->name) == c->name;
		if (stays)
			drivers[at++] = drivers[i];
	}
	for (int i = at; drivers[i]; i++)
		drivers[i] = nullptr;
	for (custom* const c : there)
		put(c);
	entries.clear();
	for (listed& l : on_path)
	{
		l.entry = { l.name.c_str(), l.base.c_str(), l.title.c_str(), l.version.c_str(), l.date.c_str(), l.problem.empty() ? nullptr : l.problem.c_str() };
		entries.push_back(l.entry);
	}
}

extern "C" int customs_coils(const char* const driver, const customs_coil** const coils)
{
	const std::string name = lower(driver ? driver : "");
	const std::lock_guard lock(customs_mutex);
	// the one in drivers[]: an older zip's of that name is kept too
	for (const auto& c : made)
		for (int i = own_drivers(); c->name == name && drivers[i]; i++)
			if (drivers[i] == &c->driver && !c->coil_list.empty())
			{
				*coils = c->coil_list.data();
				return static_cast<int>(c->coil_list.size());
			}
	*coils = nullptr;
	return 0;
}

extern "C" int customs_count(void) { return static_cast<int>(entries.size()); }

extern "C" const customs_entry* customs_get(const int index)
{
	return index >= 0 && index < static_cast<int>(entries.size()) ? &entries[index] : nullptr;
}
