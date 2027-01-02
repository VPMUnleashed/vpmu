// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: its scene. The display's definitions (the
// assets folder's ROOT lists the defs/*.json files, in order) and the game's messages build a tree of objects:
// Containers holding Rectangles, Images, Texts and Videos, with Transformers that animate attributes, Styles that
// give defaults, Fonts and Spritesheets, and the sound objects (Sound, SoundSet, SoundSequence, Channel,
// ChannelGroup). The rules, as American Pinball's display program has them:
//   - A defs file is an ordered list of {"<Kind>": {attributes}}. A Container becomes the parent of the objects
//     after it; "container": "<id>" names a parent outright (a screen's name too). A Container with no
//     "container" nests in the current one.
//   - An id starting with "." is relative: the nearest named ancestor's id before it.
//   - "{$NAME}" in a value is the global NAME (GLOBALS in the defs and from the game); "style" pulls defaults
//     from a Style (a style may name styles in turn, its own values before theirs; of a list, the last one's win),
//     as it is when the object is defined. One given later is set on the object, over what it has; the rest stays.
//   - Where an object lies (av_geom) is worked out as each attribute is set, in the order it is given (what styles
//     give first, by name; in 1.1.3 its own by name too), so a later one counts over an earlier: x, y, width and
//     height as whole pixels ("NN%": of what its parent measures on the screen then; a number with a fraction is
//     none), halign and valign (left, center, right, or from 1.6B on "NN%": x such that its centre is there, but
//     not below 0), scale (both scale_x and scale_y). What has no size takes its parent's when it is defined.
//   - What shows: an object enabled, and every container above it. Containers and Transformers start disabled, other
//     objects enabled. Becoming shown (re)starts videos, image sequences, text-line cycling and transformers, and runs
//     onActivate; becoming hidden runs onDeactivate. enableSync passes an object's shown/hidden on to others. What its
//     own definition shows runs neither. In 1.1.3 an object's own "enabled" runs its actions out of sight too, and
//     enableSync goes by that alone, not by its containers' (and by what the definition says, to what is defined).
//   - setAttribute sets any attribute; enabled, enableOnlyChild, enableRandomChild, deleted, play/stop (sound)
//     act, at once: what one shows or hides, and its onActivate / onDeactivate, before the next is read. Setting
//     enabled to what it is does nothing, nor does an enableRandomChild that a definition gives as an attribute.
//   - A frame is 33 ms (the display program's own pace, whatever the screen's; tick_ms). In it every shown container
//     steps its Transformers, as defined, then the videos and containers in it, by z: one that starts another
//     further on in that order has it start in the same frame, else in the next. What something above hides whole
//     (uncover, the drawing's) is not stepped: it goes on from there when it shows again (newer programs' videos run
//     on to their end: av_draw.h).
//   - A Transformer moves an attribute of its target over frameCount frames, from "start" on the first to "end" on
//     the last (frameCount - 1), or through keyframes ("values", as far as frameCount goes). Whole numbers stay whole
//     on the way; what is no number changes on the last frame (never when there is only one). deferStart frames come
//     before the first pass. bounce: a pass goes there and back. repeat: true, or that many passes more.
//     frameCallbacks run actions and tell the game the frame, counted in the pass; -1 is its end (with bounce every
//     pass's), told also when its last frame hides it. It stays enabled when it has ended (1.7.1: unless
//     autoDisable is true): off and on, or its container's, starts it again.
// Portable; one thread (the display's).

#ifndef VPMU_PROC_AV_SCENE_H
#define VPMU_PROC_AV_SCENE_H

#include "../../../ext/nlohmann/json.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace vpmu_proc {

class av_files;
using json = nlohmann::ordered_json;   // an object's attributes count in the order they are written

// the versions of American Pinball's display program whose ways are known: 1.1.3 (Hot Wheels'), 1.6B (Barry O's BBQ
// Challenge's) and 1.7.1 (Galactic Tank Force's)
constexpr int k_version_113 = 113, k_version_16b = 160, k_version_171 = 171;

// what the drawing keeps for an object (a video's decoder): deleted with the object
struct av_media {
	virtual ~av_media() {}
};

// a screen of the cabinet's (SCREENS): the first is the game's main one
struct av_screen {
	std::string name;
	struct av_obj *root = nullptr;
	int width = 1366, height = 768;
};

using av_callbacks = std::map<int, std::vector<json>>;   // frame (-1: the end) -> actions

// where an object lies in its parent, in whole pixels, and its scale
struct av_geom {
	int x = 0, y = 0, w = 0, h = 0;   // w, h: 0 when it has none (a picture's own size counts then)
	int ax = 1, ay = 1;               // from the left (top): 1; centred: 2; from the right (bottom): 3
	int tx = 1, ty = 1;               // the same of a text in its box, as defined: halign and valign set later move the box only
	float sx = 1, sy = 1;
};

// a rectangle on the screen, and the scale down to it: its own and its parents'
struct av_rect {
	int x = 0, y = 0, w = 0, h = 0;
	float cx = 1, cy = 1;
};

// where something w x h lies in its parent's rectangle. x and y are not scaled
inline av_rect av_within(const av_rect &in, const av_geom &g, int w, int h)
{
	av_rect r;
	r.cx = g.sx * in.cx;
	r.cy = g.sy * in.cy;
	r.w = int(float(w) * r.cx);
	r.h = int(float(h) * r.cy);
	r.x = in.x + (g.ax == 2 ? (in.w - r.w) / 2 : g.ax == 3 ? in.w - r.w : g.x);
	r.y = in.y + (g.ay == 2 ? (in.h - r.h) / 2 : g.ay == 3 ? in.h - r.h : g.y);
	return r;
}

struct av_obj {
	std::string kind, id;
	json attrs = json::object();        // its own, and what it is given later
	std::shared_ptr<const std::map<std::string, json>> styled;   // what the styles of its definition gave it (null: none)
	av_geom geo;
	json ink;                           // a Text's colour: the last set of textColor and fillColor
	av_obj *parent = nullptr;
	std::vector<av_obj *> children;
	int order = 0;
	// the scene's
	bool enabled = false, shown = false, restart = false, dirty = false;
	bool running = false, fresh = false;   // a Transformer's: it steps; its first step is still to come
	int t = 0, cycle = 0;               // its frame in the pass (below 0: deferStart's), the passes done
	av_callbacks cbs;
	std::map<std::string, json> from;   // a transform's start, taken from the target when it has none
	int seek = -1;                      // an Image's frameIndex, set since its series was looked at last
	// the drawing's
	std::unique_ptr<av_media> media;
};

// the start of a random choice (a container's random child, a sound of several): another one at each start, as the
// maker's programs do; VPMU_PROC_AV_SEED=<number> (environment), for tests: that one
uint32_t av_random_seed();

class av_scene {
public:
	using log_fn = std::function<void(const std::string &)>;
	using event_fn = std::function<void(const json &)>;                          // a message to the game
	using audio_fn = std::function<void(const std::string &id, const json &cmd)>;   // play/stop/... for a sound
	using obj_fn = std::function<void(av_obj *)>;
	using kids_t = std::vector<av_obj *>;

	av_scene(av_files &files, log_fn log, int version);
	~av_scene();

	// the defs ROOT lists; false when there is no ROOT
	bool load_root(std::string &error);
	// a message from the game (one line of JSON, parsed)
	void handle(const json &msg);
	// a frame: the transformers
	static constexpr double tick_ms = 33.0;
	void tick();

	// values: an attribute (own, then the style chain), globals put in; null when there is none
	json get(const av_obj *o, const char *name) const;
	double num(const av_obj *o, const char *name, double def) const;
	bool flag(const av_obj *o, const char *name, bool def) const;
	std::string str(const av_obj *o, const char *name, const std::string &def = std::string()) const;
	json subst(const json &v) const;
	std::string subst(const std::string &s) const;
	static bool truthy(const json &v);
	static double to_num(const json &v, double def);
	static av_callbacks parse_callbacks(const json &v);

	av_obj *lookup(const std::string &rid, const av_obj *context) const;
	void set_attr(av_obj *o, const std::string &k, const json &v);
	void run_actions(av_obj *owner, const json &actions);
	void fire_callbacks(av_obj *o, const av_callbacks &cbs, int frame);
	void warn_once(const std::string &key, const std::string &msg);

	const std::vector<av_screen> &screens() const { return m_screens; }
	const av_obj *font(const std::string &id) const;
	const av_obj *sheet(const std::string &id) const;
	// the frame tick() made last, which is drawn, and the one that what is shown now is first drawn in
	uint64_t tick_count() const { return m_ticks; }
	// what is drawn of a container's: the enabled ones, bottom up
	kids_t layers(const av_obj *o) const;
	uint64_t next_shown() const { return m_ticking ? m_ticks : m_ticks + 1; }
	// a container's rectangle on the screen, and a count of the changes made to any object's attributes
	av_rect container_rect(const av_obj *o) const;
	uint64_t changes() const { return m_changes; }
	size_t objects() const { return m_all.size(); }
	size_t visible() const { return m_shown; }
	// the sound objects (Sound, SoundSet, SoundSequence, Channel, ChannelGroup) by their ids
	av_obj *audio_obj(const std::string &id) const
	{
		auto it = m_audio.find(id);
		return it == m_audio.end() ? nullptr : it->second;
	}
	const std::map<std::string, av_obj *> &audio_objs() const { return m_audio; }

	event_fn send_event;
	audio_fn audio;
	obj_fn on_show, on_hide;
	// the drawing's: takes out of a container's layers those hidden whole by one above (in: the container's rectangle);
	// a video's or a picture series' frames up to now, with their callbacks
	std::function<void(kids_t &layers, const av_rect &in)> uncover;
	obj_fn on_frame;

private:
	av_obj *define(const json &item, av_obj *cur);
	void load_file(const std::string &rel);
	void set_globals(const json &items);
	void add_screens(const json &items);
	void set_attribute(const json &a);
	void remove(av_obj *o);
	void enable_only_child(av_obj *o, const json &ref);
	int count(const av_obj *o, const char *name, int def) const;
	void start_transformer(av_obj *tr);
	void tick_transformer(av_obj *tr);
	std::vector<std::pair<double, av_obj *>> by_z(const av_obj *o) const;
	void step(av_obj *o);
	void place(av_obj *o);
	void place_attr(av_obj *o, const std::string &k, const json &v);
	int pixels(const json &v, int side, int def) const;
	void styled(const json &style, std::map<std::string, json> &out) const;
	void set_enabled(av_obj *o, bool on);
	void show(av_obj *o);
	void hide(av_obj *o);
	void show_defined(av_obj *o);
	void push_sync(av_obj *o, bool state, bool defining = false);
	static bool on_by_kind(const av_obj *o);
	bool default_enabled(const av_obj *o) const;
	std::string full_id(const std::string &rid, const av_obj *context) const;
	const av_obj *named_ancestor(const av_obj *o) const;
	av_obj *screen_root(const std::string &name) const;
	bool is_audio(const std::string &kind) const;

	av_files &m_files;
	log_fn m_log;
	const bool m_v16, m_v171;   // the maker's display program is 1.6B or later, 1.7.1 or later
	uint64_t m_changes = 0;
	std::vector<std::unique_ptr<av_obj>> m_all;
	av_obj *m_root = nullptr;
	std::vector<av_screen> m_screens;               // in the definitions' order (the first's root: m_root)
	std::map<std::string, av_obj *> m_objs, m_styles, m_fonts, m_sheets, m_audio;
	std::map<std::string, std::shared_ptr<const std::map<std::string, json>>> m_styled;   // what a "style" gives, until one is defined
	std::map<std::string, std::string> m_globals;
	std::set<std::string> m_warned;
	uint64_t m_ticks = 0;
	bool m_ticking = false;
	size_t m_shown = 0;         // how many show now
	bool m_defining = false;    // what shows now does so by its definition
	uint64_t m_shows = 0;       // and how often one was shown
	int m_depth = 0;            // of what shows and hides within what shows and hides
	int m_order = 0;
};

} // namespace vpmu_proc

#endif
