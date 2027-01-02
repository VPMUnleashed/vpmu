// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the LCD's video clips. See spike2_video.h

#include "spike2_video.h"
#include "spike2_set.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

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

struct spike2_clip::ahead_thread
{
	struct picture { std::vector<uint8_t> i420; uint64_t pts_ns = 0; };

	std::thread thread;
	std::atomic<bool> ended{ false };       // it has let go of the decoder and is about to return
	std::mutex lock;                        // for the rest
	std::condition_variable work, ready;    // something to do, for the thread; a picture or the end, for the machine
	std::deque<picture> pictures;           // decoded and not asked for yet, in presentation order
	std::vector<std::vector<uint8_t>> spare; // their buffers, for the next ones
	size_t most = 0;                        // pictures to decode ahead
	bool go = false;                        // the clip plays
	bool at_end = false;                    // no more pictures
	bool seek = false;                      // go on at seek_ns
	uint64_t seek_ns = 0;
	bool end = false;                       // the game is done with the clip
};

spike2_clip::spike2_clip() = default;

spike2_clip::~spike2_clip()
{
	if (!m_ahead) return;
	if (spike2_h264::process_ending()) {
		// the thread is gone, and may have held the lock: what it used is left to the system
		m_ahead->thread.detach();
		(void)m_ahead.release();
		return;
	}
	end_ahead();
	m_ahead->thread.join();
}

void spike2_clip::start_ahead()
{
	if (m_ahead) {
		{
			const std::lock_guard<std::mutex> lock(m_ahead->lock);
			if (m_ahead->go) return;
			m_ahead->go = true;
		}
		m_ahead->work.notify_one();
		return;
	}
	if (!m_pictures_ahead || m_decoder || m_no_decoder) return; // no thread, or the pictures are decoded on this one already
	m_ahead = std::make_unique<ahead_thread>();
	m_ahead->most = m_pictures_ahead;
	m_ahead->go = true;
	try {
		m_ahead->thread = std::thread(&spike2_clip::decode_ahead, this);
	} catch (const std::system_error &) { // the system gives no thread: without one
		m_ahead.reset();
		m_pictures_ahead = 0;
	}
}

void spike2_clip::end_ahead()
{
	if (!m_ahead) return;
	{
		const std::lock_guard<std::mutex> lock(m_ahead->lock);
		m_ahead->end = true;
	}
	m_ahead->work.notify_one();
}

bool spike2_clip::has_ended() const
{
	return !m_ahead || m_ahead->ended.load(std::memory_order_acquire);
}

// The thread that decodes ahead
void spike2_clip::decode_ahead()
{
	ahead_thread &a = *m_ahead;
	{
		const spike2_h264::on_thread system;
		std::unique_lock<std::mutex> lock(a.lock);
		while (!a.end) {
			if (!a.go || (!a.seek && (a.at_end || a.pictures.size() >= a.most))) { a.work.wait(lock); continue; }
			if (a.seek) {
				const uint64_t ns = a.seek_ns;
				a.seek = false;
				lock.unlock();
				seek_to(ns);
				lock.lock();
				continue; // another seek may have come
			}
			ahead_thread::picture p;
			if (!a.spare.empty()) { p.i420 = std::move(a.spare.back()); a.spare.pop_back(); }
			lock.unlock();
			bool ok = false;
			try {
				ok = decode_picture(p.pts_ns);
				if (ok && m_picture.width == m_width && m_picture.height == m_height && m_picture.i420.size() == picture_bytes())
					p.i420.swap(m_picture.i420); // the decoder's next picture goes into the spare one
				else if (ok) {
					p.i420.resize(picture_bytes());
					take(m_picture, p.i420.data());
				}
			} catch (const std::exception &) { // no memory: the clip ends here
				ok = false;
			}
			lock.lock();
			if (a.seek) { a.spare.push_back(std::move(p.i420)); continue; } // a picture from before the seek
			if (ok) a.pictures.push_back(std::move(p));
			else a.at_end = true;
			a.ready.notify_one();
		}
		lock.unlock();
		m_decoder.reset();
	}
	a.ended.store(true, std::memory_order_release);
}

uint64_t spike2_clip::frame_pts_ns(size_t i) const
{
	return i < m_samples.size() ? uint64_t(std::max<int64_t>(m_samples[i].pts, 0)) * 1000000000ull / m_timescale : m_duration_ns;
}

bool spike2_clip::open(std::vector<uint8_t> file, std::string &error)
{
	m_file = std::move(file);
	m_data = m_file.data();
	m_size = m_file.size();
	return parse(error);
}

bool spike2_clip::open(const uint8_t *data, size_t size, std::string &error)
{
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
		m_profile = c[1];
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
	if (!m_ahead) { seek_to(ns); return; }
	const std::lock_guard<std::mutex> lock(m_ahead->lock);
	for (auto &p : m_ahead->pictures) m_ahead->spare.push_back(std::move(p.i420));
	m_ahead->pictures.clear();
	m_ahead->at_end = m_ahead->go = false;
	m_ahead->seek = true;
	m_ahead->seek_ns = ns;
}

void spike2_clip::seek_to(uint64_t ns)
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

void spike2_clip::take(const spike2_h264::picture &picture, uint8_t *out) const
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

bool spike2_clip::decode_next(uint8_t *out, uint64_t &pts_ns)
{
	start_ahead();
	if (!m_ahead) {
		if (!decode_picture(pts_ns)) return false;
		take(m_picture, out);
		return true;
	}
	ahead_thread &a = *m_ahead;
	ahead_thread::picture p;
	{
		std::unique_lock<std::mutex> lock(a.lock);
		a.ready.wait(lock, [&a] { return !a.seek && (a.at_end || !a.pictures.empty()); });
		if (a.pictures.empty()) return false;
		p = std::move(a.pictures.front());
		a.pictures.pop_front();
	}
	a.work.notify_one();
	std::memcpy(out, p.i420.data(), picture_bytes());
	pts_ns = p.pts_ns;
	const std::lock_guard<std::mutex> lock(a.lock);
	a.spare.push_back(std::move(p.i420));
	return true;
}

// The next picture in presentation order, into m_picture; false at the end.
// After the last sample the decoder is told the stream ended: a Main or High-profile clip's decoder
// holds pictures back to put them in presentation order (B pictures) and gives them up only then -
// without it a clip lost its last pictures, and Batman 66's one-picture stills showed nothing at all
// (its clips are High profile with CABAC, as are some of Godzilla's, Jurassic Park's and Deadpool's,
// Main or High; Constrained Baseline ones, most clips, are decoded with low delay and hold nothing
// back)
bool spike2_clip::decode_picture(uint64_t &pts_ns)
{
	if (!m_decoder && !m_no_decoder) {
		m_decoder = spike2_h264::create(m_profile == 66);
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
			// the tag is the picture's time; a decoder that lost it: the sample fed last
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
