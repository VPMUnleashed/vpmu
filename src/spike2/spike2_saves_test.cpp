// license:BSD-3-Clause

// Checks the saves of a set with more than one code (spike2_saves.h). Needs nothing. Exits with 0 when all checks pass.

#include "spike2_saves.h"

#include <cstdio>

using bytes = spike2_saves::bytes;

static int g_failures = 0;
static void expect(const char *label, bool ok)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
	if (!ok) g_failures++;
}

static void put(bytes &out, size_t v, int n) { for (int i = 0; i < n; i++) out.push_back(uint8_t(v >> (8 * i))); }
static void file(bytes &out, const std::string &path, const std::string &data)
{
	out.push_back(1);
	put(out, path.size(), 2);
	out.insert(out.end(), path.begin(), path.end());
	put(out, data.size(), 4);
	out.insert(out.end(), data.begin(), data.end());
}
// an NVRAM block: a game's scores, the chooser's last choice ("" for none), the EEPROMs
static bytes block(const std::string &scores, const std::string &last, const std::string &eeprom)
{
	bytes files = { 'S', '1', 'N', 'V', 1 };
	if (!last.empty()) file(files, "/data/codeselect.last", last);
	if (!scores.empty()) file(files, "/data/nv/game/NVM", scores);
	bytes out = { 'S', '1', 'S', 'T', 1 };
	put(out, files.size(), 4);
	out.insert(out.end(), files.begin(), files.end());
	put(out, eeprom.size(), 4);
	out.insert(out.end(), eeprom.begin(), eeprom.end());
	return out;
}
static bool has(const bytes &b, const std::string &text) { return std::string(b.begin(), b.end()).find(text) != std::string::npos; }

int main()
{
	const std::vector<std::string> titles = { "Movie", "Sound", "Stock" };
	const std::vector<std::string> conf = spike2_saves::titles_of(
		"# image=no|No|\nimage=/dev/mmcblk0p3|Movie|LE|art0.png||\r\n image = /dev/mmcblk0p7:img1|Sound\nimages=5\nimage=x\ndefault=0\n");
	expect("the titles of a list", conf == std::vector<std::string>({ "Movie", "Sound", "" }));

	{ // a new machine
		spike2_saves s(titles, nullptr, 0);
		expect("new: nothing to start with", s.of(0).empty() && s.of_menu().empty() && s.file().empty());
		s.keep_menu(block("", "1", "E0"));
		expect("new: the chooser's choice alone goes on", has(s.of(1), "codeselect.last") && !has(s.of(1), "E0"));
		s.keep(1, block("sound scores", "1", "E1"));
		const bytes f = s.file();
		expect("the file starts with the last code's block", has(bytes(f.begin(), f.begin() + 120), "sound scores"));
		spike2_saves t(titles, f.data(), f.size());
		expect("each code its own", has(t.of(1), "sound scores") && has(t.of(1), "E1") && !has(t.of(0), "sound scores") && !has(t.of(2), "sound scores"));
		expect("the chooser starts with the last code's", has(t.of_menu(), "sound scores"));
	}
	{ // the save of a VPMU whose codes shared one
		const bytes old = block("shared scores", "0", "EE");
		spike2_saves s(titles, old.data(), old.size());
		expect("shared: every code starts from it", has(s.of(0), "shared scores") && has(s.of(1), "shared scores") && has(s.of(2), "EE"));
		s.keep_menu(block("shared scores", "2", "EE"));
		s.keep(2, block("stock scores", "2", "ES"));
		const bytes f = s.file();
		spike2_saves t(titles, f.data(), f.size());
		expect("shared: the code played goes its own way", has(t.of(2), "stock scores") && !has(t.of(2), "shared scores"));
		expect("shared: the others still start from it", has(t.of(0), "shared scores") && !has(t.of(0), "stock scores"));
		t.keep(0, block("movie scores", "0", "EM"));
		t.keep_menu(block("movie scores", "1", "EM"));
		const bytes g = t.file();
		spike2_saves u(titles, g.data(), g.size());
		expect("three apart", has(u.of(0), "movie scores") && has(u.of(1), "shared scores") && has(u.of(2), "stock scores"));
		expect("the chooser's choice is the newest in each", u.of(2) == block("stock scores", "", "ES") || has(u.of(2), std::string("codeselect.last\1\0\0\0" "1", 20)));
		expect("kept and read again is the same file", u.file() == g);

		// an update: the codes change places, one is new, one gone
		spike2_saves v({ "Stock", "Movie", "Fourth" }, g.data(), g.size());
		expect("moved codes keep theirs", has(v.of(0), "stock scores") && has(v.of(1), "movie scores"));
		expect("a new code starts from the shared one", has(v.of(2), "shared scores"));
		spike2_saves w({ "Movie, second cut", "Sound" }, g.data(), g.size());
		expect("a renamed code at its place keeps its own", has(w.of(0), "movie scores"));
		const bytes h = w.file();
		spike2_saves x(titles, h.data(), h.size());
		expect("a code that comes back has its own", has(x.of(2), "stock scores"));
	}
	{ // not a block
		const std::string junk = "junk";
		spike2_saves s(titles, reinterpret_cast<const uint8_t *>(junk.data()), junk.size());
		expect("junk goes on as it is, for the machine to refuse", s.of(0) == bytes(junk.begin(), junk.end()));
		const bytes one = block("x", "0", "E");
		spike2_saves t(titles, one.data(), one.size() - 1);
		expect("a cut block too", t.of(0).size() == one.size() - 1);
	}
	std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "OK", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
