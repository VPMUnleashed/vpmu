// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the LCD's video clips. See spike2_video.h

#include "spike2_video.h"
#include "spike2_set.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>

struct spike2_clip::ahead_state
{
	using clock = std::chrono::steady_clock;
	struct ready {
		std::vector<uint8_t> i420;
		uint64_t pts_ns = 0;
		clock::time_point begin, done;
	};
	bool trace = false;
	std::thread worker;
	std::mutex mutex;
	std::condition_variable wake;
	std::deque<ready> pictures;       // decoded, in presentation order
	std::vector<std::vector<uint8_t>> spare; // buffers to decode into
	bool stop = false, ended = false, seek_pending = false, paused = false;
	std::atomic<bool> finished{false};
	uint64_t seek_ns = 0;
	size_t depth = 0;
};

namespace {

uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint16_t be16(const uint8_t *p) { return uint16_t((p[0] << 8) | p[1]); }
uint64_t be64(const uint8_t *p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }

// One box (atom): its type and its contents
struct box { uint32_t type = 0; const uint8_t *data = nullptr; uint64_t size = 0; };

constexpr uint32_t fourcc(const char *s) { return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]); }

// The boxes directly inside [p, p + n)
std::vector<box> children(const uint8_t *p, uint64_t n)
{
	std::vector<box> out;
	uint64_t at = 0;
	while (at + 8 <= n) {
		uint64_t size = be32(p + at), head = 8;
		const uint32_t type = be32(p + at + 4);
		if (size == 1) { if (at + 16 > n) break; size = be64(p + at + 8); head = 16; }
		else if (size == 0) size = n - at;
		if (size < head || at + size > n) break;
		out.push_back({ type, p + at + head, size - head });
		at += size;
	}
	return out;
}

const box *find(const std::vector<box> &list, uint32_t type)
{
	for (const box &b : list) if (b.type == type) return &b;
	return nullptr;
}

} // anonymous namespace

spike2_clip::spike2_clip() = default;
spike2_clip::~spike2_clip() { stop_ahead(); }

void spike2_clip::request_stop()
{
	if (!m_ahead_state) return;
	{ std::lock_guard<std::mutex> lock(m_ahead_state->mutex); m_ahead_state->stop = true; }
	m_ahead_state->wake.notify_all();
}

bool spike2_clip::stopped() const
{
	return !m_ahead_state || m_ahead_state->finished.load(std::memory_order_acquire);
}

void spike2_clip::stop_ahead()
{
	if (!m_ahead_state) return;
	request_stop();
	if (m_ahead_state->worker.joinable()) m_ahead_state->worker.join();
	m_ahead_state.reset();
}

void spike2_clip::ahead_main()
{
	ahead_state &a = *m_ahead_state;
	std::unique_lock<std::mutex> lock(a.mutex);
	for (;;) {
		a.wake.wait(lock, [&a] { return a.stop || (!a.paused && (a.seek_pending || (!a.ended && a.pictures.size() < a.depth))); });
		if (a.stop) {
			lock.unlock();
			m_decoder.reset();
			a.finished.store(true, std::memory_order_release);
			return;
		}
		if (a.seek_pending) {
			const uint64_t ns = a.seek_ns;
			a.seek_pending = false;
			a.ended = false;
			lock.unlock();
			seek_sync(ns);
			lock.lock();
			continue; // (another seek may have come meanwhile)
		}
		ahead_state::ready r;
		if (!a.spare.empty()) { r.i420 = std::move(a.spare.back()); a.spare.pop_back(); }
		lock.unlock();
		if (a.trace) r.begin = ahead_state::clock::now();
		const bool ok = decode_picture(r.pts_ns);
		if (ok) {
			// Recycle the decoder's packed buffer directly when the sizes agree.
			if (m_picture.width == m_width && m_picture.height == m_height && m_picture.i420.size() == picture_bytes()) {
				r.i420.swap(m_picture.i420);
			} else {
				r.i420.resize(picture_bytes());
				take(m_picture, r.i420.data());
			}
		}
		lock.lock();
		if (a.seek_pending) { a.spare.push_back(std::move(r.i420)); continue; } // from before the seek: dropped
		if (a.trace) r.done = ahead_state::clock::now();
		if (ok) a.pictures.push_back(std::move(r)); else a.ended = true;
		a.wake.notify_all();
	}
}

uint64_t spike2_clip::frame_pts_ns(size_t i) const
{
	return i < m_samples.size() ? uint64_t(std::max<int64_t>(m_samples[i].pts, 0)) * 1000000000ull / m_timescale : m_duration_ns;
}

bool spike2_clip::open(std::vector<uint8_t> file, std::string &error)
{
	stop_ahead();
	m_file = std::move(file);
	m_data = m_file.data();
	m_size = m_file.size();
	return parse(error);
}

bool spike2_clip::open(const uint8_t *data, size_t size, std::string &error)
{
	stop_ahead();
	m_file = std::vector<uint8_t>();
	m_data = data;
	m_size = size;
	return parse(error);
}

// The video track's samples and parameter sets, from the moov box: only the top level's box
// headers and the moov box are read
bool spike2_clip::parse(std::string &error)
{
	m_samples.clear();
	m_parameter_sets.clear();
	const std::vector<box> top = children(m_data, m_size);
	const box *moov = find(top, fourcc("moov"));
	if (!moov) { error = "no moov box"; return false; }
	for (const box &trak : children(moov->data, moov->size)) {
		if (trak.type != fourcc("trak")) continue;
		const auto tk = children(trak.data, trak.size);
		const box *mdia = find(tk, fourcc("mdia"));
		if (!mdia) continue;
		const auto md = children(mdia->data, mdia->size);
		const box *hdlr = find(md, fourcc("hdlr")), *mdhd = find(md, fourcc("mdhd")), *minf = find(md, fourcc("minf"));
		if (!hdlr || hdlr->size < 12 || be32(hdlr->data + 8) != fourcc("vide") || !mdhd || !minf) continue;
		const bool v1 = mdhd->data[0] == 1;
		m_timescale = std::max<uint32_t>(1, be32(mdhd->data + (v1 ? 20 : 12)));
		const uint64_t duration = v1 ? be64(mdhd->data + 24) : be32(mdhd->data + 16);
		const auto mi = children(minf->data, minf->size);
		const box *stbl = find(mi, fourcc("stbl"));
		if (!stbl) continue;
		const auto st = children(stbl->data, stbl->size);
		const box *stsd = find(st, fourcc("stsd")), *stts = find(st, fourcc("stts")), *stsz = find(st, fourcc("stsz"));
		const box *stsc = find(st, fourcc("stsc")), *stco = find(st, fourcc("stco")), *co64 = find(st, fourcc("co64"));
		const box *ctts = find(st, fourcc("ctts")), *stss = find(st, fourcc("stss"));
		if (!stsd || !stts || !stsz || !stsc || (!stco && !co64)) { error = "incomplete sample table"; return false; }
		// the sample description: avc1, its size and its avcC
		const auto entries = children(stsd->data + 8, stsd->size - 8);
		if (entries.empty() || entries[0].type != fourcc("avc1") || entries[0].size < 78) { error = "the video is not H.264 (avc1)"; return false; }
		const uint8_t *e = entries[0].data;
		m_width = be16(e + 24);
		m_height = be16(e + 26);
		const auto inner = children(e + 78, entries[0].size - 78);
		const box *avcc = find(inner, fourcc("avcC"));
		if (!avcc || avcc->size < 7) { error = "no avcC"; return false; }
		const uint8_t *c = avcc->data;
		m_low_delay = c[1] == 66; // Baseline
		m_nal_length = (c[4] & 3) + 1;
		uint64_t p = 6;
		auto add_sets = [&](uint32_t count) {
			for (uint32_t k = 0; k < count && p + 2 <= avcc->size; k++) {
				const uint16_t len = be16(c + p);
				p += 2;
				if (p + len > avcc->size) return;
				static const uint8_t start[4] = { 0, 0, 0, 1 };
				m_parameter_sets.insert(m_parameter_sets.end(), start, start + 4);
				m_parameter_sets.insert(m_parameter_sets.end(), c + p, c + p + len);
				p += len;
			}
		};
		add_sets(c[5] & 0x1f);
		if (p < avcc->size) { const uint32_t pps = c[p++]; add_sets(pps); }

		// sizes
		const uint32_t fixed = be32(stsz->data + 4), count = be32(stsz->data + 8);
		m_samples.assign(count, sample{});
		for (uint32_t i = 0; i < count; i++) m_samples[i].size = fixed ? fixed : be32(stsz->data + 12 + 4 * i);
		// decode times
		int64_t t = 0;
		uint32_t i = 0;
		for (uint32_t k = 0, n = be32(stts->data + 4); k < n; k++)
			for (uint32_t j = 0, cnt = be32(stts->data + 8 + 8 * k); j < cnt && i < count; j++, i++) {
				m_samples[i].dts = m_samples[i].pts = t;
				t += be32(stts->data + 12 + 8 * k);
			}
		// presentation offsets
		if (ctts) {
			i = 0;
			for (uint32_t k = 0, n = be32(ctts->data + 4); k < n; k++)
				for (uint32_t j = 0, cnt = be32(ctts->data + 8 + 8 * k); j < cnt && i < count; j++, i++)
					m_samples[i].pts = m_samples[i].dts + int32_t(be32(ctts->data + 12 + 8 * k));
		}
		// the edit list: where in the track's own time the clip starts. A clip with B pictures has its
		// first picture one to three pictures after 0 (each is shown after the ones it is decoded after)
		// and an edit list that starts the clip there, and qtdemux plays it from that: without it such a
		// clip started, and looped, that much late (Batman 66's 83 ms)
		if (const box *edts = find(tk, fourcc("edts"))) {
			const auto ed = children(edts->data, edts->size);
			const box *elst = find(ed, fourcc("elst"));
			const bool long_times = elst && elst->size >= 8 && elst->data[0] == 1;
			const uint64_t entry = long_times ? 20 : 12;
			int64_t start = 0;
			for (uint64_t k = 0, n = elst && elst->size >= 8 ? be32(elst->data + 4) : 0; k < n && 8 + (k + 1) * entry <= elst->size; k++) {
				const uint8_t *at = elst->data + 8 + k * entry;
				start = long_times ? int64_t(be64(at + 8)) : int32_t(be32(at + 4));
				if (start >= 0) break; // -1: an empty edit
			}
			int64_t first = INT64_MAX;
			for (const auto &s : m_samples) first = std::min(first, s.pts);
			start = std::min(start, first); // no picture is cut
			if (start > 0) for (auto &s : m_samples) s.pts -= start;
		}
		// key frames (no stss: every sample is one)
		for (auto &s : m_samples) s.key = stss == nullptr;
		if (stss)
			for (uint32_t k = 0, n = be32(stss->data + 4); k < n; k++) {
				const uint32_t idx = be32(stss->data + 8 + 4 * k);
				if (idx >= 1 && idx <= count) m_samples[idx - 1].key = true;
			}
		// offsets: chunks, and the samples each holds
		const uint32_t chunks = be32((stco ? stco : co64)->data + 4);
		auto chunk_offset = [&](uint32_t ch) { return stco ? uint64_t(be32(stco->data + 8 + 4 * ch)) : be64(co64->data + 8 + 8 * ch); };
		const uint32_t runs = be32(stsc->data + 4);
		i = 0;
		for (uint32_t r = 0; r < runs; r++) {
			const uint32_t first = be32(stsc->data + 8 + 12 * r), per = be32(stsc->data + 12 + 12 * r);
			const uint32_t last = r + 1 < runs ? be32(stsc->data + 8 + 12 * (r + 1)) : chunks + 1;
			for (uint32_t ch = first; ch < last && ch <= chunks; ch++) {
				uint64_t off = chunk_offset(ch - 1);
				for (uint32_t j = 0; j < per && i < count; j++, i++) { m_samples[i].offset = off; off += m_samples[i].size; }
			}
		}
		for (const auto &s : m_samples)
			if (s.offset + s.size > m_size) { error = "a sample lies outside the file"; return false; }
		m_duration_ns = duration * 1000000000ull / m_timescale;
		if (!m_width || !m_height || m_samples.empty()) { error = "an empty video track"; return false; }
		m_decoder.reset();
		m_no_decoder = false;
		m_decoder_fresh = true;
		m_next = 0;
		m_flushed = false;
		m_skip_before_ns = 0;
		m_ahead_to = 0;
		return true;
	}
	error = "no video track";
	return false;
}

void spike2_clip::ahead(uint64_t offset)
{
	if (!m_file.empty() || offset + READ_AHEAD / 2 < m_ahead_to) return;
	const uint64_t from = std::max(offset, m_ahead_to), to = std::min<uint64_t>(m_size, offset + READ_AHEAD);
	if (to > from) spike2_set::read_ahead(m_data + from, size_t(to - from));
	m_ahead_to = to;
}

void spike2_clip::seek(uint64_t ns)
{
	if (m_ahead_state) {
		ahead_state &a = *m_ahead_state;
		{
			std::lock_guard<std::mutex> lock(a.mutex);
			for (auto &p : a.pictures) a.spare.push_back(std::move(p.i420));
			a.pictures.clear();
			a.seek_ns = ns;
			a.seek_pending = true;
		}
		a.wake.notify_all();
		return;
	}
	seek_sync(ns);
}

void spike2_clip::seek_sync(uint64_t ns)
{
	size_t key = 0;
	for (size_t i = 0; i < m_samples.size(); i++)
		if (m_samples[i].key && frame_pts_ns(i) <= ns) key = i;
	if (m_decoder && !m_decoder_fresh) m_decoder->reset();
	m_decoder_fresh = true;
	m_next = key;
	m_flushed = false;
	m_skip_before_ns = ns;
	m_ahead_to = 0;
}

// Feeds one sample to the decoder, as Annex B, with the parameter sets before a key frame. The
// picture it holds comes out tagged with its time (now, or later when it is a picture shown after
// the B pictures that follow it)
void spike2_clip::feed(size_t index)
{
	const sample &s = m_samples[index];
	ahead(s.offset);
	m_annexb.clear();
	if (s.key) m_annexb = m_parameter_sets;
	const uint8_t *p = m_data + s.offset;
	for (uint32_t at = 0; at + m_nal_length <= s.size; ) {
		uint32_t len = 0;
		for (uint32_t k = 0; k < m_nal_length; k++) len = (len << 8) | p[at + k];
		at += m_nal_length;
		if (at + len > s.size) break;
		static const uint8_t start[4] = { 0, 0, 0, 1 };
		m_annexb.insert(m_annexb.end(), start, start + 4);
		m_annexb.insert(m_annexb.end(), p + at, p + at + len);
		at += len;
	}
	m_decoder_fresh = false;
	m_decoder->send(m_annexb.data(), m_annexb.size(), int64_t(frame_pts_ns(index))); // refused: a bad picture, skipped
}

void spike2_clip::take(const spike2_h264::picture &picture, uint8_t *out)
{
	const size_t bytes = picture_bytes();
	if (picture.width == m_width && picture.height == m_height && picture.i420.size() == bytes) {
		std::memcpy(out, picture.i420.data(), bytes);
	} else {
		// another size than the track says: what of it fits, from the top left
		const uint32_t cw = m_width / 2, ch = m_height / 2, pcw = (picture.width + 1) / 2, pch = (picture.height + 1) / 2;
		const uint8_t *py = picture.i420.data(), *pu = py + size_t(picture.width) * picture.height, *pv = pu + size_t(pcw) * pch;
		uint8_t *y = out, *u = out + size_t(m_width) * m_height, *v = u + size_t(cw) * ch;
		const uint32_t w = std::min(m_width, picture.width), h = std::min(m_height, picture.height);
		for (uint32_t r = 0; r < h; r++) std::memcpy(y + size_t(r) * m_width, py + size_t(r) * picture.width, w);
		const uint32_t wc = std::min(cw, pcw), hc = std::min(ch, pch);
		for (uint32_t r = 0; r < hc; r++) {
			std::memcpy(u + size_t(r) * cw, pu + size_t(r) * pcw, wc);
			std::memcpy(v + size_t(r) * cw, pv + size_t(r) * pcw, wc);
		}
	}
}

// After the last sample the decoder is told the stream ended: a Main or High-profile clip's decoder
// holds pictures back to put them in presentation order (B pictures) and gives them up only then -
// without it a clip lost its last pictures, and Batman 66's one-picture stills showed nothing at all
// (its clips are High profile with CABAC, as are some of Godzilla's, Jurassic Park's and Deadpool's,
// Main or High; Constrained Baseline ones, most clips, are decoded with low delay and hold nothing
// back)
bool spike2_clip::decode_next(uint8_t *out, uint64_t &pts_ns)
{
	if (const char *e = std::getenv("VPMU_VIDEO_AHEAD")) {
		const int depth = std::atoi(e);
		if (depth > 0) start_ahead(size_t(depth));
	}
	return next(out, pts_ns, true) == result::picture;
}

bool spike2_clip::start_ahead(size_t depth, bool trace)
{
	if (m_ahead_state) {
		auto &a = *m_ahead_state;
		{ std::lock_guard<std::mutex> lock(a.mutex); a.paused = false; }
		a.wake.notify_one();
		return true;
	}
	// A decoder created on this thread stays here for the life of the clip.
	if (!depth || m_decoder || m_no_decoder) return false;
	m_ahead_state = std::make_unique<ahead_state>();
	m_ahead_state->depth = std::min<size_t>(depth, 8);
	m_ahead_state->trace = trace;
	try {
		m_ahead_state->worker = std::thread([this] { ahead_main(); });
	} catch (const std::system_error &) {
		m_ahead_state.reset();
		return false;
	}
	return true;
}

void spike2_clip::pause_ahead()
{
	if (!m_ahead_state) return;
	std::lock_guard<std::mutex> lock(m_ahead_state->mutex);
	m_ahead_state->paused = true;
}

spike2_clip::result spike2_clip::poll_next(uint8_t *out, uint64_t &pts_ns, decode_stats *stats)
{
	return next(out, pts_ns, false, stats);
}

spike2_clip::result spike2_clip::next(uint8_t *out, uint64_t &pts_ns, bool wait, decode_stats *stats)
{
	if (!m_ahead_state) {
		if (!decode_picture(pts_ns)) return result::end;
		take(m_picture, out);
		return result::picture;
	}
	ahead_state &a = *m_ahead_state;
	std::unique_lock<std::mutex> lock(a.mutex);
	auto ready = [&a] { return !a.seek_pending && (a.ended || !a.pictures.empty()); };
	if (wait) {
		if (a.paused) { a.paused = false; a.wake.notify_one(); }
		a.wake.wait(lock, ready);
	} else if (!ready()) return result::pending;
	if (a.pictures.empty()) return result::end;
	ahead_state::ready r = std::move(a.pictures.front());
	if (stats && a.trace) {
		stats->work_us = std::chrono::duration_cast<std::chrono::microseconds>(r.done - r.begin).count();
		stats->queued_us = std::chrono::duration_cast<std::chrono::microseconds>(ahead_state::clock::now() - r.done).count();
	}
	a.pictures.pop_front();
	lock.unlock();
	std::memcpy(out, r.i420.data(), picture_bytes());
	pts_ns = r.pts_ns;
	lock.lock();
	a.spare.push_back(std::move(r.i420));
	lock.unlock();
	a.wake.notify_all();
	return result::picture;
}

bool spike2_clip::decode_picture(uint64_t &pts_ns)
{
	if (!m_decoder && !m_no_decoder) {
		m_decoder = spike2_h264::create(m_low_delay);
		m_no_decoder = !m_decoder;
		m_decoder_fresh = true;
	}
	if (!m_decoder) return false; // no pictures: the clip plays on its clock without them
	// a decoder that takes samples and gives nothing (pictures it cannot decode) does not stop the
	// machine for the whole clip: after this many in a row the clip ends
	constexpr int MAX_FED_WITHOUT_PICTURE = 96;
	int fed = 0;
	for (;;) {
		while (m_decoder->receive(m_picture)) {
			fed = 0;
			// Frames before the seek target need no copy into the presentation buffer.
			pts_ns = m_picture.tag >= 0 ? uint64_t(m_picture.tag) : frame_pts_ns(m_next ? m_next - 1 : 0);
			if (pts_ns + 1000000 >= m_skip_before_ns) return true; // within a ms of the seek target
		}
		if (m_next < m_samples.size()) {
			if (++fed > MAX_FED_WITHOUT_PICTURE) return false;
			feed(m_next++);
			continue;
		}
		if (m_flushed) return false;
		m_decoder->flush();
		m_flushed = true;
	}
}
