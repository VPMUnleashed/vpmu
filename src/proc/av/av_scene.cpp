// license:BSD-3-Clause

#include "av_scene.h"
#include "av_files.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <random>

namespace vpmu_proc {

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
	if (s.is_number() && e.is_number()) return s.get<double>() + (e.get<double>() - s.get<double>()) * q;
	if (s.is_array() && e.is_array() && s.size() == e.size()) {
		json out = json::array();
		for (size_t i = 0; i < s.size(); i++) out.push_back(lerp_value(s[i], e[i], q));
		return out;
	}
	return q >= 1.0 ? e : s;
}

} // namespace

av_scene::av_scene(av_files &files, log_fn log) : m_files(files), m_log(std::move(log))
{
	m_all.emplace_back(new av_obj);
	m_root = m_all.back().get();
	m_root->kind = "Container";
	m_root->id = "__root__";
	m_root->enabled = true;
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
		+ std::to_string(m_all.size()) + " in all; screen " + std::to_string(m_width) + "x" + std::to_string(m_height));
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

std::string av_scene::subst(const std::string &s) const
{
	if (s.find("{$") == std::string::npos) return s;
	std::string out;
	size_t at = 0;
	for (;;) {
		const size_t a = s.find("{$", at);
		if (a == std::string::npos) break;
		const size_t b = s.find('}', a + 2);
		if (b == std::string::npos) break;
		const std::string name = s.substr(a + 2, b - a - 2);
		bool ok = !name.empty();
		for (char c : name) ok = ok && (std::isalnum(static_cast<unsigned char>(c)) || c == '_');
		out.append(s, at, a - at);
		auto g = ok ? m_globals.find(name) : m_globals.end();
		if (g != m_globals.end()) out += g->second;
		else out.append(s, a, b + 1 - a);
		at = b + 1;
	}
	out.append(s, at, std::string::npos);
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

json av_scene::get_in(const json &attrs, const char *name, int depth, bool &found) const
{
	auto it = attrs.find(name);
	if (it != attrs.end()) { found = true; return subst(*it); }
	auto st = attrs.find("style");
	if (st == attrs.end() || depth > 8) { found = false; return json(); }
	const json list = st->is_array() ? *st : json::array({ *st });
	for (const json &s : list) {
		if (!s.is_string()) continue;
		auto so = m_styles.find(subst(s.get<std::string>()));
		if (so == m_styles.end()) continue;
		bool f = false;
		json v = get_in(so->second->attrs, name, depth + 1, f);
		if (f) { found = true; return v; }
	}
	found = false;
	return json();
}

json av_scene::get(const av_obj *o, const char *name) const
{
	if (!o) return json();
	bool found = false;
	return get_in(o->attrs, name, 0, found);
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
	auto it = m_screens.find(n);
	if (it != m_screens.end()) return it->second;
	return n == "main" ? m_root : nullptr;
}

bool av_scene::default_enabled(const av_obj *o) const
{
	const json v = get(o, "enabled");
	if (v.is_null()) return !(o->kind == "Container" || o->kind == "Trigger");
	return truthy(v);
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
		// e.g. {"Container": {...}, "enableSync": [...]}: the kind is the capitalised key, the others join it
		for (auto kv = item.begin(); kv != item.end(); ++kv)
			if (!kv.key().empty() && std::isupper(static_cast<unsigned char>(kv.key()[0]))) { kind = kv.key(); break; }
		if (kind.empty()) return cur;
		a = item[kind];
		if (a.is_object())
			for (auto kv = item.begin(); kv != item.end(); ++kv)
				if (kv.key() != kind && !a.contains(kv.key())) a[kv.key()] = kv.value();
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
	if (kind == "Style") { m_styles[o->id] = o; return cur; }
	if (kind == "Font") { m_fonts[o->id] = o; return cur; }
	if (kind == "Spritesheet") { m_sheets[o->id] = o; return cur; }
	if (!o->id.empty()) m_objs[o->id] = o;   // a later definition wins
	if (is_audio(kind)) {
		if (!o->id.empty()) m_audio[o->id] = o;
		return cur;
	}
	o->parent = parent;
	parent->children.push_back(o);
	o->enabled = default_enabled(o);
	if (o->enabled && parent->shown) show(o);
	return kind == "Container" ? o : cur;
}

void av_scene::add_screens(const json &items)
{
	const json list = items.is_array() ? items : json::array({ items });
	for (const json &it : list) {
		if (!it.is_object()) continue;
		for (auto kv = it.begin(); kv != it.end(); ++kv) {
			const std::string &name = kv.key();
			if (m_screens.count(name)) continue;
			av_obj *root = m_root;
			if (!m_screens.empty()) {
				m_all.emplace_back(new av_obj);
				root = m_all.back().get();
				root->kind = "Container";
				root->id = "__screen_" + name + "__";
				root->enabled = true;
				warn_once("screen:" + name, "display: screen " + name + " is kept, not drawn (VPMU draws the first screen)");
			} else if (kv.value().is_object()) {
				m_width = int(to_num(kv.value().value("width", json(1366)), 1366));
				m_height = int(to_num(kv.value().value("height", json(768)), 768));
				if (m_width <= 0 || m_width > 8192) m_width = 1366;
				if (m_height <= 0 || m_height > 8192) m_height = 768;
			}
			m_screens[name] = root;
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
	for (auto kv = a.begin(); kv != a.end(); ++kv)
		if (kv.key() != "id") set_attr(o, kv.key(), kv.value());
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
	if (k == "enabled") { set_enabled(o, truthy(v)); return; }
	if (k == "enableOnlyChild") { enable_only_child(o, v); return; }
	if (k == "enableRandomChild") {
		std::vector<av_obj *> kids;
		for (av_obj *c : o->children) if (visual(c->kind)) kids.push_back(c);
		if (truthy(v) && !kids.empty()) {
			static std::mt19937 rng(12345u);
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
	if (k == "text" || k == "pathname" || k == "pathnames" || k == "frameIndex") o->dirty = true;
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
			const std::string e = spec.contains("easing") && spec["easing"].is_string() ? spec["easing"].get<std::string>() : easing;
			json s0 = subst(spec.value("start", json())), e0 = subst(spec.value("end", json()));
			if (s0.is_null()) {
				auto f = tr->from.find(attr);
				if (f == tr->from.end()) f = tr->from.emplace(attr, get(target, attr.c_str())).first;
				s0 = f->second;
			}
			set_attr(target, attr, lerp_value(s0, e0, ease(e, p)));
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
	if (flag(tr, "autoDisable", false)) set_enabled(tr, false);
}

// ---------------------------------------------------------------- what shows and hides
void av_scene::set_enabled(av_obj *o, bool on)
{
	o->attrs["enabled"] = on;
	if (o->enabled == on) return;
	o->enabled = on;
	if (!on) {
		if (o->shown) hide(o);
		return;
	}
	if (o->kind == "Video" || o->kind == "Image" || o->kind == "Text") o->restart = true;
	if (o->parent && o->parent->shown && !o->shown) show(o);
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
	run_actions(o, get(o, "onActivate"));
	if (o->shown) push_sync(o, true);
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
	push_sync(o, false);
	if (!o->shown && on_hide) on_hide(o);
	const std::vector<av_obj *> kids = o->children;
	for (av_obj *c : kids)
		if (!o->shown && c->shown) hide(c);
	m_depth--;
}

void av_scene::push_sync(av_obj *o, bool state)
{
	const json sync = get(o, "enableSync");
	if (sync.is_null() || (sync.is_array() && sync.empty())) return;
	const json list = sync.is_array() ? sync : json::array({ sync });
	for (const json &r : list) {
		if (!r.is_string()) continue;
		const std::string ref = r.get<std::string>();
		av_obj *t = lookup(ref, o);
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

void av_scene::step(av_obj *o, double w, double h)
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
		if (uncover) uncover(open, w, h);
	};
	look();
	for (size_t i = 0; i < at.size();) {
		const std::pair<double, av_obj *> now = at[i++];
		av_obj *c = now.second;
		if (!c->shown || (c->kind != "Video" && c->kind != "Container") || std::find(open.begin(), open.end(), c) == open.end()) continue;
		if (c->kind == "Video") {
			if (on_video) on_video(c);
		} else {
			double cw = w, ch = h;
			if (size) size(c, cw, ch);
			step(c, cw, ch);
		}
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
	std::vector<av_obj *> roots { m_root };
	for (auto &s : m_screens) if (s.second != m_root) roots.push_back(s.second);
	for (av_obj *r : roots) {
		if (!r->shown) show(r);
		step(r, m_width, m_height);
	}
	m_ticking = false;
}

} // namespace vpmu_proc
