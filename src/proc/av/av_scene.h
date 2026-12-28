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
//     from a Style (a style may name styles in turn; a list of styles is tried in order).
//   - What shows: an object enabled, and every container above it. Containers start hidden, other objects
//     shown. Becoming shown (re)starts videos, image sequences, text-line cycling and transformers, and runs
//     onActivate; becoming hidden runs onDeactivate. enableSync passes an object's shown/hidden on to others.
//   - setAttribute sets any attribute; enabled, enableOnlyChild, enableRandomChild, deleted, play/stop (sound)
//     act, at once: what one shows or hides, and its onActivate / onDeactivate, before the next is read. Setting
//     enabled to what it is does nothing, nor does an enableRandomChild that a definition gives as an attribute.
//   - A frame is 33 ms (the display program's own pace, whatever the screen's; tick_ms). In it every shown container
//     steps its Transformers, as defined, then the videos and containers in it, by z: one that starts another
//     further on in that order has it start in the same frame, else in the next. What something above hides whole
//     (uncover, the drawing's) is not stepped: it goes on from there when it shows again (1.7.1's videos run on to
//     their end: av_draw.h).
//   - A Transformer moves an attribute of its target over frameCount frames, from "start" on the first to "end" on
//     the last (frameCount - 1), or through keyframes ("values", as far as frameCount goes). deferStart frames come
//     before the first pass. bounce: a pass goes there and back. repeat: true, or that many passes more.
//     frameCallbacks run actions and tell the game the frame, counted in the pass; -1 is its end (with bounce every
//     pass's), told also when its last frame hides it. It stays enabled when it has ended: off and on, or its
//     container's, starts it again.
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
using json = nlohmann::json;

// what the drawing keeps for an object (a video's decoder): deleted with the object
struct av_media {
	virtual ~av_media() {}
};

using av_callbacks = std::map<int, std::vector<json>>;   // frame (-1: the end) -> actions

struct av_obj {
	std::string kind, id;
	json attrs = json::object();
	av_obj *parent = nullptr;
	std::vector<av_obj *> children;
	int order = 0;
	// the scene's
	bool enabled = false, shown = false, restart = false, dirty = false;
	bool running = false, fresh = false;   // a Transformer's: it steps; its first step is still to come
	int t = 0, cycle = 0;               // its frame in the pass (below 0: deferStart's), the passes done
	av_callbacks cbs;
	std::map<std::string, json> from;   // a transform's start, taken from the target when it has none
	// the drawing's
	std::unique_ptr<av_media> media;
};

class av_scene {
public:
	using log_fn = std::function<void(const std::string &)>;
	using event_fn = std::function<void(const json &)>;                          // a message to the game
	using audio_fn = std::function<void(const std::string &id, const json &cmd)>;   // play/stop/... for a sound
	using obj_fn = std::function<void(av_obj *)>;
	using kids_t = std::vector<av_obj *>;

	av_scene(av_files &files, log_fn log);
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

	av_obj *root() const { return m_root; }
	const av_obj *font(const std::string &id) const;
	const av_obj *sheet(const std::string &id) const;
	// the frame tick() made last, which is drawn, and the one that what is shown now is first drawn in
	uint64_t tick_count() const { return m_ticks; }
	// what is drawn of a container's: the enabled ones, bottom up
	kids_t layers(const av_obj *o) const;
	uint64_t next_shown() const { return m_ticking ? m_ticks : m_ticks + 1; }
	int width() const { return m_width; }
	int height() const { return m_height; }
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
	// the drawing's: takes out of a container's layers those hidden whole by one above (w x h: the container's size);
	// a container's size in its parent's; a video's frames up to now, with their callbacks
	std::function<void(kids_t &layers, double w, double h)> uncover;
	std::function<void(av_obj *o, double &w, double &h)> size;
	obj_fn on_video;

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
	void step(av_obj *o, double w, double h);
	void set_enabled(av_obj *o, bool on);
	void show(av_obj *o);
	void hide(av_obj *o);
	void push_sync(av_obj *o, bool state);
	bool default_enabled(const av_obj *o) const;
	std::string full_id(const std::string &rid, const av_obj *context) const;
	const av_obj *named_ancestor(const av_obj *o) const;
	av_obj *screen_root(const std::string &name) const;
	json get_in(const json &attrs, const char *name, int depth, bool &found) const;
	bool is_audio(const std::string &kind) const;

	av_files &m_files;
	log_fn m_log;
	std::vector<std::unique_ptr<av_obj>> m_all;
	av_obj *m_root = nullptr;
	std::map<std::string, av_obj *> m_screens;      // a screen's name -> its root (the first: m_root)
	std::map<std::string, av_obj *> m_objs, m_styles, m_fonts, m_sheets, m_audio;
	std::map<std::string, std::string> m_globals;
	std::set<std::string> m_warned;
	uint64_t m_ticks = 0;
	bool m_ticking = false;
	size_t m_shown = 0;         // how many show now
	uint64_t m_shows = 0;       // and how often one was shown
	int m_depth = 0;            // of what shows and hides within what shows and hides
	int m_order = 0;
	int m_width = 1366, m_height = 768;
};

} // namespace vpmu_proc

#endif
