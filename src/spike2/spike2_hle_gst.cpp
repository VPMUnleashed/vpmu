// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the host's gstreamer 0.10, glib and gobject. See spike2_hle.h
//
// What the game asks of gstreamer (SpiVideoStreamDecoder, Aerosmith 1.15.0 at 0x49c0dc):
//
//   filesrc (location) ! qtdemux ! queue ! vpudec (output-format 1: I420, frame-plus 2) ! fakesink
//   (signal-handoffs, sync), a bus watch, a GLib main loop on a thread of its own
//
// and what it does with it: PAUSED, the video's size from the sink pad's caps, PLAYING; each
// picture comes to its handoff callback as a GstBuffer, which it keeps and maps into a texture
// (glTexDirectVIVMap, GL_VIV_I420, the buffer's data); at the end its bus watch takes EOS, checks
// position against duration, and loops with a flushing seek to 0 or stops.
//
// Here a pipeline is the clip (spike2_video.h) and a clock: PAUSED opens the clip named by the
// source's location, PLAYING starts a streaming thread - the game's own pthread, running the stub
// library's worker routine - that decodes each picture into a buffer from a pool and calls the
// handoff at the picture's time. Messages go on the pipeline's bus; the thread in
// g_main_loop_run() takes them to the bus watch. Objects are guest memory laid out as gstreamer's
// (the game reads a GstBuffer's data and a GstMessage's type and source itself); what the host
// knows of each is kept beside, by address.

#include "spike2_hle.h"
#include "spike2_video.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>

namespace {

using call = spike2_hle::call;

// GTypes the program asks for; any distinct values do, g_type_check_instance_cast passes all
constexpr uint32_t TYPE_OBJECT = 0x50, TYPE_ELEMENT = 0x100, TYPE_BIN = 0x104, TYPE_PIPELINE = 0x108, TYPE_BUFFER = 0x200, TYPE_MESSAGE = 0x204;

// GstState, GstStateChangeReturn, GstFormat, GstSeekType, GstMessageType
enum : uint32_t { STATE_NULL = 1, STATE_READY = 2, STATE_PAUSED = 3, STATE_PLAYING = 4 };
enum : uint32_t { CHANGE_FAILURE = 0, CHANGE_SUCCESS = 1 };
enum : uint32_t { FORMAT_TIME = 3 };
enum : uint32_t { SEEK_TYPE_NONE = 0, SEEK_TYPE_CUR = 1, SEEK_TYPE_SET = 2, SEEK_TYPE_END = 3 };
enum : uint32_t { MESSAGE_EOS = 1, MESSAGE_ERROR = 2, MESSAGE_STATE_CHANGED = 0x40 };

// GstBuffer (0.10, 32-bit): GstMiniObject (class, refcount, flags, reserved), then
constexpr uint32_t BUF_REFCOUNT = 4, BUF_DATA = 16, BUF_SIZE = 20, BUF_TIMESTAMP = 24, BUF_DURATION = 32, BUF_OFFSET = 48, BUF_BYTES = 96;
// GstMessage: GstMiniObject, lock, cond, then type, timestamp (8-aligned), src
constexpr uint32_t MSG_TYPE = 24, MSG_TIMESTAMP = 32, MSG_SRC = 40, MSG_BYTES = 64;

constexpr uint32_t POOL_BUFFERS = 6;              // pictures a pipeline can have out at once
constexpr uint64_t IDLE_WAIT_NS = 100000000;      // how long an idle thread sleeps before it looks again

struct buffer { uint32_t addr = 0, picture = 0, bytes = 0; };

struct pipeline
{
	uint32_t addr = 0, bus = 0, source = 0, sink = 0;
	std::vector<uint32_t> elements;
	std::string location;
	std::unique_ptr<spike2_clip> clip;
	uint32_t state = STATE_NULL;
	// the clock: the stream time `segment_ns` was due at emulated time `base_ns`, at `rate`
	uint64_t base_ns = 0, segment_ns = 0, paused_at_ns = 0;
	double rate = 1.0;
	// the streaming thread
	bool streaming = false;
	uint32_t worker_tid = 0;
	int ready = -1;               // the decoded picture waiting for its time (index in the pool)
	uint64_t ready_pts = 0;
	int handed = -1;              // the picture the sink handed the game: its reference goes when the handoff returns
	bool at_end = false, eos_posted = false;
	uint64_t frames = 0;
	bool async = false, first_picture = true;
	uint32_t pending = 0;
	uint64_t poll_us = 0, play_us = 0;
	std::vector<buffer> pool;
};

struct element { std::string factory, name, location; uint32_t pipeline = 0; uint32_t handoff_fn = 0, handoff_data = 0; };
struct pad { uint32_t element = 0; std::string name; };
struct caps { uint32_t pipeline = 0; };
struct message { uint32_t type = 0; uint32_t old_state = 0, new_state = 0; std::string error; };
struct bus { uint32_t pipeline = 0, watch_fn = 0, watch_data = 0, watch_id = 0; std::deque<uint32_t> queue; };
struct idle { uint32_t id, fn, data; };
struct seek_event { double rate; uint32_t format, flags, start_type, stop_type; uint64_t start, stop; };

struct gst_state
{
	using clock = std::chrono::steady_clock;
	struct sample {
		const char *op;
		uint32_t id, pending;
		uint64_t us, cost, pts_ns, frame, latency;
		bool async;
	};
	size_t depth = 0, dropped = 0;
	std::string output;
	clock::time_point epoch;
	std::vector<sample> samples;
	// Location changes may arrive while the previous decoder is in a long
	// H.264 call. Its input is owned by the clip or mapped for the lifetime
	// of this machine. Only the guest thread accesses this list. Shutdown
	// destroys it (joining every worker) before the mappings are released.
	std::vector<std::unique_ptr<spike2_clip>> retiring;

	void collect()
	{
		retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
			[](const auto &clip) { return clip->stopped(); }), retiring.end());
	}

	void release_clip(pipeline &p)
	{
		if (!p.clip) return;
		if (!p.async) { p.clip.reset(); return; }
		p.clip->request_stop();
		collect();
		// Bound memory on a storm of replacements. Only that case has to
		// wait for an in-flight decode. Never detach a worker.
		if (retiring.size() >= 4) retiring.erase(retiring.begin());
		retiring.push_back(std::move(p.clip));
	}

	gst_state()
	{
#ifdef _WIN64
		depth = 2;
#endif
		if (const char *e = std::getenv("VPMU_VIDEO_AHEAD")) {
			char *end = nullptr;
			const long n = std::strtol(e, &end, 10);
			if (end != e && !*end && n >= 0) depth = size_t(std::min(8L, n));
		}
		const char *file = std::getenv("VPMU_VIDEO_STATS");
		if (file && *file) {
			output = file;
			samples.reserve(65536);
			epoch = clock::now();
		}
	}

	uint64_t timestamp() const
	{
		if (output.empty()) return 0;
		return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(clock::now() - epoch).count());
	}

	void record(const char *op, const pipeline &p, uint64_t cost, uint64_t pts = 0, uint64_t latency = 0)
	{
		if (output.empty()) return;
		if (samples.size() >= samples.capacity()) { ++dropped; return; }
		samples.push_back({op, p.addr, p.pending, timestamp(), cost, pts, p.frames, latency, p.async});
	}

	~gst_state()
	{
		if (output.empty()) return;
		FILE *out = std::fopen(output.c_str(), "w");
		if (!out) return;
		std::fputs("time_us,pipeline,op,host_us,pts_ns,frame,latency_us,pending,async\n", out);
		for (const auto &s : samples)
			std::fprintf(out, "%llu,%u,%s,%llu,%llu,%llu,%llu,%u,%u\n", (unsigned long long)s.us,
				s.id, s.op, (unsigned long long)s.cost, (unsigned long long)s.pts_ns, (unsigned long long)s.frame,
				(unsigned long long)s.latency, s.pending, unsigned(s.async));
		const auto us = std::chrono::duration_cast<std::chrono::microseconds>(epoch.time_since_epoch()).count();
		std::fprintf(out, "# dropped=%zu epoch_us=%lld\n", dropped, (long long)us);
		std::fclose(out);
	}

	std::map<uint32_t, element> elements;
	std::map<uint32_t, std::unique_ptr<pipeline>> pipelines;
	std::map<uint32_t, pad> pads;
	std::map<uint32_t, caps> caps_of;        // caps and their structures alike
	std::map<uint32_t, message> messages;
	std::map<uint32_t, bus> buses;
	std::map<uint32_t, seek_event> events;
	std::map<uint32_t, std::string> names;   // any object's name
	std::vector<idle> idles;
	std::map<uint32_t, bool> loop_quit;
	uint32_t loop_tid = 0;                  // the thread in g_main_loop_run
	uint32_t next_id = 1;
	std::vector<buffer> spare;              // buffers of pipelines that are gone, for the next ones
	std::vector<uint32_t> spare_messages;   // messages the bus watch has had, for the next ones
	bool decoder_told = false;              // the log has said which H.264 decoder the pictures come from
};
std::unique_ptr<gst_state> G;
const spike2_hle *G_owner = nullptr;      // the HLE that registered G: G goes with it (spike2_hle_release_gst)

uint32_t new_object(call &c, uint32_t type, uint32_t bytes = 256)
{
	const uint32_t obj = c.hle().alloc(bytes, 8);
	const uint32_t klass = c.hle().alloc(64, 8);
	c.mem().write32(klass, type);   // GTypeClass: g_type
	c.mem().write32(obj, klass);    // GTypeInstance: g_class
	c.mem().write32(obj + 4, 1);    // ref_count
	return obj;
}

pipeline *pipeline_of(uint32_t obj)
{
	auto p = G->pipelines.find(obj);
	if (p != G->pipelines.end()) return p->second.get();
	auto e = G->elements.find(obj);
	if (e != G->elements.end() && e->second.pipeline) { p = G->pipelines.find(e->second.pipeline); if (p != G->pipelines.end()) return p->second.get(); }
	auto pd = G->pads.find(obj);
	if (pd != G->pads.end()) return pipeline_of(pd->second.element);
	auto cp = G->caps_of.find(obj);
	if (cp != G->caps_of.end()) { p = G->pipelines.find(cp->second.pipeline); if (p != G->pipelines.end()) return p->second.get(); }
	return nullptr;
}

void wake(call &c, uint32_t tid) { if (tid) c.hle().wake(tid); }

void note(call &c, const std::string &line)
{
	char t[32];
	std::snprintf(t, sizeof(t), "[%10.6f] ", double(c.now_ns()) / 1e9);
	c.hle().log(std::string(t) + "gst: " + line);
}

std::string short_name(const std::string &location)
{
	// the clip's asset path is long; its last two parts tell clips apart
	size_t cut = location.rfind('/');
	if (cut != std::string::npos && cut > 0) cut = location.rfind('/', cut - 1);
	return cut == std::string::npos ? location : location.substr(cut + 1);
}

// A message on the pipeline's bus, for the main loop to take to the bus watch
void post(call &c, pipeline &p, const message &m)
{
	if (!p.bus) return;
	uint32_t msg = 0;
	if (!G->spare_messages.empty()) {
		msg = G->spare_messages.back();
		G->spare_messages.pop_back();
		c.mem().write32(msg + 4, 1); // ref_count
	} else msg = new_object(c, TYPE_MESSAGE, MSG_BYTES);
	c.mem().write32(msg + MSG_TYPE, m.type);
	c.mem().write64(msg + MSG_TIMESTAMP, c.now_ns());
	c.mem().write32(msg + MSG_SRC, p.addr);
	G->messages[msg] = m;
	G->buses[p.bus].queue.push_back(msg);
	wake(c, G->loop_tid);
}

// A message the bus watch has had: the bus lets go of it (gst_bus_add_watch's dispatch unrefs it), and unless
// the game took a reference of its own it is free for the next post (the HLE heap has no free)
void message_done(call &c, uint32_t msg)
{
	uint32_t refs = 1;
	c.mem().read32(msg + 4, refs);
	if (refs > 1) { c.mem().write32(msg + 4, refs - 1); return; }
	G->messages.erase(msg);
	G->spare_messages.push_back(msg);
}

uint64_t position(const pipeline &p, uint64_t now)
{
	if (!p.clip) return 0;
	uint64_t pos = p.state == STATE_PLAYING ? p.segment_ns + uint64_t(double(now >= p.base_ns ? now - p.base_ns : 0) * p.rate) : p.paused_at_ns;
	return std::min(pos, p.clip->duration_ns());
}

void restart_clock(pipeline &p, uint64_t now, uint64_t stream_ns)
{
	p.segment_ns = stream_ns;
	p.base_ns = now;
	p.paused_at_ns = stream_ns;
}

void release_ready(pipeline &p, call &c)
{
	if (p.ready >= 0) c.mem().write32(p.pool[size_t(p.ready)].addr + BUF_REFCOUNT, 0);
	p.ready = -1;
}

// Drops the sink's reference to the picture it handed the game (the game took its own if it keeps it)
void release_handed(pipeline &p, call &c)
{
	if (p.handed < 0) return;
	const uint32_t ref = p.pool[size_t(p.handed)].addr + BUF_REFCOUNT;
	uint32_t n = 0;
	c.mem().read32(ref, n);
	c.mem().write32(ref, n ? n - 1 : 0);
	p.handed = -1;
}

// Back to the start of the stream, as READY leaves it
void rewind(call &c, pipeline &p)
{
	release_ready(p, c);
	if (p.clip) p.clip->seek(0);
	p.at_end = p.eos_posted = false;
	p.rate = 1.0;
	restart_clock(p, c.now_ns(), 0);
}

// The game let go of the pipeline: its buffers go to the next one, its streaming thread ends
void retire(call &c, uint32_t addr)
{
	auto it = G->pipelines.find(addr);
	if (it == G->pipelines.end()) return;
	pipeline &p = *it->second;
	release_ready(p, c);
	release_handed(p, c);
	for (const buffer &b : p.pool) G->spare.push_back(b);
	wake(c, p.worker_tid);
	if (p.bus) {
		auto bi = G->buses.find(p.bus);
		if (bi != G->buses.end()) for (uint32_t msg : bi->second.queue) message_done(c, msg); // never delivered
		G->buses.erase(p.bus);
	}
	const uint64_t start = G->timestamp();
	G->release_clip(p);
	G->record("retire", p, G->timestamp() - start);
	G->pipelines.erase(it);
}

void do_seek(call &c, pipeline &p, double rate, uint32_t start_type, uint64_t start)
{
	if (!p.clip) return;
	const uint64_t target = start_type == SEEK_TYPE_SET ? start : position(p, c.now_ns());
	if (rate > 0) p.rate = rate;
	release_ready(p, c);
	const uint64_t begin = G->timestamp();
	p.clip->seek(target);
	p.first_picture = true;
	p.play_us = begin;
	p.pending = 0;
	p.poll_us = 0;
	G->record("seek", p, G->timestamp() - begin, target);
	p.at_end = p.eos_posted = false;
	restart_clock(p, c.now_ns(), target);
	note(c, short_name(p.location) + " seek to " + std::to_string(target / 1000000) + " ms, rate " + std::to_string(p.rate));
	wake(c, p.worker_tid);
}

bool open_clip(call &c, pipeline &p)
{
	if (p.clip) return true;
	const uint64_t begin = G->timestamp();
	// the clip read where it lies (a set file), as filesrc reads it: a copy of it whole would be read
	// here, on the machine's thread - Led Zeppelin's songs (80-400 MB from the set's disk) stopped the
	// machine for 6.5-18 s at each one's start, the flippers, slings and pops with it
	const auto &cfg = c.hle().cfg();
	std::vector<uint8_t> bytes;
	const uint8_t *data = nullptr;
	size_t size = 0;
	std::string error;
	auto clip = std::make_unique<spike2_clip>();
	if (p.location.empty()) error = "cannot read \"\"";
	else if (cfg.map_file && cfg.map_file(p.location, data, size)) { if (!clip->open(data, size, error)) error = p.location + ": " + error; }
	else if (!cfg.read_file || !cfg.read_file(p.location, bytes)) error = "cannot read \"" + p.location + "\"";
	else if (!clip->open(std::move(bytes), error)) error = p.location + ": " + error;
	if (!error.empty()) {
		G->record("open_error", p, G->timestamp() - begin);
		c.hle().log("gst: " + error);
		message m;
		m.type = MESSAGE_ERROR;
		m.error = error;
		post(c, p, m);
		return false;
	}
	p.clip = std::move(clip);
	p.async = false;
	p.first_picture = true;
	p.pending = 0;
	p.poll_us = 0;
	// the pictures come from the system's H.264 decoder: which one, or why there is none, once
	if (!G->decoder_told) {
		G->decoder_told = true;
		std::string what;
		if (spike2_clip::can_decode(what)) c.hle().log("video: H.264 pictures from " + what);
		else c.hle().log("video: no H.264 decoder, the LCD's video clips play without pictures - " + what);
	}
	// the pool: buffers whose pictures fit the clip - its own, then ones that are free again, then new
	release_handed(p, c);
	const uint32_t bytes_needed = uint32_t(p.clip->picture_bytes());
	for (auto &b : p.pool) if (b.bytes < bytes_needed) { G->spare.push_back(b); b = buffer(); }
	p.pool.erase(std::remove_if(p.pool.begin(), p.pool.end(), [](const buffer &b) { return !b.addr; }), p.pool.end());
	for (auto s = G->spare.begin(); s != G->spare.end() && p.pool.size() < POOL_BUFFERS; ) {
		uint32_t refs = 1;
		c.mem().read32(s->addr + BUF_REFCOUNT, refs);
		if (s->bytes >= bytes_needed && !refs) { p.pool.push_back(*s); s = G->spare.erase(s); }
		else ++s;
	}
	while (p.pool.size() < POOL_BUFFERS) {
		buffer b;
		b.addr = new_object(c, TYPE_BUFFER, BUF_BYTES);
		c.mem().write32(b.addr + BUF_REFCOUNT, 0);
		b.picture = c.hle().alloc(bytes_needed, 64);
		b.bytes = bytes_needed;
		p.pool.push_back(b);
	}
	p.ready = p.handed = -1;
	G->record("open", p, G->timestamp() - begin);
	p.at_end = p.eos_posted = false;
	restart_clock(p, c.now_ns(), 0);
	note(c, p.location + " - " + std::to_string(p.clip->width()) + "x" + std::to_string(p.clip->height()) + ", " +
		std::to_string(p.clip->frames()) + " pictures, " + std::to_string(p.clip->duration_ns() / 1000000) + " ms");
	return true;
}

// The streaming thread's next step: give back the picture the last handoff had, decode the next,
// wait for its time, hand it to the sink's handoff callback; at the end, EOS
void stream(call &c, uint32_t pipeline_addr)
{
	auto it = G->pipelines.find(pipeline_addr);
	if (it == G->pipelines.end()) return; // the pipeline is gone: the thread ends
	pipeline &p = *it->second;
	p.worker_tid = c.tid();
	const uint64_t now = c.now_ns();
	release_handed(p, c);
	if (p.state != STATE_PLAYING || !p.clip || !p.sink) { c.wait_until(now + IDLE_WAIT_NS, true); return; }
	if (p.ready < 0 && !p.at_end) {
		int free_slot = -1;
		for (size_t i = 0; i < p.pool.size() && free_slot < 0; i++) {
			uint32_t n = 1;
			c.mem().read32(p.pool[i].addr + BUF_REFCOUNT, n);
			if (!n) free_slot = int(i);
		}
		if (free_slot < 0) { c.wait_until(now + 2000000, true); return; } // every picture is still out
		buffer &b = p.pool[size_t(free_slot)];
		uint8_t *dst = c.mem().host(b.picture, b.bytes);
		uint64_t pts = 0;
		const uint64_t begin = G->timestamp();
		spike2_clip::decode_stats stats;
		const auto status = dst ? p.clip->poll_next(dst, pts, p.first_picture && !G->output.empty() ? &stats : nullptr) : spike2_clip::result::end;
		p.poll_us += G->timestamp() - begin;
		if (status == spike2_clip::result::pending) {
			// Yield just this guest pthread. No buffer acquired, no advance of
			// the stream clock, and no end-of-stream message while decoding.
			++p.pending;
			c.wait_until(now + 1000000, true);
			return;
		}
		if (status == spike2_clip::result::picture) {
			G->record("picture", p, p.poll_us, pts);
			if (p.first_picture && p.async) G->record("decoded", p, stats.work_us, pts, stats.queued_us);
			p.ready = free_slot;
			p.ready_pts = pts;
			c.mem().write32(b.addr + BUF_REFCOUNT, 1);
		} else {
			G->record(dst ? "end" : "bad_buffer", p, p.poll_us);
			p.at_end = true;
		}
		p.pending = 0;
		p.poll_us = 0;
	}
	if (p.ready < 0) { // the end: EOS once the last picture's time is over
		const uint64_t end_ns = p.base_ns + uint64_t(double(p.clip->duration_ns() > p.segment_ns ? p.clip->duration_ns() - p.segment_ns : 0) / p.rate);
		if (now < end_ns) { c.wait_until(end_ns, true); return; }
		if (!p.eos_posted) {
			p.eos_posted = true;
			note(c, short_name(p.location) + " ends, " + std::to_string(p.frames) + " pictures handed over");
			message m;
			m.type = MESSAGE_EOS;
			post(c, p, m);
		}
		c.wait_until(now + IDLE_WAIT_NS, true);
		return;
	}
	const uint64_t due = p.base_ns + uint64_t(double(p.ready_pts > p.segment_ns ? p.ready_pts - p.segment_ns : 0) / p.rate);
	if (now < due) { c.wait_until(due, true); return; }
	buffer &b = p.pool[size_t(p.ready)];
	c.mem().write32(b.addr + BUF_DATA, b.picture);
	c.mem().write32(b.addr + BUF_SIZE, b.bytes);
	c.mem().write64(b.addr + BUF_TIMESTAMP, p.ready_pts);
	c.mem().write64(b.addr + BUF_DURATION, p.clip->frames() ? p.clip->duration_ns() / p.clip->frames() : 0);
	if (!p.frames) note(c, short_name(p.location) + " first picture to the sink, thread " + std::to_string(c.tid()));
	c.mem().write64(b.addr + BUF_OFFSET, p.frames++);
	p.handed = p.ready;
	p.ready = -1;
	const element &sink = G->elements[p.sink];
	if (!sink.handoff_fn) { c.wait_until(now + 1000000, true); return; } // nobody listens: the picture goes back next time
	uint32_t sink_pad = 0;
	for (const auto &pd : G->pads) if (pd.second.element == p.sink) sink_pad = pd.first;
	if (p.first_picture) {
		if (!G->retiring.empty()) G->collect();
		G->record("first", p, 0, p.ready_pts, G->timestamp() - p.play_us);
		p.first_picture = false;
	}
	c.worker_call(sink.handoff_fn, { p.sink, b.addr, sink_pad, sink.handoff_data });
}

// The main loop's next step: a bus message to its watch, or an idle callback, or a wait
void main_loop_step(call &c, uint32_t loop)
{
	if (G->loop_quit[loop]) { G->loop_tid = 0; c.ret(0); return; }
	G->loop_tid = c.tid();
	for (auto &b : G->buses) {
		bus &bs = b.second;
		if (bs.queue.empty()) continue;
		const uint32_t msg = bs.queue.front();
		bs.queue.pop_front();
		if (!bs.watch_fn) { message_done(c, msg); continue; }
		auto handled = std::make_shared<bool>(false);
		const uint32_t bus_addr = b.first;
		c.call_guest(bs.watch_fn, { bus_addr, msg, bs.watch_data }, [loop, bus_addr, msg, handled](call &c) {
			if (!*handled) {
				*handled = true;
				if (!c.result()) { auto it = G->buses.find(bus_addr); if (it != G->buses.end()) it->second.watch_fn = 0; }
				message_done(c, msg);
			}
			main_loop_step(c, loop);
		});
		return;
	}
	if (!G->idles.empty()) {
		const idle i = G->idles.front();
		auto handled = std::make_shared<bool>(false);
		c.call_guest(i.fn, { i.data }, [loop, i, handled](call &c) {
			if (!*handled) {
				*handled = true;
				auto it = std::find_if(G->idles.begin(), G->idles.end(), [&](const idle &x) { return x.id == i.id; });
				if (it != G->idles.end()) {
					const idle keep = *it;
					G->idles.erase(it);
					if (c.result()) G->idles.push_back(keep); // TRUE: again, after the others
				}
			}
			main_loop_step(c, loop);
		});
		return;
	}
	c.wait_until(c.now_ns() + IDLE_WAIT_NS, true);
}

// A guest thread for `fn(data)`: the game's own pthread_create, through its PLT
void start_thread(call &c, uint32_t fn, uint32_t data, std::function<void (call &, uint32_t)> then)
{
	const uint32_t create = c.hle().plt("pthread_create");
	if (!create) { c.hle().log("gst: the program has no pthread_create to start a thread with"); then(c, 0); return; }
	const uint32_t handle = c.hle().alloc(8, 8);
	c.call_guest(create, { handle, 0, fn, data }, [handle, then](call &c) { then(c, c.result() == 0 ? handle : 0); });
}

} // anonymous namespace

void spike2_hle_release_gst(const spike2_hle &hle)
{
	if (G_owner != &hle) return;
	G.reset();
	G_owner = nullptr;
}

void spike2_hle_register_gst(spike2_hle &hle)
{
	G = std::make_unique<gst_state>();
	G_owner = &hle;
	auto ret_true = [](call &c) { c.ret(1); };
	auto ret_self = [](call &c) { c.ret(c.arg(0)); };
	auto nothing = [](call &) {};

	// ---- glib and gobject
	hle.add_handler("g_type_check_instance_cast", ret_self);
	hle.add_handler("g_free", nothing);
	hle.add_handler("g_error_free", nothing);
	auto print = [](call &c) { std::string s = c.str(0); while (!s.empty() && s.back() == '\n') s.pop_back(); c.hle().log("[glib] " + s); };
	hle.add_handler("g_print", print);
	hle.add_handler("g_printerr", print);
	hle.add_handler("g_object_set", [](call &c) {
		// (object, name, value, name, value, ..., NULL): the properties the program sets are words
		const uint32_t obj = c.arg(0);
		for (int i = 1; i < 16; i += 2) {
			const uint32_t name_ptr = c.arg(i);
			if (!name_ptr) break;
			std::string name;
			c.mem().read_string(name_ptr, name, 64);
			const uint32_t value = c.arg(i + 1);
			auto e = G->elements.find(obj);
			if (name == "location" && e != G->elements.end()) {
				c.mem().read_string(value, e->second.location, 512);
				pipeline *p = pipeline_of(obj);
				if (p && p->location != e->second.location) {
					p->location = e->second.location;
					release_ready(*p, c);
					const uint64_t begin = G->timestamp();
					G->release_clip(*p);
					G->record("replace", *p, G->timestamp() - begin);
				}
			}
			if (c.hle().cfg().trace) c.hle().log("gst: g_object_set(" + (e != G->elements.end() ? e->second.name : std::string("?")) + ", " + name + ")");
		}
	});
	hle.add_handler("g_signal_connect_data", [](call &c) {
		// (instance, signal, handler, data, destroy, flags)
		std::string signal = c.str(1);
		auto e = G->elements.find(c.arg(0));
		if (e != G->elements.end() && signal == "handoff") { e->second.handoff_fn = c.arg(2); e->second.handoff_data = c.arg(3); }
		c.ret(G->next_id++);
	});
	hle.add_handler("g_main_loop_new", [](call &c) { const uint32_t loop = new_object(c, TYPE_OBJECT); G->loop_quit[loop] = false; c.ret(loop); });
	hle.add_handler("g_main_loop_run", [](call &c) { main_loop_step(c, c.arg(0)); });
	hle.add_handler("g_main_loop_quit", [](call &c) { G->loop_quit[c.arg(0)] = true; wake(c, G->loop_tid); });
	hle.add_handler("g_main_loop_unref", nothing);
	hle.add_handler("g_idle_add", [](call &c) { const uint32_t id = G->next_id++; G->idles.push_back({ id, c.arg(0), c.arg(1) }); wake(c, G->loop_tid); c.ret(id); });
	hle.add_handler("g_source_remove", [](call &c) {
		const uint32_t id = c.arg(0);
		G->idles.erase(std::remove_if(G->idles.begin(), G->idles.end(), [&](const idle &i) { return i.id == id; }), G->idles.end());
		for (auto &b : G->buses) if (b.second.watch_id == id) b.second.watch_fn = 0;
		c.ret(1);
	});
	hle.add_handler("g_thread_new", [](call &c) {
		// (name, func, data): a pthread of the game's running func(data)
		const std::string name = c.str(0);
		const uint32_t fn = c.arg(1), data = c.arg(2);
		start_thread(c, fn, data, [name](call &c, uint32_t handle) {
			if (!handle) { c.ret(0); return; }
			const uint32_t thread = new_object(c, TYPE_OBJECT);
			c.mem().write32(thread + 8, handle);
			c.hle().log("gst: thread \"" + name + "\" started");
			c.ret(thread);
		});
	});
	hle.add_handler("g_thread_exit", [](call &c) {
		// the thread ends: the game's pthread_exit, which does not come back
		const uint32_t fn = c.hle().plt("pthread_exit");
		if (fn) c.call_guest(fn, { c.arg(0) }, [](call &) {});
	});
	hle.add_handler("g_thread_join", [](call &c) {
		const uint32_t fn = c.hle().plt("pthread_join");
		uint32_t handle = 0, id = 0;
		if (c.arg(0)) c.mem().read32(c.arg(0) + 8, handle);
		if (handle) c.mem().read32(handle, id);
		if (!fn || !id) { c.ret(0); return; }
		const uint32_t result = c.hle().alloc(4, 4);
		c.call_guest(fn, { id, result }, [result](call &c) { uint32_t v = 0; c.mem().read32(result, v); c.ret(v); });
	});

	// ---- gstreamer
	hle.add_handler("gst_init_check", ret_true);
	hle.add_handler("gst_deinit", nothing);
	hle.add_handler("_gst_debug_bin_to_dot_file", nothing);
	for (const char *t : { "gst_bin_get_type", "gst_element_get_type", "gst_object_get_type", "gst_pipeline_get_type" }) {
		const std::string n = t;
		const uint32_t v = n == "gst_bin_get_type" ? TYPE_BIN : n == "gst_pipeline_get_type" ? TYPE_PIPELINE : n == "gst_element_get_type" ? TYPE_ELEMENT : TYPE_OBJECT;
		hle.add_handler(t, [v](call &c) { c.ret(v); });
	}
	hle.add_handler("gst_element_factory_make", [](call &c) {
		const uint32_t obj = new_object(c, TYPE_ELEMENT);
		element e;
		e.factory = c.str(0);
		e.name = c.arg(1) ? c.str(1) : e.factory;
		G->elements[obj] = e;
		G->names[obj] = e.name;
		c.ret(obj);
	});
	hle.add_handler("gst_pipeline_new", [](call &c) {
		const uint32_t obj = new_object(c, TYPE_PIPELINE);
		auto p = std::make_unique<pipeline>();
		p->addr = obj;
		G->pipelines[obj] = std::move(p);
		G->names[obj] = c.arg(0) ? c.str(0) : "pipeline";
		c.ret(obj);
	});
	hle.add_handler("gst_bin_add_many", [](call &c) {
		// (bin, element, ..., NULL)
		pipeline *p = pipeline_of(c.arg(0));
		for (int i = 1; i < 16 && p; i++) {
			const uint32_t el = c.arg(i);
			if (!el) break;
			auto e = G->elements.find(el);
			if (e == G->elements.end()) continue;
			e->second.pipeline = p->addr;
			p->elements.push_back(el);
			if (e->second.factory == "filesrc" || e->second.factory == "appsrc") {
				p->source = el;
				p->location = e->second.location;
			}
			if (e->second.factory == "fakesink" || e->second.factory == "appsink") p->sink = el;
		}
	});
	hle.add_handler("gst_element_link_many", ret_true);
	hle.add_handler("gst_pad_link", [](call &c) { c.ret(0); }); // GST_PAD_LINK_OK
	hle.add_handler("gst_bin_get_by_name", [](call &c) {
		const std::string name = c.str(1);
		uint32_t found = 0;
		for (const auto &e : G->elements) if (e.second.name == name && (!pipeline_of(c.arg(0)) || e.second.pipeline == c.arg(0))) found = e.first;
		c.ret(found);
	});
	auto get_pad = [](call &c) {
		const uint32_t el = c.arg(0);
		const std::string name = c.str(1);
		for (const auto &pd : G->pads) if (pd.second.element == el && pd.second.name == name) { c.ret(pd.first); return; }
		const uint32_t obj = new_object(c, TYPE_OBJECT);
		G->pads[obj] = { el, name };
		G->names[obj] = name;
		c.ret(obj);
	};
	hle.add_handler("gst_element_get_static_pad", get_pad);
	hle.add_handler("gst_element_get_pad", get_pad);
	hle.add_handler("gst_object_get_name", [](call &c) {
		auto n = G->names.find(c.arg(0));
		c.ret(c.hle().alloc_string(n == G->names.end() ? "object" : n->second));
	});
	hle.add_handler("gst_pad_get_negotiated_caps", [](call &c) {
		pipeline *p = pipeline_of(c.arg(0));
		if (!p || !p->clip) { c.ret(0); return; }
		const uint32_t obj = new_object(c, TYPE_OBJECT);
		G->caps_of[obj] = { p->addr };
		c.ret(obj);
	});
	hle.add_handler("gst_caps_get_structure", [](call &c) {
		auto cp = G->caps_of.find(c.arg(0));
		if (cp == G->caps_of.end()) { c.ret(0); return; }
		const uint32_t obj = new_object(c, TYPE_OBJECT);
		G->caps_of[obj] = cp->second;
		c.ret(obj);
	});
	hle.add_handler("gst_structure_get_int", [](call &c) {
		// (structure, field, int *value): the video's size
		pipeline *p = pipeline_of(c.arg(0));
		const std::string field = c.str(1);
		if (!p || !p->clip || (field != "width" && field != "height")) { c.ret(0); return; }
		c.mem().write32(c.arg(2), field == "width" ? p->clip->width() : p->clip->height());
		c.ret(1);
	});
	hle.add_handler("gst_caps_unref", nothing);
	hle.add_handler("gst_object_unref", [](call &c) {
		// a pipeline goes with its last reference (the others are not counted)
		const uint32_t obj = c.arg(0);
		if (!G->pipelines.count(obj)) return;
		uint32_t n = 0;
		c.mem().read32(obj + 4, n);
		c.mem().write32(obj + 4, n ? n - 1 : 0);
		if (n <= 1) retire(c, obj);
	});
	hle.add_handler("gst_mini_object_ref", [](call &c) {
		uint32_t n = 0;
		c.mem().read32(c.arg(0) + 4, n);
		c.mem().write32(c.arg(0) + 4, n + 1);
		c.ret(c.arg(0));
	});
	hle.add_handler("gst_mini_object_unref", [](call &c) {
		uint32_t n = 0;
		if (!c.arg(0)) return;
		c.mem().read32(c.arg(0) + 4, n);
		c.mem().write32(c.arg(0) + 4, n ? n - 1 : 0);
	});
	hle.add_handler("gst_buffer_new", [](call &c) { c.ret(new_object(c, TYPE_BUFFER, BUF_BYTES)); });

	hle.add_handler("gst_pipeline_get_bus", [](call &c) {
		pipeline *p = pipeline_of(c.arg(0));
		if (!p) { c.ret(0); return; }
		if (!p->bus) { p->bus = new_object(c, TYPE_OBJECT); G->buses[p->bus].pipeline = p->addr; }
		c.ret(p->bus);
	});
	hle.add_handler("gst_bus_add_watch", [](call &c) {
		bus &b = G->buses[c.arg(0)];
		b.watch_fn = c.arg(1);
		b.watch_data = c.arg(2);
		b.watch_id = G->next_id++;
		c.ret(b.watch_id);
	});
	hle.add_handler("gst_message_parse_state_changed", [](call &c) {
		const message &m = G->messages[c.arg(0)];
		if (c.arg(1)) c.mem().write32(c.arg(1), m.old_state);
		if (c.arg(2)) c.mem().write32(c.arg(2), m.new_state);
		if (c.arg(3)) c.mem().write32(c.arg(3), 0);
	});
	hle.add_handler("gst_message_parse_error", [](call &c) {
		// (message, GError **, gchar **debug): GError { domain, code, message }
		const message &m = G->messages[c.arg(0)];
		if (c.arg(1)) {
			const uint32_t err = c.hle().alloc(12, 4);
			c.mem().write32(err + 8, c.hle().alloc_string(m.error));
			c.mem().write32(c.arg(1), err);
		}
		if (c.arg(2)) c.mem().write32(c.arg(2), 0);
	});

	hle.add_handler("gst_element_set_state", [](call &c) {
		pipeline *p = G->pipelines.count(c.arg(0)) ? G->pipelines[c.arg(0)].get() : nullptr;
		const uint32_t want = c.arg(1);
		if (!p) { c.ret(CHANGE_SUCCESS); return; } // an element alone: nothing to do
		const uint32_t was = p->state;
		const uint64_t now = c.now_ns();
		if (want < STATE_NULL || want > STATE_PLAYING) { c.ret(CHANGE_FAILURE); return; }
		const bool opened = !p->clip;
		if (want >= STATE_PAUSED && !open_clip(c, *p)) { c.ret(CHANGE_FAILURE); return; }
		if (was == STATE_PLAYING && want != STATE_PLAYING) p->paused_at_ns = position(*p, now);
		if (want != STATE_PLAYING && p->clip) p->clip->pause_ahead();
		if (want <= STATE_READY) {
			rewind(c, *p);
			p->pending = 0;
			p->poll_us = 0;
		}
		if (want == STATE_PLAYING && (was != STATE_PLAYING || opened)) {
			p->play_us = G->timestamp();
			p->first_picture = true;
			if (G->depth) p->async = p->clip->start_ahead(G->depth, !G->output.empty());
			G->record("play", *p, G->timestamp() - p->play_us);
		}
		if (want == STATE_PLAYING && was != STATE_PLAYING) restart_clock(*p, now, p->paused_at_ns);
		p->state = want;
		// a message for each step, as the pipeline goes through the states between
		for (uint32_t s = was; s != want; ) {
			message m;
			m.type = MESSAGE_STATE_CHANGED;
			m.old_state = s;
			s = want > s ? s + 1 : s - 1;
			m.new_state = s;
			post(c, *p, m);
		}
		if (was != want) wake(c, p->worker_tid);
		static const char *const state_names[] = { "PENDING", "NULL", "READY", "PAUSED", "PLAYING" };
		if (was != want) note(c, short_name(p->location) + " " + state_names[was] + " -> " + state_names[want]);
		if (want == STATE_PLAYING && !p->streaming) {
			// the streaming thread: the game's own pthread running the worker routine
			p->streaming = true;
			const uint32_t addr = p->addr;
			const uint32_t worker = c.hle().add_worker([addr](call &c) { stream(c, addr); });
			start_thread(c, c.hle().worker_entry(), worker, [](call &c, uint32_t) { c.ret(CHANGE_SUCCESS); });
			return;
		}
		c.ret(CHANGE_SUCCESS);
	});
	hle.add_handler("gst_element_get_state", [](call &c) {
		pipeline *p = pipeline_of(c.arg(0));
		if (c.arg(1)) c.mem().write32(c.arg(1), p ? p->state : STATE_PLAYING);
		if (c.arg(2)) c.mem().write32(c.arg(2), 0);
		c.ret(CHANGE_SUCCESS);
	});
	auto query = [](bool duration) {
		return [duration](call &c) {
			// (element, GstFormat *format, gint64 *value)
			pipeline *p = pipeline_of(c.arg(0));
			uint32_t format = 0;
			if (c.arg(1)) c.mem().read32(c.arg(1), format);
			if (!p || !p->clip || format != FORMAT_TIME) { c.ret(0); return; }
			c.mem().write64(c.arg(2), duration ? p->clip->duration_ns() : position(*p, c.now_ns()));
			c.ret(1);
		};
	};
	hle.add_handler("gst_element_query_position", query(false));
	hle.add_handler("gst_element_query_duration", query(true));
	hle.add_handler("gst_element_seek", [](call &c) {
		// (element, gdouble rate [d0], format, flags, start_type, gint64 start, stop_type, gint64 stop)
		pipeline *p = pipeline_of(c.arg(0));
		if (!p || c.arg(1) != FORMAT_TIME) { c.ret(0); return; }
		do_seek(c, *p, c.darg(0), c.arg(3), c.stack64(0));
		c.ret(1);
	});
	hle.add_handler("gst_event_new_seek", [](call &c) {
		// (gdouble rate [d0], format, flags, start_type, gint64 start [stack], stop_type, gint64 stop)
		const uint32_t ev = new_object(c, TYPE_OBJECT, 64);
		G->events[ev] = { c.darg(0), c.arg(0), c.arg(1), c.arg(2), c.stack32(8), c.stack64(0), c.stack64(16) };
		c.ret(ev);
	});
	hle.add_handler("gst_element_send_event", [](call &c) {
		pipeline *p = pipeline_of(c.arg(0));
		auto ev = G->events.find(c.arg(1));
		if (!p || ev == G->events.end() || ev->second.format != FORMAT_TIME) { c.ret(0); return; }
		do_seek(c, *p, ev->second.rate, ev->second.start_type, ev->second.start);
		c.ret(1);
	});
	hle.add_handler("gst_app_src_push_buffer", [](call &c) { c.ret(0); });   // GST_FLOW_OK (embedded clips: not yet)
	hle.add_handler("gst_app_src_end_of_stream", [](call &c) { c.ret(0); });
}

std::string spike2_hle_gst_counters()
{
	if (!G) return std::string();
	size_t clips = 0, bytes = 0;
	for (const auto &p : G->pipelines) if (p.second->clip) { clips++; bytes += p.second->clip->file_bytes(); }
	return "pipelines " + std::to_string(G->pipelines.size()) + " (" + std::to_string(clips) + " clips, " + std::to_string(bytes >> 20)
		+ " MB), elements " + std::to_string(G->elements.size()) + ", messages " + std::to_string(G->messages.size())
		+ ", names " + std::to_string(G->names.size()) + ", spare buffers " + std::to_string(G->spare.size());
}
