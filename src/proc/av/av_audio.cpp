// license:BSD-3-Clause

#include "av_audio.h"
#include "av_decode.h"
#include "av_files.h"
#include "av_scene.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace vpmu_proc {

namespace {

// an attenuation step (0..100, its size) -> gain: the display program's own table of 101 values (not a plain dB
// scale)
const double k_atten[101] = {
	1.0, 0.9636, 0.9243, 0.8871, 0.8518, 0.8184, 0.7865, 0.7561, 0.7271, 0.6993, 0.6726, 0.6471, 0.6225,
	0.599, 0.5763, 0.5545, 0.5335, 0.5133, 0.4939, 0.4752, 0.4572, 0.4399, 0.4232, 0.4072, 0.3918, 0.3771,
	0.3629, 0.3493, 0.3362, 0.3237, 0.3117, 0.3002, 0.2891, 0.2785, 0.2684, 0.2586, 0.2493, 0.2404, 0.2318,
	0.2235, 0.2156, 0.208, 0.2007, 0.1937, 0.1869, 0.1804, 0.1741, 0.1681, 0.1623, 0.1568, 0.1514, 0.1462,
	0.1412, 0.1364, 0.1318, 0.1274, 0.1231, 0.119, 0.115, 0.1112, 0.1075, 0.104, 0.1007, 0.0974, 0.0943,
	0.0914, 0.0885, 0.0858, 0.0832, 0.0806, 0.0782, 0.0759, 0.0737, 0.0716, 0.0696, 0.0676, 0.0658, 0.064,
	0.0623, 0.0606, 0.059, 0.0575, 0.056, 0.0546, 0.0532, 0.0519, 0.0506, 0.0494, 0.0482, 0.0471, 0.046,
	0.0449, 0.0439, 0.0428, 0.0419, 0.0409, 0.04, 0.0391, 0.0382, 0.0374, 0.0
};

const double k_middle = 0.70710678118654752;   // a sound in the middle, each side (cos, sin of its place)

const uint64_t k_chunk = 16384;               // frames decoded at a time (0.37 s)
const size_t k_budget = size_t(256) << 20;    // decoded sounds kept
const size_t k_kept_max = 160;

double now_s()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

double as_num(const json &v, double def)
{
	if (v.is_number()) return v.get<double>();
	if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
	if (v.is_string()) {
		const std::string s = v.get<std::string>();
		char *end = nullptr;
		const double d = strtod(s.c_str(), &end);
		if (end && end != s.c_str()) {
			while (*end == ' ' || *end == '\t') end++;
			if (!*end) return d;
		}
	}
	return def;
}

double atten_gain(const json &v)
{
	const double d = as_num(v, std::numeric_limits<double>::quiet_NaN());
	if (std::isnan(d)) return 1.0;
	const double a = std::fabs(d);
	return k_atten[a >= 100 ? 100 : int(a)];
}

// a value tested as the definitions' rules have it (a non-empty string is true)
bool is_true(const json &v)
{
	if (v.is_null()) return false;
	if (v.is_boolean()) return v.get<bool>();
	if (v.is_number()) return v.get<double>() != 0;
	if (v.is_string()) return !v.get<std::string>().empty();
	return !v.empty();
}

double num_or0(const json &r, const char *k)
{
	auto it = r.find(k);
	return it == r.end() || !is_true(*it) ? 0.0 : as_num(*it, 0.0);
}

std::string ext_of(const std::string &rel)
{
	const size_t d = rel.rfind('.'), s = rel.find_last_of("/\\");
	if (d == std::string::npos || (s != std::string::npos && s > d)) return std::string();
	return rel.substr(d + 1);
}

// the display program's mixer (SoLoud): the sum of the sounds (1 is a 16-bit sample's full scale) rounded off near
// its ends, not cut, and 0.95 of that
float round_off(float v)
{
	return 0.95f * (v >= 1.65f ? 0.9862875f : v <= -1.65f ? -0.9862875f : 0.87f * v - 0.1f * v * v * v);
}

// a sound decoded: 16-bit stereo at the mixer's rate. The loader fills it while it may already play: its samples are
// sized once, before anyone else sees it, and ready says how far they are good
struct pcm {
	std::string path;
	std::vector<int16_t> s;
	uint64_t frames = 0;                 // its length as the decoder told it at the start
	std::atomic<uint64_t> ready { 0 };   // frames decoded so far
	std::atomic<bool> done { false };    // to the end: ready is its length
	bool failed = false;
	size_t bytes() const { return s.capacity() * sizeof(int16_t); }
	double seconds() const { return double(done ? ready.load() : frames) / double(av_audio::rate); }
};

struct job {
	std::shared_ptr<pcm> p;
	av_blob blob;
	std::string ext;
	av_decoder *d = nullptr;
	bool opened = false, unknown = false, told = false;
	uint64_t cap = 0;
	std::vector<int16_t> tmp;
	~job() { av_decoder_close(d); }
};

// a mixer channel (under the mixer's lock)
struct chan {
	std::shared_ptr<pcm> p;
	uint64_t pos = 0;
	bool loop = false, playing = false, fresh = false;
	float gl = 0, gr = 0;   // its gains
	float cl = 0, cr = 0;   // the mixer's, which go to them over a buffer
};

using chain_t = std::vector<av_obj *>;
using start_fn = std::function<void(double)>;

struct playing_t {
	std::string sound, group, path;
	double vol = 1, t0 = 0;
	json rules = json::array();
	chain_t chain;
};

// a sound that waits for a channel of its group
struct waiting_t {
	av_obj *o;
	std::string rel, group;
	chain_t chain;
	start_fn on_start;
};

// a channel kept for a sound whose file is still being decoded
struct held_t {
	uint64_t token;
	std::string sound;
	chain_t chain;
};

struct pan_t {
	double p0 = 0, p1 = 0, dur = 0, t0 = 0;
};

// how far a channel is lowered while others speak (duckingRules)
struct duck_t {
	double x = 1;                              // what the last one asked for, the lowest while they last
	int n = 0;                                 // how many ask (1.6B, 1.7.1)
	double from = 1, to = 1, t0 = 0, dur = 0;   // its way there
	double at(double now) const { return dur <= 0 || now >= t0 + dur ? to : from + (to - from) * std::max(0.0, now - t0) / dur; }
	void go(double v, double now, double secs)
	{
		from = at(now);
		to = v;
		t0 = now;
		dur = secs;
	}
	void set(double v)
	{
		from = to = v;
		dur = 0;
	}
};

struct item_state {
	bool has_at = false, fired = false, has_end = false;
	double at = 0, end = 0;
};

struct sequence {
	std::vector<std::pair<double, std::string>> items;
	double t0 = 0;
	std::vector<std::shared_ptr<item_state>> state;
	int depth = 0;
	bool loop = false;
	std::string owner;
	start_fn on_start;
};

} // namespace

struct av_audio::impl {
	av_files &files;
	av_scene &scene;
	log_fn log;
	const bool v16;   // the maker's display program is 1.6B or later
	float master = 1.f, cmaster = 1.f;   // the cabinet's volume, after the mixer; as mixed last (under its lock)

	// the channels, in their ids' order (at least 8, as the display program allocates them), and the groups
	std::map<std::string, int> channels;
	std::map<std::string, std::vector<std::string>> groups;
	int nchan = 8;
	std::vector<double> chan_base, vol_of, pan_l, pan_r;

	// the mixer's
	std::mutex mu;
	std::vector<chan> chans;
	std::vector<float> acc_l, acc_r;   // PinMAME's sound thread's
	uint64_t waits = 0;                // a channel caught up with its decoding

	// the display thread's
	std::map<int, playing_t> playing;
	std::map<int, held_t> held;
	std::list<waiting_t> waiting;
	uint64_t tokens = 0, busy = 0, waited = 0, cut = 0;   // not played, their group busy; played after a wait; ended by "force"
	FILE *slog = nullptr;
	std::map<int, pan_t> pans;
	std::map<std::string, size_t> rr;
	std::vector<duck_t> ducks;
	std::list<std::shared_ptr<sequence>> sequences;
	std::mt19937 rng { av_random_seed() };
	uint64_t plays = 0, missing = 0, failed = 0, loads = 0, peak = 0;
	size_t kept = 0;

	// decoded sounds, newest last; the loader's queue
	std::map<std::string, std::shared_ptr<pcm>> cache;
	std::list<std::string> lru;
	std::map<std::string, std::vector<std::function<void()>>> loading;
	std::mutex jm;
	std::condition_variable jcv;
	std::deque<std::unique_ptr<job>> jobs;
	std::vector<std::shared_ptr<pcm>> ready;
	bool quit = false;
	std::thread loader;

	impl(av_files &f, av_scene &s, log_fn l, const std::string &sound_log, int version) : files(f), scene(s), log(std::move(l)), v16(version >= k_version_16b)
	{
		if (!sound_log.empty()) slog = fopen(sound_log.c_str(), "a");
		int n = 0;
		for (const auto &kv : scene.audio_objs())
			if (kv.second->kind == "Channel") channels[kv.first] = n++;
		nchan = std::max(8, n);
		chan_base.assign(size_t(nchan), 1.0);
		vol_of.assign(size_t(nchan), 1.0);
		pan_l.assign(size_t(nchan), k_middle);
		pan_r.assign(size_t(nchan), k_middle);
		ducks.resize(size_t(nchan));
		for (const auto &kv : channels) chan_base[size_t(kv.second)] = base_gain(scene.audio_obj(kv.first));
		for (const auto &kv : scene.audio_objs()) {
			if (kv.second->kind != "ChannelGroup") continue;
			std::vector<std::string> list;
			const json ch = scene.get(kv.second, "channels");
			if (ch.is_array())
				for (const json &c : ch)
					if (c.is_string() && channels.count(c.get<std::string>())) list.push_back(c.get<std::string>());
			groups[kv.first] = list;
		}
		chans.resize(size_t(nchan));
		loader = std::thread([this] { load_loop(); });
		note("display: sound from the game's definitions: " + std::to_string(channels.size()) + " channels, " + std::to_string(groups.size()) + " groups");
	}

	~impl()
	{
		{
			std::lock_guard<std::mutex> lk(jm);
			quit = true;
		}
		jcv.notify_all();
		loader.join();
		if (slog) fclose(slog);
	}

	void note(const std::string &s) { if (log) log(s); }

	// a line of sound.log: the time of day, what became of the sound, its group, its id, its file
	void tell_sound(const char *what, const std::string &group, const std::string &id, const std::string &rel)
	{
		if (!slog) return;
		const auto now = std::chrono::system_clock::now();
		const std::time_t t = std::chrono::system_clock::to_time_t(now);
		const int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
		std::tm tm {};
#ifdef _WIN32
		localtime_s(&tm, &t);
#else
		localtime_r(&t, &tm);
#endif
		fprintf(slog, "%02d:%02d:%02d.%03d %-10s %-16s %s  %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, ms, what,
			group.empty() ? "-" : group.c_str(), id.c_str(), rel.c_str());
		fflush(slog);
	}

	// --- values
	json attr(const av_obj *o, const char *name, const chain_t &chain) const
	{
		json v = scene.get(o, name);
		if (!v.is_null()) return v;
		for (const av_obj *p : chain) {
			v = scene.get(p, name);
			if (!v.is_null()) return v;
		}
		return json();
	}

	// a name: itself; [a, b]: in turn, a play each; [[a, b, c]]: one at random. Definitions name recordings and sounds
	// that the game does not have: the choice is among those it has, and one it has not only when there is no other
	template <class F> std::string pick(const av_obj *o, const json &value, F there)
	{
		if (value.is_string()) return value.get<std::string>();
		if (!value.is_array() || value.empty()) return std::string();
		std::string none;
		for (size_t n = 0; n < value.size(); n++) {
			const json &item = value[rr[o->id]++ % value.size()];
			std::vector<std::string> good;
			auto look = [&](const json &c) {
				if (!c.is_string()) return;
				const std::string s = c.get<std::string>();
				if (there(s)) good.push_back(s);
				else if (none.empty()) none = s;
			};
			if (item.is_array())
				for (const json &c : item) look(c);
			else
				look(item);
			if (!good.empty()) return good[std::uniform_int_distribution<size_t>(0, good.size() - 1)(rng)];
		}
		return none;
	}

	std::string pick_path(const av_obj *o)
	{
		json p = attr(o, "pathname", chain_t());
		if (p.is_null()) p = attr(o, "pathnames", chain_t());
		return pick(o, p, [this](const std::string &s) { return files.exists("sounds/" + s); });
	}

	// a channel's own volume. (A sound's baseVolume, which its style shares with its channel, counts for nothing.)
	// Attenuations and pan came with later versions than 1.1.3, which takes no notice of them
	double base_gain(const av_obj *o) const
	{
		if (!o) return 1.0;
		json v = scene.get(o, "baseVolume");
		if (!v.is_null()) return std::max(0.0, as_num(v, 1.0));
		v = scene.get(o, "baseAttenuation");
		return v.is_null() || !v16 ? 1.0 : atten_gain(v);
	}

	// a sound's: above 1 it is louder than its recording
	double gain(const av_obj *o, const chain_t &chain) const
	{
		json v = attr(o, "volume", chain);
		if (!v.is_null()) return std::max(0.0, as_num(v, 1.0));
		v = attr(o, "atten", chain);
		return v.is_null() || !v16 ? 1.0 : atten_gain(v);
	}

	// --- the mixer's channels
	bool is_playing(int i)
	{
		std::lock_guard<std::mutex> lk(mu);
		return chans[size_t(i)].playing;
	}

	void halt(int i)
	{
		std::shared_ptr<pcm> old;   // let go outside the lock: it may be the last hold on a big sound
		std::lock_guard<std::mutex> lk(mu);
		chans[size_t(i)].playing = false;
		old.swap(chans[size_t(i)].p);
	}

	// a stop: what plays there, or was about to
	void stop_chan(int i)
	{
		held.erase(i);
		halt(i);
	}

	bool is_busy(int i) { return held.count(i) || is_playing(i); }

	void start_chan(int i, const std::shared_ptr<pcm> &p, bool loop)
	{
		std::shared_ptr<pcm> old;
		std::lock_guard<std::mutex> lk(mu);
		chan &c = chans[size_t(i)];
		old.swap(c.p);
		c.p = p;
		c.pos = 0;
		c.loop = loop;
		c.playing = true;
		c.fresh = true;
		c.gl = float(vol_of[size_t(i)] * pan_l[size_t(i)]);
		c.gr = float(vol_of[size_t(i)] * pan_r[size_t(i)]);
	}

	void push(int i)
	{
		std::lock_guard<std::mutex> lk(mu);
		chans[size_t(i)].gl = float(vol_of[size_t(i)] * pan_l[size_t(i)]);
		chans[size_t(i)].gr = float(vol_of[size_t(i)] * pan_r[size_t(i)]);
	}

	void set_pan(int i, double pan)
	{
		const double a = v16 ? (std::max(-1.0, std::min(1.0, pan)) + 1.0) * 0.78539816339744831 : 0.78539816339744831;
		pan_l[size_t(i)] = std::cos(a);
		pan_r[size_t(i)] = std::sin(a);
	}

	void set_volume(int i)
	{
		auto it = playing.find(i);
		if (it != playing.end()) vol_of[size_t(i)] = it->second.vol * chan_base[size_t(i)] * ducks[size_t(i)].at(now_s());
	}

	void apply_pan(int i, double pan) { set_pan(i, pan); push(i); }
	void apply_volume(int i) { set_volume(i); push(i); }
	void set_master(double v)
	{
		std::lock_guard<std::mutex> lk(mu);
		master = float(std::max(0.0, std::min(1.0, v)));
	}

	// --- ducking: a sound that starts lowers the channels its rules name, within duckTime, to the lowest that those
	// playing ask for. When one ends they come back within unduckTime. 1.6B and 1.7.1 count who asks, but take each off twice
	// (once only when another cut it off): with two at it, the first to end already brings the channels back; and a
	// sound that starts on a lowered channel is not lowered. 1.1.3 does not count, and takes duckTime both ways
	template <class F> void ducked(const json &rules, F f)
	{
		for (const json &r : rules) {
			if (!r.is_object()) continue;
			auto tg = r.find("target");
			if (tg == r.end() || !tg->is_string()) continue;
			auto g = groups.find(tg->get<std::string>());
			if (g == groups.end()) continue;
			for (const std::string &c : g->second) {
				const int i = channels[c];
				f(r, ducks[size_t(i)]);
				if (is_playing(i)) apply_volume(i);
			}
		}
	}

	void duck(const json &rules)
	{
		const double now = now_s();
		ducked(rules, [&](const json &r, duck_t &d) {
			auto dk = r.find("ducking");
			d.n++;
			d.x = std::min(d.x, dk == r.end() ? 1.0 : std::max(0.0, as_num(*dk, 1.0)));
			d.go(d.x, now, num_or0(r, "duckTime"));
		});
	}

	void unduck(const json &rules, int times)
	{
		const double now = now_s();
		ducked(rules, [&](const json &r, duck_t &d) {
			d.n = std::max(0, d.n - times);
			if (v16 && d.n > 0) return;
			d.x = 1;
			d.go(1.0, now, num_or0(r, v16 ? "unduckTime" : "duckTime"));
		});
	}

	// what played there is over (taken: another took its channel)
	void over(int i, bool taken)
	{
		auto it = playing.find(i);
		if (it == playing.end()) return;
		const json rules = it->second.rules;
		playing.erase(it);
		pans.erase(i);
		unduck(rules, taken ? 1 : 2);
	}

	// from a group's last channel to its first (smaller groups share the first ones); -1: none is free. No group: the
	// first free channel
	int free_channel(const std::string &group)
	{
		if (group.empty()) {
			for (int i = 0; i < nchan; i++)
				if (!is_busy(i)) return i;
			return -1;
		}
		const std::vector<std::string> &list = groups[group];
		for (auto it = list.rbegin(); it != list.rend(); ++it) {
			const int i = channels[*it];
			if (!is_busy(i)) return i;
		}
		return -1;
	}

	// --- decoding
	std::shared_ptr<pcm> chunk(const std::string &rel, std::function<void()> on_ready)
	{
		const std::string path = "sounds/" + rel;
		auto it = cache.find(path);
		if (it != cache.end()) {
			lru.remove(path);
			lru.push_back(path);
			return it->second;
		}
		auto ld = loading.find(path);
		if (ld != loading.end()) {
			ld->second.push_back(std::move(on_ready));
			return nullptr;
		}
		av_blob b = files.get(path);
		if (!b) {
			missing++;
			scene.warn_once("snd:" + rel, "display: sound not found: " + rel);
			return nullptr;
		}
		loading[path].push_back(std::move(on_ready));
		std::unique_ptr<job> j(new job);
		j->p = std::make_shared<pcm>();
		j->p->path = path;
		j->blob = b;
		j->ext = ext_of(rel);
		{
			std::lock_guard<std::mutex> lk(jm);
			jobs.push_back(std::move(j));
		}
		jcv.notify_one();
		loads++;
		return nullptr;
	}

	void prefetch(const std::string &rid)
	{
		const av_obj *o = scene.audio_obj(rid);
		if (!o || o->kind != "Sound") return;
		const json p = attr(o, "pathname", chain_t());
		if (p.is_string()) chunk(p.get<std::string>(), [] {});
	}

	void evict()
	{
		size_t total = 0;
		for (const auto &kv : cache) total += kv.second->bytes();
		for (auto it = lru.begin(); it != lru.end() && (total > k_budget || cache.size() > k_kept_max);) {
			auto c = cache.find(*it);
			if (c == cache.end()) {
				it = lru.erase(it);
				continue;
			}
			if (c->second.use_count() > 1) {   // a channel or the loader has it
				++it;
				continue;
			}
			total -= c->second->bytes();
			cache.erase(c);
			it = lru.erase(it);
		}
		kept = total;
	}

	void load_loop()
	{
		std::vector<std::unique_ptr<job>> active;   // decoded a piece of each in turn: a long one keeps no other waiting
		for (;;) {
			{
				std::unique_lock<std::mutex> lk(jm);
				jcv.wait(lk, [&] { return quit || !jobs.empty() || !active.empty(); });
				if (quit) return;
				while (!jobs.empty()) {
					active.push_back(std::move(jobs.front()));
					jobs.pop_front();
				}
			}
			for (size_t i = 0; i < active.size();) {
				if (step(*active[i])) active.erase(active.begin() + std::ptrdiff_t(i));
				else i++;
			}
		}
	}

	void tell(job &j)
	{
		if (j.told) return;
		j.told = true;
		std::lock_guard<std::mutex> lk(jm);
		ready.push_back(j.p);
	}

	// true when the job is over
	bool step(job &j)
	{
		pcm &p = *j.p;
		if (!j.opened) {
			j.opened = true;
			unsigned long long n = 0;
			j.d = av_decoder_open(j.blob.data, j.blob.size, j.ext.c_str(), unsigned(av_audio::rate), &n);
			if (!j.d) {
				p.failed = true;
				p.done.store(true, std::memory_order_release);
				tell(j);
				return true;
			}
			if (n > 0 && n < (1ull << 28)) {
				p.frames = n;
				j.cap = n + 4096;
				p.s.resize(size_t(j.cap) * 2);
			} else {
				j.unknown = true;
			}
		}
		if (j.unknown) {   // its length shows only at the end: it plays once all of it is decoded
			const size_t at = j.tmp.size() / 2;
			j.tmp.resize((at + k_chunk) * 2);
			const uint64_t got = av_decoder_read(j.d, j.tmp.data() + at * 2, k_chunk);
			j.tmp.resize(size_t(at + got) * 2);
			if (got == k_chunk && j.tmp.size() < (size_t(1) << 29)) return false;
			j.tmp.shrink_to_fit();
			p.s.swap(j.tmp);
			p.frames = p.s.size() / 2;
			p.ready.store(p.frames, std::memory_order_release);
			p.done.store(true, std::memory_order_release);
			tell(j);
			return true;
		}
		const uint64_t at = p.ready.load(std::memory_order_relaxed);
		const uint64_t want = std::min<uint64_t>(k_chunk, j.cap - at);
		const uint64_t got = want ? av_decoder_read(j.d, p.s.data() + at * 2, want) : 0;
		p.ready.store(at + got, std::memory_order_release);
		if (got < want || want == 0) {
			p.done.store(true, std::memory_order_release);
			tell(j);
			return true;
		}
		tell(j);   // its first piece: it can start
		return false;
	}

	// --- commands
	void command(const std::string &rid, const json &attrs)
	{
		if (!attrs.is_object()) return;
		auto st = attrs.find("stop");
		if (st != attrs.end() && is_true(*st)) stop(rid);
		auto pl = attrs.find("play");
		if (pl != attrs.end() && is_true(*pl)) play_id(rid, chain_t(), 0, pl->is_string() ? pl->get<std::string>() : std::string(), nullptr);
		const char *live = attrs.contains("atten") ? "atten" : attrs.contains("volume") ? "volume" : nullptr;
		av_obj *o = scene.audio_obj(rid);
		if (live && o) {   // at once on what plays: music layers are faded in and out this way
			o->attrs.erase("volume");
			o->attrs.erase("atten");
			o->attrs[live] = attrs[live];
			for (auto &kv : playing)
				if (kv.second.sound == rid) {
					kv.second.vol = gain(o, kv.second.chain);
					apply_volume(kv.first);
				}
		}
		auto pn = attrs.find("pan");
		if (pn != attrs.end() && o) o->attrs["pan"] = *pn;
	}

	// The sounds a SoundSequence lists, each with its delay
	std::vector<std::pair<double, std::string>> parts_of(const av_obj *o)
	{
		std::vector<std::pair<double, std::string>> items;
		const json list = attr(o, "sounds", chain_t());
		if (!list.is_array()) return items;
		for (const json &it : list) {
			if (!it.is_object()) continue;
			auto id = it.find("id");
			if (id == it.end() || !id->is_string() || id->get<std::string>().empty()) continue;
			auto d = it.find("delay");
			items.emplace_back(d == it.end() || !is_true(*d) ? 0.0 : as_num(*d, 0.0), id->get<std::string>());
		}
		return items;
	}

	// Stopping a sequence stops every sound it lists, whoever started that one, and drops what was still to come: a music
	// loop it started ends with it. Stopping a set stops the sound it chose, but not the same sound playing by itself
	void stop(const std::string &rid, int depth = 0)
	{
		if (rid.empty()) return;
		auto g = groups.find(rid);
		if (g != groups.end()) {
			for (const std::string &c : g->second) stop_chan(channels[c]);
			return;
		}
		auto c = channels.find(rid);
		if (c != channels.end()) {
			stop_chan(c->second);
			return;
		}
		const av_obj *o = scene.audio_obj(rid);
		if (o && o->kind == "SoundSequence") {
			sequences.remove_if([&](const std::shared_ptr<sequence> &q) { return q->owner == rid; });
			if (depth < 8)
				for (const auto &it : parts_of(o)) stop(it.second, depth + 1);
			return;
		}
		const auto of_it = [&](const std::string &sound, const chain_t &chain) {
			if (sound == rid) return true;
			for (const av_obj *up : chain) if (up && up->id == rid) return true;
			return false;
		};
		for (auto &kv : playing)
			if (of_it(kv.second.sound, kv.second.chain)) halt(kv.first);
		for (auto it = held.begin(); it != held.end();) {
			if (of_it(it->second.sound, it->second.chain)) it = held.erase(it);
			else ++it;
		}
		if (!v16) return;   // 1.1.3 goes on with the other parts of a sequence when one is stopped, 1.6B and 1.7.1 do not
		sequences.remove_if([&](const std::shared_ptr<sequence> &q) {
			for (const auto &it : q->items)
				if (it.second == rid) return true;
			return false;
		});
	}

	std::shared_ptr<sequence> new_sequence(const std::vector<std::pair<double, std::string>> &items, int depth, bool loop, const std::string &owner, start_fn on_start)
	{
		auto q = std::make_shared<sequence>();
		q->items = items;
		q->t0 = now_s();
		for (const auto &it : items) {
			auto s = std::make_shared<item_state>();
			if (it.first >= 0) {
				s->has_at = true;
				s->at = q->t0 + it.first;
			}
			q->state.push_back(s);
		}
		q->depth = depth;
		q->loop = loop;
		q->owner = owner;
		q->on_start = std::move(on_start);
		return q;
	}

	// false when nothing will play (so that a sequence moves on)
	bool play_id(const std::string &rid, const chain_t &chain, int depth, const std::string &queue, start_fn on_start)
	{
		av_obj *o = scene.audio_obj(rid);
		if (!o) {
			scene.warn_once("noaud:" + rid, "display: unknown sound " + rid);
			return false;
		}
		return play(o, chain, depth, queue, std::move(on_start));
	}

	bool play(av_obj *o, const chain_t &chain, int depth, const std::string &queue, start_fn on_start)
	{
		if (depth > 8) return false;
		if (o->kind == "SoundSequence") {
			const std::vector<std::pair<double, std::string>> items = parts_of(o);
			if (items.empty()) return false;
			for (const auto &it : items) prefetch(it.second);   // a music loop must be ready to follow its intro
			sequences.push_back(new_sequence(items, depth + 1, is_true(attr(o, "loop", chain_t())), o->id, std::move(on_start)));
			return true;
		}
		json refs;
		for (const char *k : { "soundSets", "soundSet", "soundset" }) {
			refs = scene.get(o, k);
			if (!refs.is_null()) break;
		}
		if (!refs.is_null() && attr(o, "pathname", chain_t()).is_null() && attr(o, "pathnames", chain_t()).is_null()) {
			const std::string child = pick(o, refs, [this](const std::string &s) { return scene.audio_obj(s) != nullptr; });
			if (child.empty()) return false;
			chain_t up;
			up.push_back(o);
			up.insert(up.end(), chain.begin(), chain.end());
			return play_id(child, up, depth + 1, queue, std::move(on_start));
		}
		const std::string rel = pick_path(o);
		if (rel.empty()) return false;
		const json gv = attr(o, "channelGroup", chain);
		const std::string group = gv.is_string() && groups.count(gv.get<std::string>()) ? gv.get<std::string>() : std::string();
		std::string policy = queue;
		if (policy.empty()) {
			const json q = attr(o, "queue", chain);
			if (q.is_string()) policy = q.get<std::string>();
		}
		auto no = [&](const char *why) {
			tell_sound(why, group, o->id, rel);
			if (on_start) on_start(0.0);
			return false;
		};
		if (is_true(attr(o, "loop", chain))) {   // a loop is not stacked
			for (const auto &kv : playing)
				if (kv.second.sound == o->id && is_playing(kv.first)) return no("on already");
			for (const auto &kv : held)
				if (kv.second.sound == o->id) return no("on already");
		}
		int idx = free_channel(group);
		if (idx < 0 && !group.empty() && !groups[group].empty()) {
			if (policy == "force") {
				idx = channels[groups[group][0]];
				auto was = playing.find(idx);
				if (was != playing.end()) tell_sound("cut", group, was->second.sound, was->second.path);
				stop_chan(idx);
				over(idx, true);
				cut++;
			} else if (policy == "first" || policy == "last") {
				waiting_t w { o, rel, group, chain, std::move(on_start) };
				tell_sound("waits", group, o->id, rel);
				if (policy == "first") waiting.push_front(std::move(w));
				else waiting.push_back(std::move(w));
				return true;
			}
		}
		if (idx < 0) {
			busy++;
			return no("busy");
		}
		return begin(o, rel, group, chain, idx, on_start);
	}

	// the channel is the sound's from now on: it starts once the first of its file is decoded
	bool begin(av_obj *o, const std::string &rel, const std::string &group, const chain_t &chain, int idx, const start_fn &on_start)
	{
		auto none = [&](const char *why) {
			tell_sound(why, group, o->id, rel);
			if (on_start) on_start(0.0);
			return false;
		};
		const uint64_t token = ++tokens;
		auto p = chunk(rel, [this, o, rel, group, chain, idx, on_start, token] {
			auto h = held.find(idx);
			if (h == held.end() || h->second.token != token) {   // stopped, or its channel taken, before it started
				tell_sound("stopped", group, o->id, rel);
				if (on_start) on_start(0.0);
				return;
			}
			held.erase(h);
			start(o, rel, group, chain, idx, on_start);
		});
		if (p) return start(o, rel, group, chain, idx, on_start);
		if (!files.exists("sounds/" + rel)) return none("no file");
		held[idx] = held_t { token, o->id, chain };
		return true;
	}

	bool start(av_obj *o, const std::string &rel, const std::string &group, const chain_t &chain, int idx, const start_fn &on_start)
	{
		auto done = [&](double dur) {
			if (on_start) on_start(dur);
			return dur > 0;
		};
		auto it = cache.find("sounds/" + rel);
		if (it == cache.end() || it->second->failed) {
			tell_sound("no decode", group, o->id, rel);
			return done(0.0);
		}
		const std::shared_ptr<pcm> p = it->second;
		const bool loop = is_true(attr(o, "loop", chain));
		const double now = now_s();
		over(idx, false);   // (one that has ended just now)
		duck_t &d = ducks[size_t(idx)];
		d.set(v16 ? 1.0 : d.x);
		playing_t &info = playing[idx];
		info.sound = o->id;
		info.group = group;
		info.vol = gain(o, chain);
		const json rules = attr(o, "duckingRules", chain);
		if (rules.is_array()) info.rules = rules;
		info.t0 = now;
		info.path = p->path;
		info.chain = chain;
		const json pan = attr(o, "pan", chain);
		pan_t &pn = pans[idx];
		if (pan.is_object()) {
			pn.p0 = pan.contains("initialPan") ? as_num(pan["initialPan"], 0.0) : 0.0;
			pn.p1 = pan.contains("finalPan") ? as_num(pan["finalPan"], 0.0) : 0.0;
			pn.dur = pan.contains("duration") ? as_num(pan["duration"], 0.0) : 0.0;
		} else {
			pn.p0 = pn.p1 = as_num(pan, 0.0);
			pn.dur = 0;
		}
		pn.t0 = now;
		set_pan(idx, pn.p0);
		set_volume(idx);
		start_chan(idx, p, loop);
		duck(info.rules);
		plays++;
		peak = std::max<uint64_t>(peak, playing.size());
		tell_sound("plays", group, o->id, rel);
		return done(p->seconds());
	}

	// --- once a tick
	void update()
	{
		const double now = now_s();
		std::vector<std::shared_ptr<pcm>> got;
		{
			std::lock_guard<std::mutex> lk(jm);
			got.swap(ready);
		}
		for (const auto &p : got) {
			std::vector<std::function<void()>> cbs;
			auto ld = loading.find(p->path);
			if (ld != loading.end()) {
				cbs.swap(ld->second);
				loading.erase(ld);
			}
			if (p->failed) {
				failed++;
				scene.warn_once("sndload:" + p->path, "display: sound not decoded: " + p->path);
			}
			cache[p->path] = p;
			lru.remove(p->path);
			lru.push_back(p->path);
			evict();
			for (auto &cb : cbs) cb();
		}
		// sequences: delay >= 0 counts from the sequence's start; a negative delay back from the end of the item
		// before (when it really started, its sound may have been decoding, and its length)
		const std::vector<std::shared_ptr<sequence>> snap(sequences.begin(), sequences.end());
		for (const auto &q : snap) {
			for (size_t i = 0; i < q->items.size(); i++) {
				const std::shared_ptr<item_state> s = q->state[i];
				if (s->fired) continue;
				if (!s->has_at) {
					if (i == 0) {
						s->has_at = true;
						s->at = q->t0;
					} else if (q->state[i - 1]->has_end) {
						s->has_at = true;
						s->at = q->state[i - 1]->end + q->items[i].first;
					}
				}
				if (!s->has_at || now < s->at) continue;
				s->fired = true;
				const bool ok = play_id(q->items[i].second, chain_t(), q->depth, std::string(), [s](double dur) {
					s->has_end = true;
					s->end = now_s() + std::max(0.0, dur);
				});
				if (!ok && !s->has_end) {
					s->has_end = true;
					s->end = now;
				}
			}
			bool all = true;
			for (const auto &s : q->state) all = all && s->fired;
			if (!all) continue;
			if (q->loop) {
				bool ended = true;
				double latest = -std::numeric_limits<double>::infinity();
				for (const auto &s : q->state) {
					if (!s->has_end) ended = false;
					else latest = std::max(latest, s->end);
				}
				if (ended && now >= latest) *q = *new_sequence(q->items, q->depth, true, q->owner, nullptr);
				continue;
			}
			sequences.remove(q);
			if (q->on_start) q->on_start(0.0);
		}
		// pan sweeps
		for (auto &kv : pans) {
			pan_t &pn = kv.second;
			if (pn.dur > 0 && playing.count(kv.first)) {
				const double f = std::min(1.0, (now - pn.t0) / pn.dur);
				apply_pan(kv.first, pn.p0 + (pn.p1 - pn.p0) * f);
				if (f >= 1.0) {
					pn.p0 = pn.p1;
					pn.dur = 0;
				}
			}
		}
		// what has ended
		std::vector<int> ended;
		for (const auto &kv : playing) if (!is_playing(kv.first)) ended.push_back(kv.first);
		for (const int i : ended) {
			halt(i);
			over(i, false);
		}
		// what waits, in the list's order, once its group has a free channel
		for (auto it = waiting.begin(); it != waiting.end();) {
			const int idx = free_channel(it->group);
			if (idx < 0) {
				++it;
				continue;
			}
			const waiting_t w = std::move(*it);
			it = waiting.erase(it);
			waited++;
			begin(w.o, w.rel, w.group, w.chain, idx, w.on_start);
		}
		// channels on their way down or up
		for (const auto &kv : playing) {
			const duck_t &d = ducks[size_t(kv.first)];
			if (d.dur > 0) apply_volume(kv.first);
		}
		for (duck_t &d : ducks) if (d.dur > 0 && now >= d.t0 + d.dur) d.set(d.to);
	}

	// --- PinMAME's sound thread
	bool mix(int16_t *left, int16_t *right, int n)
	{
		if (n <= 0) return false;
		if (acc_l.size() < size_t(n)) {
			acc_l.resize(size_t(n));
			acc_r.resize(size_t(n));
		}
		std::fill_n(acc_l.begin(), n, 0.f);
		std::fill_n(acc_r.begin(), n, 0.f);
		bool any = false;
		float m0, m1;
		{
			std::lock_guard<std::mutex> lk(mu);
			m0 = cmaster;
			m1 = cmaster = master;
			for (chan &c : chans) {
				if (!c.playing || !c.p) continue;
				any = true;
				const pcm &p = *c.p;
				const int16_t *s = p.s.data();
				if (c.fresh) {
					c.cl = c.gl;
					c.cr = c.gr;
					c.fresh = false;
				}
				const float dl = (c.gl - c.cl) / float(n), dr = (c.gr - c.cr) / float(n);
				float gl = c.cl, gr = c.cr;
				uint64_t have = p.ready.load(std::memory_order_acquire);
				for (int i = 0; i < n; i++) {
					if (c.pos >= have) {
						const bool end = p.done.load(std::memory_order_acquire);
						have = p.ready.load(std::memory_order_acquire);
						if (c.pos >= have) {
							if (!end) {   // still decoding: it waits
								waits++;
								break;
							}
							if (c.loop && have > 0) {
								c.pos = 0;
							} else {
								c.playing = false;
								break;
							}
						}
					}
					acc_l[size_t(i)] += float(s[2 * c.pos]) * gl;
					acc_r[size_t(i)] += float(s[2 * c.pos + 1]) * gr;
					c.pos++;
					gl += dl;
					gr += dr;
				}
				c.cl = c.gl;
				c.cr = c.gr;
			}
		}
		if (!any) return false;
		for (int i = 0; i < n; i++) {
			const float level = 32767.f * (m0 + (m1 - m0) * float(i + 1) / float(n));
			left[i] = int16_t(std::lrint(level * round_off(acc_l[size_t(i)] / 32768.f)));
			right[i] = int16_t(std::lrint(level * round_off(acc_r[size_t(i)] / 32768.f)));
		}
		return true;
	}
};

av_audio::av_audio(av_files &files, av_scene &scene, log_fn log, const std::string &sound_log, int version) : m(new impl(files, scene, std::move(log), sound_log, version)) {}
av_audio::~av_audio() {}
void av_audio::command(const std::string &id, const json &attrs) { m->command(id, attrs); }
void av_audio::update() { m->update(); }
void av_audio::set_master(double v) { m->set_master(v); }
bool av_audio::mix(int16_t *left, int16_t *right, int frames) { return m->mix(left, right, frames); }

std::string av_audio::describe() const
{
	uint64_t waits;
	{
		std::lock_guard<std::mutex> lk(m->mu);
		waits = m->waits;
	}
	char b[360];
	snprintf(b, sizeof b, "sound: %zu channels, %zu groups; %llu played (at most %llu at once; %llu after a wait), %llu not played (channel busy), %llu cut off, %llu files decoded (%llu not found, %llu not decodable), %zu MB kept, %llu waits for decoding",
		m->channels.size(), m->groups.size(), (unsigned long long)m->plays, (unsigned long long)m->peak, (unsigned long long)m->waited,
		(unsigned long long)m->busy, (unsigned long long)m->cut, (unsigned long long)m->loads,
		(unsigned long long)m->missing, (unsigned long long)m->failed, m->kept >> 20, (unsigned long long)waits);
	return b;
}

} // namespace vpmu_proc
