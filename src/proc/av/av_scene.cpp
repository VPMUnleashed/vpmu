// license:BSD-3-Clause

#include "av_scene.h"
#include "av_files.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>

namespace vpmu_proc {

uint32_t av_random_seed()
{
	const char *e = std::getenv("VPMU_PROC_AV_SEED");
	return e && *e ? uint32_t(std::strtoul(e, nullptr, 10)) : uint32_t(std::random_device()());
}

namespace {

const char *const k_audio_kinds[] = { "Sound", "SoundSet", "SoundSequence", "Channel", "ChannelGroup" };
const char *const k_visual_kinds[] = { "Container", "Text", "Video", "Image", "Rectangle" };

bool visual(const std::string &kind)
{
	for (const char *k : k_visual_kinds) if (kind == k) return true;
	return false;
}

// the order of a container's: z, then as defined
bool below(const std::pair<double, av_obj *> &a, const std::pair<double, av_obj *> &b)
{
	return a.first != b.first ? a.first < b.first : a.second->order < b.second->order;
}

std::string trim_lower(const std::string &s)
{
	size_t a = 0, b = s.size();
	while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
	while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
	std::string out = s.substr(a, b - a);
	for (char &c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
	return out;
}

// the defs' comments: a line starting with #
std::string strip_comments(const std::string &text)
{
	std::string out;
	out.reserve(text.size());
	size_t at = 0;
	while (at < text.size()) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos) end = text.size();
		size_t p = at;
		while (p < end && (text[p] == ' ' || text[p] == '\t' || text[p] == '\r')) p++;
		if (p >= end || text[p] != '#') out.append(text, at, end - at);
		out += '\n';
		at = end + 1;
	}
	return out;
}

// "20+100", "{$PRIORITY_X}+100" once its global is in: digits and + - * / only
bool arith(const std::string &s, double &out)
{
	size_t i = 0;
	auto skip = [&] { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++; };
	auto number = [&](double &v) -> bool {
		skip();
		const char *start = s.c_str() + i;
		char *end = nullptr;
		v = strtod(start, &end);
		if (end == start) return false;
		i += size_t(end - start);
		return true;
	};
	auto term = [&](double &v) -> bool {
		if (!number(v)) return false;
		for (;;) {
			skip();
			if (i >= s.size() || (s[i] != '*' && s[i] != '/')) return true;
			const char op = s[i++];
			double r;
			if (!number(r)) return false;
			v = op == '*' ? v * r : (r != 0 ? v / r : 0);
		}
	};
	double v;
	if (!term(v)) return false;
	for (;;) {
		skip();
		if (i >= s.size()) break;
		if (s[i] != '+' && s[i] != '-') return false;
		const char op = s[i++];
		double r;
		if (!term(r)) return false;
		v = op == '+' ? v + r : v - r;
	}
	out = v;
	return true;
}

double ease(const std::string &name, double p)
{
	if (name.empty() || name == "linear") return p;
	int k = 0;
	if (name.find("Quad") != std::string::npos) k = 2;
	if (name.find("Cubic") != std::string::npos) k = 3;
	if (name.find("Quart") != std::string::npos) k = 4;
	if (name.find("Quint") != std::string::npos) k = 5;
	const double pi = 3.14159265358979323846;
	const bool in_out = name.compare(0, 5, "inOut") == 0, in = !in_out && name.compare(0, 2, "in") == 0;
	const bool out = name.compare(0, 3, "out") == 0;
	if (k == 0) {
		if (name.find("Sine") == std::string::npos) return p;
		if (in_out) return -(std::cos(pi * p) - 1) / 2;
		if (in) return 1 - std::cos(p * pi / 2);
		return std::sin(p * pi / 2);
	}
	if (in_out) return p < 0.5 ? std::pow(2.0, k - 1) * std::pow(p, k) : 1 - std::pow(-2 * p + 2, k) / 2;
	if (in) return std::pow(p, k);
	if (out) return 1 - std::pow(1 - p, k);
	return p;
}

// a hex colour "RRGGBB" / "RRGGBBAA" (a "#" before it allowed) as numbers
bool hex_color(const json &v, std::vector<double> &out)
{
	if (!v.is_string()) return false;
	std::string h = v.get<std::string>();
	while (!h.empty() && (h[0] == ' ' || h[0] == '#')) h.erase(0, 1);
	while (!h.empty() && h.back() == ' ') h.pop_back();
	if (h.size() != 6 && h.size() != 8) return false;
	out.clear();
	for (size_t i = 0; i < h.size(); i += 2) {
		char *end = nullptr;
		const std::string pair = h.substr(i, 2);
		const long c = strtol(pair.c_str(), &end, 16);
		if (!end || *end) return false;
		out.push_back(double(c));
	}
	return true;
}

json lerp_value(const json &s, const json &e, double q)
{
	if (s.is_boolean() || e.is_boolean() || s.is_null() || e.is_null()) return q >= 1.0 ? e : s;
	std::vector<double> cs, ce;
	if (hex_color(s, cs) && hex_color(e, ce)) {
		const size_t n = std::max(cs.size(), ce.size());
		cs.resize(n, 255);
		ce.resize(n, 255);
		json out = json::array();
		for (size_t i = 0; i < n; i++) out.push_back(std::round(cs[i] + (ce[i] - cs[i]) * q));
		return out;
	}
	// the start says what the values are: whole numbers from a whole one to the last, which one with a fraction is not read
	// as (the maker's reader takes the low half of its double's bits: 0 for 2.5 or 120.0); else none is whole, nor the end
	if (s.is_number_integer() && e.is_number()) {
		long long end = 0;
		if (e.is_number_integer()) end = e.get<long long>();
		else {
			const double d = e.get<double>();
			int32_t low;
			memcpy(&low, &d, sizeof low);
			end = low;
		}
		if (q >= 1.0) return end;
		return s.get<long long>() + (long long)((double(end) - s.get<double>()) * q);
	}
	if (s.is_number() && e.is_number()) return q >= 1.0 ? e.get<double>() : s.get<double>() + (e.get<double>() - s.get<double>()) * q;
	if (s.is_array() && e.is_array() && s.size() == e.size()) {
		json out = json::array();
		for (size_t i = 0; i < s.size(); i++) out.push_back(lerp_value(s[i], e[i], q));
		return out;
	}
	return q >= 1.0 ? e : s;
}

} // namespace

av_scene::av_scene(av_files &files, log_fn log, int version) : m_files(files), m_log(std::move(log)), m_v16(version >= k_version_16b), m_v171(version >= k_version_171)
{
	m_all.emplace_back(new av_obj);
	m_root = m_all.back().get();
	m_root->kind = "Container";
	m_root->id = "__root__";
	m_root->enabled = true;
	m_root->geo.w = 1366;
	m_root->geo.h = 768;
	m_globals["SYMBOL_COPYRIGHT"] = "\xC2\xA9";
	m_globals["SYMBOL_REGISTERED"] = "\xC2\xAE";
	m_globals["SYMBOL_TRADEMARK"] = "\xE2\x84\xA2";
}

av_scene::~av_scene() {}

void av_scene::warn_once(const std::string &key, const std::string &msg)
{
	if (m_warned.insert(key).second && m_log) m_log(msg);
}

bool av_scene::is_audio(const std::string &kind) const
{
	for (const char *k : k_audio_kinds) if (kind == k) return true;
	return false;
}

// ---------------------------------------------------------------- loading
bool av_scene::load_root(std::string &error)
{
	const av_blob root = m_files.get("ROOT");
	if (!root) { error = "the display's assets have no ROOT"; return false; }
	const std::string text(reinterpret_cast<const char *>(root.data), root.size);
	int files = 0;
	for (size_t at = 0; at < text.size();) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos) end = text.size();
		std::string line = text.substr(at, end - at);
		at = end + 1;
		while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
		size_t p = 0;
		while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) p++;
		if (line.compare(p, 5, "JSON ") != 0) continue;
		std::string rel = line.substr(p + 5);
		while (!rel.empty() && rel[0] == ' ') rel.erase(0, 1);
		load_file(rel);
		files++;
	}
	if (m_screens.empty()) add_screens(json::array({ { { "main", { { "width", 1366 }, { "height", 768 } } } } }));
	if (m_log) m_log("display: " + std::to_string(files) + " definition files, " + std::to_string(m_objs.size()) + " named objects, "
		+ std::to_string(m_all.size()) + " in all; screen " + std::to_string(m_screens[0].width) + "x" + std::to_string(m_screens[0].height));
	for (size_t i = 0; i < m_screens.size(); i++) show_defined(m_screens[i].root);
	return true;
}

void av_scene::load_file(const std::string &rel)
{
	const av_blob b = m_files.get(rel);
	if (!b) { warn_once("def:" + rel, "display: definition file " + rel + " is not in the set"); return; }
	json data;
	try {
		data = json::parse(strip_comments(std::string(reinterpret_cast<const char *>(b.data), b.size)));
	} catch (const std::exception &e) {
		warn_once("def:" + rel, "display: definition file " + rel + ": " + e.what());
		return;
	}
	if (!data.is_array()) data = json::array({ data });
	av_obj *cur = m_root;
	for (const json &item : data) cur = define(item, cur);
}

// ---------------------------------------------------------------- ids and values
const av_obj *av_scene::named_ancestor(const av_obj *o) const
{
	while (o && o != m_root) {
		if (!o->id.empty()) return o;
		o = o->parent;
	}
	return nullptr;
}

std::string av_scene::full_id(const std::string &rid, const av_obj *context) const
{
	if (!rid.empty() && rid[0] == '.') {
		const av_obj *a = named_ancestor(context);
		return (a ? a->id : std::string()) + rid;
	}
	return rid;
}

av_obj *av_scene::lookup(const std::string &rid, const av_obj *context) const
{
	if (rid.empty()) return nullptr;
	const std::string fid = context ? full_id(rid, context) : rid;
	auto it = m_objs.find(fid);
	if (it == m_objs.end() && fid != rid) it = m_objs.find(rid);
	return it == m_objs.end() ? nullptr : it->second;
}

const av_obj *av_scene::font(const std::string &id) const
{
	auto it = m_fonts.find(id);
	return it == m_fonts.end() ? nullptr : it->second;
}

const av_obj *av_scene::sheet(const std::string &id) const
{
	auto it = m_sheets.find(id);
	return it == m_sheets.end() ? nullptr : it->second;
}

// a text with its settings ({$NAME}) filled in, as the display program does it: from 1.6B on until nothing changes any
// more, so a setting may name others; 1.1.3 goes once through the settings, in the order of their names. A name that is no
// setting stays as it is
std::string av_scene::subst(const std::string &s) const
{
	if (s.find("{$") == std::string::npos) return s;
	std::string out = s;
	if (!m_v16) {
		for (auto g = m_globals.begin(); g != m_globals.end() && out.find("{$") != std::string::npos; ++g) {
			const std::string mark = "{$" + g->first + "}";
			for (size_t a = out.find(mark); a != std::string::npos; a = out.find(mark, a + g->second.size())) out.replace(a, mark.size(), g->second);
		}
		return out;
	}
	// (a setting that names itself would never end)
	int left = 1000;
	for (size_t a = out.find("{$"); a != std::string::npos && left > 0; ) {
		const size_t b = out.find('}', a + 2);
		if (b == std::string::npos) break;
		const auto g = m_globals.find(out.substr(a + 2, b - a - 2));
		if (g == m_globals.end()) {
			a = out.find("{$", a + 2);
			continue;
		}
		out.replace(a, b + 1 - a, g->second);
		left--;
		a = out.find("{$");   // from the start: what is filled in may complete a name before it
	}
	return out;
}

json av_scene::subst(const json &v) const
{
	if (v.is_string()) {
		const std::string &s = v.get_ref<const std::string &>();
		if (s.find("{$") != std::string::npos) return subst(s);
	}
	return v;
}

json av_scene::get(const av_obj *o, const char *name) const
{
	if (!o) return json();
	const auto it = o->attrs.find(name);
	if (it != o->attrs.end()) return subst(*it);
	if (!o->styled) return json();
	const auto st = o->styled->find(name);
	return st == o->styled->end() ? json() : subst(st->second);
}

double av_scene::to_num(const json &v, double def)
{
	if (v.is_number()) return v.get<double>();
	if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
	if (v.is_string()) {
		const std::string &s = v.get_ref<const std::string &>();
		const char *start = s.c_str();
		char *end = nullptr;
		const double d = strtod(start, &end);
		if (end != start) {
			while (*end == ' ') end++;
			if (!*end) return d;
		}
		double r;
		if (arith(s, r)) return r;
	}
	return def;
}

double av_scene::num(const av_obj *o, const char *name, double def) const
{
	const json v = get(o, name);
	return v.is_null() ? def : to_num(v, def);
}

bool av_scene::truthy(const json &v)
{
	if (v.is_boolean()) return v.get<bool>();
	if (v.is_number()) return v.get<double>() != 0;
	if (v.is_string()) {
		const std::string t = trim_lower(v.get<std::string>());
		return !(t == "false" || t == "0" || t == "no" || t == "off" || t.empty() || t == "none" || t == "null");
	}
	if (v.is_null()) return false;
	return !v.empty();
}

bool av_scene::flag(const av_obj *o, const char *name, bool def) const
{
	const json v = get(o, name);
	return v.is_null() ? def : truthy(v);
}

std::string av_scene::str(const av_obj *o, const char *name, const std::string &def) const
{
	const json v = get(o, name);
	if (v.is_string()) return v.get<std::string>();
	if (v.is_number_integer()) return std::to_string(v.get<long long>());
	if (v.is_number()) {
		char b[32];
		snprintf(b, sizeof b, "%g", v.get<double>());
		return b;
	}
	return def;
}

// ---------------------------------------------------------------- where an object lies
// x, y, width, height: a whole number of pixels, or its text; "NN%" of side. As the display program reads them, a
// number with a fraction is 0
int av_scene::pixels(const json &v, int side, int def) const
{
	if (v.is_number_integer()) return int(v.get<long long>());
	if (!v.is_string()) return 0;
	const std::string s = subst(v.get_ref<const std::string &>());
	char *end = nullptr;
	const long n = strtol(s.c_str(), &end, 10);
	if (end == s.c_str()) return def;
	return s.back() == '%' ? int((long long)n * side / 100) : int(n);
}

av_rect av_scene::container_rect(const av_obj *o) const
{
	if (o->parent) return av_within(container_rect(o->parent), o->geo, o->geo.w, o->geo.h);
	av_rect r;
	r.w = o->geo.w;
	r.h = o->geo.h;
	return r;
}

void av_scene::place_attr(av_obj *o, const std::string &k, const json &v)
{
	av_geom &g = o->geo;
	m_changes++;
	const bool across = k == "x" || k == "width" || k == "halign";
	if (across || k == "y" || k == "height" || k == "valign") {
		int side = 0;
		av_rect in;
		if (o->parent && v.is_string()) {
			in = container_rect(o->parent);
			side = across ? in.w : in.h;
		}
		if (k == "x") g.x = pixels(v, side, g.x);
		else if (k == "y") g.y = pixels(v, side, g.y);
		else if (k == "width") g.w = pixels(v, side, g.w);
		else if (k == "height") g.h = pixels(v, side, g.h);
		else {
			const std::string s = v.is_string() ? subst(v.get_ref<const std::string &>()) : std::string();
			int &a = across ? g.ax : g.ay;
			if (s == "center" || s == "middle") a = 2;
			else if (s == (across ? "right" : "bottom")) a = 3;
			else if (m_v16 && !s.empty() && s.back() == '%') {
				const int own = across ? int(float(g.w) * (g.sx * in.cx)) : int(float(g.h) * (g.sy * in.cy));
				(across ? g.x : g.y) = std::max(0, pixels(v, side, 0) - own / 2);
			} else a = 1;
		}
	} else if (k == "scale" || k == "scale_x" || k == "scale_y") {
		float s = 0;
		if (v.is_number()) s = v.get<float>();
		else if (v.is_string()) s = strtof(subst(v.get_ref<const std::string &>()).c_str(), nullptr);
		if (k != "scale_y") g.sx = s;
		if (k != "scale_x") g.sy = s;
	} else if (o->kind == "Text" && (k == "textColor" || k == "fillColor")) o->ink = v;
}

// what a "style" gives: a style, or a list of them, one over the other; a style's own values over those of the styles it
// names. Only those defined by now count, and a "{$NAME}" in the name of one is not filled in
void av_scene::styled(const json &style, std::map<std::string, json> &out) const
{
	const json list = style.is_array() ? style : json::array({ style });
	for (const json &s : list) {
		if (!s.is_string()) continue;
		auto so = m_styles.find(s.get_ref<const std::string &>());
		if (so == m_styles.end()) continue;
		const json &a = so->second->attrs;
		if (so->second->styled) for (const auto &kv : *so->second->styled) out[kv.first] = kv.second;
		for (auto kv = a.begin(); kv != a.end(); ++kv) if (kv.key() != "id" && kv.key() != "style") out[kv.key()] = kv.value();
	}
}

void av_scene::place(av_obj *o)
{
	if (o->styled) for (const auto &kv : *o->styled) place_attr(o, kv.first, kv.second);
	if (m_v16) {
		for (auto kv = o->attrs.begin(); kv != o->attrs.end(); ++kv) place_attr(o, kv.key(), kv.value());
	} else {
		std::map<std::string, json> by_name;
		for (auto kv = o->attrs.begin(); kv != o->attrs.end(); ++kv) by_name[kv.key()] = kv.value();
		for (const auto &kv : by_name) place_attr(o, kv.first, kv.second);
	}
	if (o->kind == "Image" || !o->parent) return;
	if (!o->geo.w) o->geo.w = o->parent->geo.w;
	if (!o->geo.h) o->geo.h = o->parent->geo.h;
}

av_callbacks av_scene::parse_callbacks(const json &v)
{
	av_callbacks out;
	if (v.is_null()) return out;
	const json items = v.is_array() ? v : json::array({ v });
	for (const json &it : items) {
		if (it.is_boolean()) continue;
		if (it.is_number()) out[int(it.get<double>())];
		else if (it.is_string()) {
			const std::string &s = it.get_ref<const std::string &>();
			char *end = nullptr;
			const long f = strtol(s.c_str(), &end, 10);
			if (end != s.c_str() && !*end) out[int(f)];
		} else if (it.is_object()) {
			for (auto kv = it.begin(); kv != it.end(); ++kv) {
				char *end = nullptr;
				const long f = strtol(kv.key().c_str(), &end, 10);
				if (end == kv.key().c_str() || *end) continue;
				std::vector<json> &list = out[int(f)];
				if (kv.value().is_array()) {
					for (const json &a : kv.value()) if (a.is_object() && !a.empty()) list.push_back(a);
				} else if (kv.value().is_object() && !kv.value().empty()) list.push_back(kv.value());
			}
		}
	}
	return out;
}

// ---------------------------------------------------------------- definitions
av_obj *av_scene::screen_root(const std::string &name) const
{
	std::string n = name.compare(0, 7, "Screen_") == 0 ? name.substr(7) : name;
	for (const av_screen &s : m_screens) if (s.name == n) return s.root;
	return n == "main" ? m_root : nullptr;
}

bool av_scene::default_enabled(const av_obj *o) const
{
	const json v = get(o, "enabled");
	return v.is_null() ? on_by_kind(o) : truthy(v);
}

bool av_scene::on_by_kind(const av_obj *o)
{
	return !(o->kind == "Container" || o->kind == "Trigger" || o->kind == "Transformer");
}

av_obj *av_scene::define(const json &item, av_obj *cur)
{
	if (!item.is_object() || item.empty()) return cur;
	std::string kind;
	json a;
	if (item.size() == 1) {
		kind = item.begin().key();
		a = item.begin().value();
	} else {
		// e.g. {"Video": {...}, "enabled": false}: the kind is the capitalised key; the display program does not read the
		// others
		for (auto kv = item.begin(); kv != item.end(); ++kv)
			if (!kv.key().empty() && std::isupper(static_cast<unsigned char>(kv.key()[0]))) { kind = kv.key(); break; }
		if (kind.empty()) return cur;
		a = item[kind];
	}
	if (kind == "GLOBALS") { set_globals(a); return cur; }
	if (kind == "SCREENS") { add_screens(a); return cur; }
	if (kind == "setAttribute") { set_attribute(a); return cur; }
	if (!a.is_object()) return cur;
	m_all.emplace_back(new av_obj);
	av_obj *o = m_all.back().get();
	o->kind = kind;
	o->attrs = a;
	o->order = ++m_order;
	av_obj *parent = cur;
	auto c = a.find("container");
	if (c != a.end() && c->is_string() && kind != "Style" && kind != "Font" && kind != "Spritesheet") {
		const std::string name = subst(c->get<std::string>());
		av_obj *p = screen_root(name);
		if (!p) p = lookup(name, cur);
		if (!p) {
			warn_once("parent:" + name, "display: unknown container " + name + " for a " + kind);
			p = m_root;
		}
		parent = p;
	}
	auto id = a.find("id");
	if (id != a.end() && id->is_string()) o->id = full_id(id->get<std::string>(), parent);
	const auto style = a.find("style");
	if (style != a.end()) {   // read once, here, a style's own too: one defined or changed later does nothing to what is there
		auto &kept = m_styled[style->dump(-1, ' ', false, json::error_handler_t::replace)];
		if (!kept) {
			auto by_name = std::make_shared<std::map<std::string, json>>();
			styled(*style, *by_name);
			kept = by_name;
		}
		o->styled = kept;
	}
	if (kind == "Style") { m_styles[o->id] = o; m_styled.clear(); return cur; }
	if (kind == "Font") { m_fonts[o->id] = o; return cur; }
	if (kind == "Spritesheet") { m_sheets[o->id] = o; return cur; }
	if (!o->id.empty()) m_objs[o->id] = o;   // a later definition wins
	if (is_audio(kind)) {
		if (!o->id.empty()) m_audio[o->id] = o;
		return cur;
	}
	o->parent = parent;
	parent->children.push_back(o);
	place(o);
	o->geo.tx = o->geo.ax;
	o->geo.ty = o->geo.ay;
	o->enabled = default_enabled(o);
	if (o->enabled && parent->shown) show_defined(o);
	if (!m_v16 && o->enabled != on_by_kind(o)) push_sync(o, o->enabled, true);
	return kind == "Container" ? o : cur;
}

void av_scene::add_screens(const json &items)
{
	const json list = items.is_array() ? items : json::array({ items });
	for (const json &it : list) {
		if (!it.is_object()) continue;
		for (auto kv = it.begin(); kv != it.end(); ++kv) {
			const std::string &name = kv.key();
			bool known = false;
			for (const av_screen &s : m_screens) known = known || s.name == name;
			if (known) continue;
			av_screen s;
			s.name = name;
			s.root = m_root;
			if (!m_screens.empty()) {
				m_all.emplace_back(new av_obj);
				s.root = m_all.back().get();
				s.root->kind = "Container";
				s.root->id = "__screen_" + name + "__";
				s.root->enabled = true;
			}
			if (kv.value().is_object()) {
				const auto side = [&](const char *k, int def) {
					const double n = to_num(kv.value().value(k, json(def)), def);
					return n >= 1 && n <= 8192 ? int(n) : def;
				};
				s.width = side("width", s.width);
				s.height = side("height", s.height);
			}
			s.root->geo.w = s.width;
			s.root->geo.h = s.height;
			m_screens.push_back(s);
		}
	}
}

void av_scene::set_globals(const json &items)
{
	const json list = items.is_array() ? items : json::array({ items });
	for (const json &kv : list) {
		if (!kv.is_object()) continue;
		for (auto it = kv.begin(); it != kv.end(); ++it) {
			const json &v = it.value();
			if (v.is_string()) m_globals[it.key()] = v.get<std::string>();
			else if (v.is_number_integer()) m_globals[it.key()] = std::to_string(v.get<long long>());
			else m_globals[it.key()] = v.dump();
		}
	}
	m_changes++;
}

// ---------------------------------------------------------------- the game's messages
void av_scene::handle(const json &msg)
{
	if (!msg.is_object()) return;
	for (auto kv = msg.begin(); kv != msg.end(); ++kv) {
		if (kv.key() == "setAttribute") set_attribute(kv.value());
		else if (kv.key() == "GLOBALS") set_globals(kv.value());
		else define(json { { kv.key(), kv.value() } }, m_root);
	}
}

void av_scene::set_attribute(const json &a)
{
	if (!a.is_object()) return;
	auto idv = a.find("id");
	const std::string rid = idv != a.end() && idv->is_string() ? idv->get<std::string>() : std::string();
	auto it = m_objs.find(rid);
	av_obj *o = it == m_objs.end() ? nullptr : it->second;
	if (!o) {
		if (!rid.empty() && (a.contains("play") || a.contains("stop"))) {
			if (audio) audio(rid, a);   // a channel group, ...
			return;
		}
		std::string keys;
		for (auto kv = a.begin(); kv != a.end(); ++kv) if (kv.key() != "id") keys += (keys.empty() ? "" : ",") + kv.key();
		warn_once("noid:" + rid, "display: setAttribute for an unknown id " + rid + " (" + keys + ")");
		return;
	}
	auto del = a.find("deleted");
	if (del != a.end() && truthy(*del)) { remove(o); return; }
	const auto style = a.find("style");   // first, wherever it stands: the rest counts over it
	if (style != a.end()) set_attr(o, "style", *style);
	for (auto kv = a.begin(); kv != a.end(); ++kv)
		if (kv.key() != "id" && kv.key() != "style") set_attr(o, kv.key(), kv.value());
}

void av_scene::remove(av_obj *o)
{
	if (o->parent) {
		auto &k = o->parent->children;
		k.erase(std::remove(k.begin(), k.end(), o), k.end());
	}
	auto it = m_objs.find(o->id);
	if (!o->id.empty() && it != m_objs.end() && it->second == o) m_objs.erase(it);
	o->enabled = false;
	if (o->shown) hide(o);
}

void av_scene::set_attr(av_obj *o, const std::string &k, const json &v)
{
	if (is_audio(o->kind)) {
		if (audio) {
			if (k == "enabled") audio(o->id, json { { truthy(v) ? "play" : "stop", true } });
			else audio(o->id, json { { k, v } });
		}
		return;
	}
	if (o->kind == "Trigger") {
		if (k == "enabled" && truthy(v)) run_actions(o, get(o, "onActivate"));
		else if (k != "enabled") o->attrs[k] = v;
		return;
	}
	if (k == "style") {   // given later: what it gives is set on the object, by name, over what it has; the rest stays
		std::map<std::string, json> by_name;
		styled(v, by_name);
		for (const auto &kv : by_name) set_attr(o, kv.first, kv.second);
		return;
	}
	if (k == "enabled") { set_enabled(o, truthy(v)); return; }
	if (k == "enableOnlyChild") { enable_only_child(o, v); return; }
	if (k == "enableRandomChild") {
		std::vector<av_obj *> kids;
		for (av_obj *c : o->children) if (visual(c->kind)) kids.push_back(c);
		if (truthy(v) && !kids.empty()) {
			static std::mt19937 rng(av_random_seed());
			av_obj *pick = kids[std::uniform_int_distribution<size_t>(0, kids.size() - 1)(rng)];
			for (av_obj *c : kids) set_attr(c, "enabled", c == pick);
		}
		return;
	}
	if (k == "play" || k == "stop") {
		if (audio) audio(o->id, json { { k, v } });
		return;
	}
	o->attrs[k] = v;
	place_attr(o, k, v);
	if (k == "text") o->dirty = true;
	if (k == "frameIndex" && o->kind == "Image") o->seek = int(to_num(subst(v), -1));   // (in a definition it does nothing)
}

void av_scene::enable_only_child(av_obj *o, const json &ref)
{
	const std::string r = ref.is_string() ? ref.get<std::string>() : ref.dump();
	av_obj *child = lookup(r, o);
	if (!child) {
		auto it = m_objs.find(o->id + "." + r);
		if (it != m_objs.end()) child = it->second;
	}
	if (!child || child->parent != o) {
		child = nullptr;
		for (av_obj *c : o->children) {
			if (c->id.empty()) continue;
			if (c->id == r || (c->id.size() > r.size() && c->id.compare(c->id.size() - r.size() - 1, std::string::npos, "." + r) == 0)) {
				child = c;
				break;
			}
		}
	}
	if (!child) warn_once("eoc:" + o->id + ":" + r, "display: enableOnlyChild: " + o->id + " has no child " + r);
	for (av_obj *c : o->children) {
		if (c == child) set_attr(c, "enabled", true);
		else if (!c->id.empty() && visual(c->kind)) set_attr(c, "enabled", false);
	}
}

void av_scene::run_actions(av_obj *owner, const json &actions)
{
	if (actions.is_null()) return;
	const json list = actions.is_array() ? actions : json::array({ actions });
	for (const json &act : list) {
		if (!act.is_object()) continue;
		auto sa = act.find("setAttribute");
		if (sa != act.end()) { set_attribute(*sa); continue; }
		auto idv = act.find("id");
		av_obj *target = owner;
		if (idv != act.end() && idv->is_string()) {
			target = lookup(idv->get<std::string>(), owner);
			if (!target) {
				warn_once("act:" + idv->get<std::string>(), "display: action target " + idv->get<std::string>() + " not found");
				continue;
			}
		}
		for (auto kv = act.begin(); kv != act.end(); ++kv)
			if (kv.key() != "id") set_attr(target, kv.key(), kv.value());
	}
}

void av_scene::fire_callbacks(av_obj *o, const av_callbacks &cbs, int frame)
{
	auto it = cbs.find(frame);
	if (it == cbs.end()) return;
	if (!o->id.empty() && send_event) send_event(json { { "frameCallback", { { "id", o->id }, { "frameIndex", frame } } } });
	if (!it->second.empty()) {
		const std::vector<json> acts = it->second;   // the actions may change the object's callbacks
		for (const json &a : acts) run_actions(o, a);
	}
}

// ---------------------------------------------------------------- transformers
void av_scene::start_transformer(av_obj *tr)
{
	tr->running = tr->fresh = true;   // (what the same message sets after "enabled" counts too)
	tr->t = tr->cycle = 0;
	tr->from.clear();
}

// a count of frames or passes: a whole number (or its text); the display program takes no other
int av_scene::count(const av_obj *o, const char *name, int def) const
{
	const json v = get(o, name);
	if (v.is_null()) return def;
	return v.is_number_float() ? 0 : int(to_num(v, def));
}

void av_scene::tick_transformer(av_obj *tr)
{
	const std::string tname = str(tr, "target");
	av_obj *target = lookup(tname, tr->parent);
	if (!target) {
		warn_once("trt:" + tname, "display: transformer target " + tname + " not found");
		tr->running = false;
		return;
	}
	if (tr->fresh) {
		tr->fresh = false;
		tr->t = -std::max(0, count(tr, "deferStart", 0));
		json cb = get(tr, "frameCallbacks");
		if (cb.is_null()) cb = get(tr, "frameCallback");
		tr->cbs = parse_callbacks(cb);
	}
	const int t = tr->t++;
	if (t < 0) return;
	const int n = std::max(1, count(tr, "frameCount", 30));
	const bool bounce = flag(tr, "bounce", false);
	const int length = bounce ? 2 * n : n;          // a pass
	const bool last = t + 1 >= length;
	const int at = t < n || !bounce ? t : std::max(0, length - 1 - t);   // on the way back the same frames, last to first
	const std::string easing = str(tr, "easing");
	json specs = get(tr, "transform");
	if (specs.is_null()) specs = get(tr, "transforms");
	if (specs.is_object()) specs = json::array({ specs });
	if (specs.is_array()) {
		for (const json &spec : specs) {
			if (!spec.is_object()) continue;
			auto an = spec.find("attribute");
			if (an == spec.end() || !an->is_string()) continue;
			const std::string attr = an->get<std::string>();
			auto keys = spec.find("values");
			if (keys != spec.end() && keys->is_array() && !keys->empty()) {
				// keyframes: each {"value", "duration" (frames), "ramp"} holds its value, or slides to the next, which
				// it reaches on its last frame; after them all, the last one's
				int left = at;
				json v;
				bool set = false;
				for (size_t i = 0; i < keys->size(); i++) {
					const json &k = (*keys)[i];
					if (!k.is_object()) continue;
					const int dur = std::max(0, int(to_num(k.value("duration", json(0)), 0)));
					const json kv = subst(k.value("value", json()));
					if (left < dur) {
						if (truthy(k.value("ramp", json(false))) && i + 1 < keys->size() && (*keys)[i + 1].is_object())
							v = lerp_value(kv, subst((*keys)[i + 1].value("value", json())), left + 1 >= dur ? 1.0 : double(left) / dur);
						else v = kv;
						set = true;
						break;
					}
					left -= dur;
				}
				if (!set) v = keys->back().is_object() ? subst(keys->back().value("value", json())) : json();
				set_attr(target, attr, v);
				continue;
			}
			const double p = at + 1 >= n ? 1.0 : double(at) / n;
			// (what is no number stays as it starts when there is no second frame)
			const std::string e = spec.contains("easing") && spec["easing"].is_string() ? spec["easing"].get<std::string>() : easing;
			json s0 = subst(spec.value("start", json())), e0 = subst(spec.value("end", json()));
			if (s0.is_null()) {
				auto f = tr->from.find(attr);
				if (f == tr->from.end()) f = tr->from.emplace(attr, get(target, attr.c_str())).first;
				s0 = f->second;
			}
			set_attr(target, attr, n == 1 && !s0.is_number() && !s0.is_array() ? s0 : lerp_value(s0, e0, ease(e, p)));
		}
	}
	// the frame's callbacks: on the way there only, and the first frame's (0) only of a pass that follows another
	if (t < n && (t > 0 || tr->cycle > 0)) fire_callbacks(tr, tr->cbs, t);
	if (tr->fresh || !last) return;   // (it may have been started over)
	const json rp = get(tr, "repeat");
	const bool again = rp.is_boolean() ? rp.get<bool>() : tr->cycle < count(tr, "repeat", 0);
	if (again && !tr->running) return;
	if (again) {
		tr->cycle++;
		tr->t = 0;
		if (bounce) fire_callbacks(tr, tr->cbs, -1);
		return;
	}
	fire_callbacks(tr, tr->cbs, -1);   // also when its last frame hid it, as one that closes its own container does
	tr->running = false;   // (these cannot start it again)
	if (m_v171 && flag(tr, "autoDisable", false)) set_enabled(tr, false);
}

// ---------------------------------------------------------------- what shows and hides
void av_scene::set_enabled(av_obj *o, bool on)
{
	o->attrs["enabled"] = on;
	if (o->enabled == on) return;
	o->enabled = on;
	const bool was = o->shown;
	if (!on) {
		if (o->shown) hide(o);
	} else {
		if (o->kind == "Video" || o->kind == "Image" || o->kind == "Text") o->restart = true;
		if (o->parent && o->parent->shown && !o->shown) show(o);
	}
	if (m_v16 || m_depth > 200) return;
	m_depth++;
	if (!was && !o->shown) run_actions(o, get(o, on ? "onActivate" : "onDeactivate"));   // out of sight too
	if (o->enabled == on) push_sync(o, on);
	m_depth--;
}

// what its definition switches on: it shows, and what is in it, without actions of its own
void av_scene::show_defined(av_obj *o)
{
	const bool before = m_defining;
	m_defining = true;
	show(o);
	m_defining = before;
}

// o shows, and what is enabled in it: a container before what it holds, in the order of the definitions. What its
// onActivate does is done before the next one's turn
void av_scene::show(av_obj *o)
{
	if (m_depth > 200) {   // definitions that switch each other on and off without end
		warn_once("depth:" + o->id, "display: " + o->id + " is shown and hidden without end");
		return;
	}
	m_depth++;
	o->shown = true;
	m_shown++;
	m_shows++;
	if (o->kind == "Transformer") start_transformer(o);
	if (!m_defining) {
		run_actions(o, get(o, "onActivate"));
		if (o->shown && m_v16) push_sync(o, true);
	}
	if (o->shown && on_show) on_show(o);
	const std::vector<av_obj *> kids = o->children;   // an action may define or delete one
	for (av_obj *c : kids)
		if (o->shown && c->enabled && !c->shown && c->parent == o) show(c);
	m_depth--;
}

void av_scene::hide(av_obj *o)
{
	if (m_depth > 200) return;
	m_depth++;
	o->shown = false;
	m_shown--;
	o->running = false;
	run_actions(o, get(o, "onDeactivate"));
	if (m_v16) push_sync(o, false);
	if (!o->shown && on_hide) on_hide(o);
	const std::vector<av_obj *> kids = o->children;
	for (av_obj *c : kids)
		if (!o->shown && c->shown) hide(c);
	m_depth--;
}

// defining: by its definition (1.1.3): only to what is defined already
void av_scene::push_sync(av_obj *o, bool state, bool defining)
{
	const json sync = get(o, "enableSync");
	if (sync.is_null() || (sync.is_array() && sync.empty())) return;
	const json list = sync.is_array() ? sync : json::array({ sync });
	for (const json &r : list) {
		if (!r.is_string()) continue;
		const std::string ref = r.get<std::string>();
		av_obj *t = lookup(ref, o);
		if (defining && (!t || is_audio(t->kind))) continue;
		if (!t) {
			if (m_audio.count(ref)) { if (audio) audio(ref, json { { state ? "play" : "stop", true } }); }
			else warn_once("sync:" + ref, "display: enableSync target " + ref + " not found");
			continue;
		}
		if (is_audio(t->kind)) { if (audio) audio(t->id, json { { state ? "play" : "stop", true } }); }
		else set_attr(t, "enabled", state);
	}
}

// ---------------------------------------------------------------- a frame
std::vector<std::pair<double, av_obj *>> av_scene::by_z(const av_obj *o) const
{
	std::vector<std::pair<double, av_obj *>> at;
	for (av_obj *c : o->children)
		if (c->enabled && visual(c->kind)) at.emplace_back(num(c, "z", 0.0), c);
	std::stable_sort(at.begin(), at.end(), below);
	return at;
}

av_scene::kids_t av_scene::layers(const av_obj *o) const
{
	kids_t out;
	for (const auto &a : by_z(o)) out.push_back(a.second);
	return out;
}

void av_scene::step(av_obj *o)
{
	const kids_t all = o->children;   // a callback may define or delete one
	for (av_obj *c : all)
		if (c->kind == "Transformer" && c->shown && c->running) tick_transformer(c);
	std::vector<std::pair<double, av_obj *>> at = by_z(o);
	kids_t open;
	uint64_t shows = m_shows;
	const auto look = [&] {
		open.clear();
		for (const auto &a : at) open.push_back(a.second);
		if (uncover) uncover(open, container_rect(o));
	};
	look();
	for (size_t i = 0; i < at.size();) {
		const std::pair<double, av_obj *> now = at[i++];
		av_obj *c = now.second;
		const bool media = c->kind == "Video" || c->kind == "Image";
		if (!c->shown || (!media && c->kind != "Container") || std::find(open.begin(), open.end(), c) == open.end()) continue;
		if (media) {
			if (on_frame) on_frame(c);
		} else step(c);
		if (m_shows == shows) continue;
		shows = m_shows;   // what it showed further up has its turn too
		at = by_z(o);
		look();
		i = 0;
		while (i < at.size() && !below(now, at[i])) i++;
	}
}

void av_scene::tick()
{
	m_ticks++;
	m_ticking = true;
	for (size_t i = 0; i < m_screens.size(); i++) {
		const av_screen s = m_screens[i];
		if (!s.root->shown) show_defined(s.root);
		step(s.root);
	}
	m_ticking = false;
}

} // namespace vpmu_proc
