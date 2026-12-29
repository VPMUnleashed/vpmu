// license:BSD-3-Clause

// VPMU's ELF host - the pictures a game keeps loaded. A cabinet's program loads its animations' frames at start and
// keeps them as textures, in the graphics card's memory; here SDL's software renderer has them in ours. Pinball
// Brothers' Predator keeps some 1,300 frames of 1920x1080: 7.5 GB, though a few are on the screen at a time and most
// of each is one clear colour. So a texture from a picture file (IMG_LoadTexture) is kept packed, runs of one pixel as
// one, exactly; it is unpacked, at the same address, when the game draws it, and the ones drawn longest ago give their
// memory back when more than a set amount is unpacked.
// How the texture's pixels are found: the memory the C library's malloc gives while SDL makes the texture, in blocks
// of pages of their own (watch_big_blocks); the one still held when it is made is the texture's. SDL's own structures
// are not looked into. A texture whose block is not found so, or whose pixels do not pack well, stays as it is; one the
// game writes to afterwards is unpacked for good.
// The block's first page stays: SDL keeps a note of its own just before the pixels (where its aligned block really
// starts) and reads it when the texture goes, packed or not. A read of a packed picture nobody told us of brings the
// picture back (picture_fault).
// The memory is given back only just after the renderer's present, when nothing it was asked to draw is still queued.
// VPMU_ELF_PICTURES_MB: how much stays unpacked, 256 unless set; 0 = the pictures are left alone.
// VPMU_ELF_SDL_LOG=2 logs the store's state every 10 s, and checks every picture it packs.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <emmintrin.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace elf_host {

namespace {

struct picture {
	void *texture = nullptr, *renderer = nullptr;
	uint8_t *at = nullptr;           // the block, on a page of its own
	size_t size = 0;
	std::unique_ptr<uint32_t[]> packed;
	size_t words = 0;                // of packed
	bool in = false;                 // unpacked
	uint64_t used = 0;               // the present it was last drawn before
};

std::mutex g_mu;
std::unordered_map<void *, std::unique_ptr<picture>> g_by_texture;
std::unordered_map<void *, picture *> g_by_block;
size_t g_in = 0, g_packed = 0;       // bytes
uint64_t g_now = 1;
std::atomic<bool> g_any { false };
struct { uint64_t unpacked = 0, unpack_us = 0, worst_us = 0, dropped = 0, at_ns = 0; } g_stat;

size_t limit()
{
	static const size_t n = [] { const char *e = getenv("VPMU_ELF_PICTURES_MB"); return size_t(e && *e ? atoi(e) : 256) << 20; }();
	return n;
}
bool checking()
{
	static const bool on = getenv("VPMU_ELF_SDL_LOG") && atoi(getenv("VPMU_ELF_SDL_LOG")) == 2;
	return on;
}

// words of 4 bytes: a count with the top bit set and one word = a run of it; a count without = that many words
constexpr uint32_t k_run = 0x80000000u;
constexpr size_t k_least = 4;   // the shortest run kept as one
constexpr size_t k_stays = 4096; // the block's first page

size_t run_at(const uint32_t *p, size_t i, size_t n)
{
	const uint32_t v = p[i];
	const __m128i vv = _mm_set1_epi32(int(v));
	size_t j = i + 1;
	while (j + 4 <= n && _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(p + j)), vv)) == 0xFFFF) j += 4;
	while (j < n && p[j] == v) j++;
	return j - i;
}
void pack(const uint32_t *p, size_t n, std::vector<uint32_t> &out)
{
	out.clear();
	size_t from = 0;
	auto words = [&](size_t to) {
		if (to == from) return;
		out.push_back(uint32_t(to - from));
		out.insert(out.end(), p + from, p + to);
	};
	for (size_t i = 0; i < n;) {
		const size_t run = run_at(p, i, n);
		if (run >= k_least) {
			words(i);
			out.push_back(k_run | uint32_t(run));
			out.push_back(p[i]);
			from = i + run;
		}
		i += run;
	}
	words(n);
}
// into memory that is all zero, or holds these words already
void unpack(const uint32_t *in, size_t words, uint32_t *p)
{
	for (const uint32_t *end = in + words; in < end;) {
		const uint32_t c = *in++;
		const size_t n = c & ~k_run;
		if (c & k_run) {
			if (*in) __stosd(reinterpret_cast<unsigned long *>(p), *in, n);
			in++;
		} else {
			memcpy(p, in, n * 4);
			in += n;
		}
		p += n;
	}
}

void bring_in(picture &p)
{
	const uint64_t t = now_ns_monotonic();
	if (!VirtualAlloc(p.at + k_stays, p.size - k_stays, MEM_COMMIT, PAGE_READWRITE)) fatal("[elf] no memory for a picture (%zu bytes)", p.size);
	unpack(p.packed.get(), p.words, reinterpret_cast<uint32_t *>(p.at));
	p.in = true;
	g_in += p.size;
	const uint64_t us = (now_ns_monotonic() - t) / 1000;
	g_stat.unpacked++;
	g_stat.unpack_us += us;
	g_stat.worst_us = std::max(g_stat.worst_us, us);
}
void put_away(picture &p)
{
	VirtualFree(p.at + k_stays, p.size - k_stays, MEM_DECOMMIT);
	p.in = false;
	g_in -= p.size;
}
void forget(picture &p)   // under g_mu
{
	if (p.in) g_in -= p.size;
	g_packed -= p.words * 4;
	g_by_block.erase(p.at);
	g_by_texture.erase(p.texture);
}

// a block of pages was freed by the image's code: its texture is gone
void block_freed(void *at)
{
	if (!g_any) return;
	std::lock_guard<std::mutex> l(g_mu);
	const auto it = g_by_block.find(at);
	if (it != g_by_block.end()) forget(*it->second);
}

} // namespace

void *picture_from_file(void *sdl_create, void *query, void *renderer, const char *path)
{
	auto load = [&] { return reinterpret_cast<void *>(call(sdl_create, { uint64_t(renderer), uint64_t(path) })); };
	if (!limit()) return load();
	big_block_freed(block_freed);
	std::vector<big_block> blocks;
	watch_big_blocks(&blocks);
	void *t = load();
	watch_big_blocks(nullptr);
	if (!t) return t;
	uint32_t format = 0;
	int w = 0, h = 0;
	call(query, { uint64_t(t), uint64_t(&format), 0, uint64_t(&w), uint64_t(&h) });
	// the format's bytes per pixel (SDL_BYTESPERPIXEL; not the four-letter ones)
	const size_t want = (format >> 28) == 1 && (format & 0xFF) == 4 ? size_t(w) * h * 4 : 0;
	if (!want || blocks.size() != 1 || blocks[0].size < want || blocks[0].size > want + 4096 || blocks[0].size % 4) return t;
	auto p = std::make_unique<picture>();
	p->texture = t;
	p->renderer = renderer;
	p->at = static_cast<uint8_t *>(blocks[0].at);
	p->size = blocks[0].size;
	thread_local std::vector<uint32_t> packed;
	pack(reinterpret_cast<const uint32_t *>(p->at), p->size / 4, packed);
	if (packed.size() * 4 > p->size / 4 * 3) return t;   // little to win
	if (checking()) {
		std::vector<uint32_t> back(p->size / 4);
		unpack(packed.data(), packed.size(), back.data());
		if (memcmp(back.data(), p->at, p->size)) { log("[elf] %s does not unpack to itself: left alone", path); return t; }
	}
	p->words = packed.size();
	p->packed.reset(new uint32_t[p->words]);
	memcpy(p->packed.get(), packed.data(), p->words * 4);
	std::lock_guard<std::mutex> l(g_mu);
	g_any = true;
	g_packed += p->words * 4;
	g_in += p->size;
	put_away(*p);
	g_by_block[p->at] = p.get();
	g_by_texture[t] = std::move(p);
	return t;
}

void picture_drawn(void *texture)
{
	if (!g_any || !texture) return;
	std::lock_guard<std::mutex> l(g_mu);
	const auto it = g_by_texture.find(texture);
	if (it == g_by_texture.end()) return;
	if (!it->second->in) bring_in(*it->second);
	it->second->used = g_now;
}

bool picture_fault(const void *at)
{
	if (!g_any) return false;
	std::lock_guard<std::mutex> l(g_mu);
	for (auto &[t, p] : g_by_texture) {
		const uint8_t *a = static_cast<const uint8_t *>(at);
		if (a < p->at || a >= p->at + p->size) continue;
		if (!p->in) {
			static bool told = false;
			if (!told) { told = true; log("[elf] a picture was read while packed, without a draw: brought back (said once)"); }
			bring_in(*p);
		}
		p->used = g_now;
		return true;
	}
	return false;
}

void picture_written(void *texture)
{
	if (!g_any || !texture) return;
	std::lock_guard<std::mutex> l(g_mu);
	const auto it = g_by_texture.find(texture);
	if (it == g_by_texture.end()) return;
	if (!it->second->in) bring_in(*it->second);
	forget(*it->second);
}

void pictures_after_present(void *renderer)
{
	if (!g_any) return;
	std::lock_guard<std::mutex> l(g_mu);
	g_now++;
	if (g_in > limit()) {
		std::vector<picture *> in;
		for (auto &[t, p] : g_by_texture) if (p->in && p->renderer == renderer) in.push_back(p.get());
		std::sort(in.begin(), in.end(), [](picture *a, picture *b) { return a->used < b->used; });
		// a little further than the limit, not one at a time
		for (picture *p : in) {
			if (g_in <= limit() - limit() / 8) break;
			put_away(*p);
			g_stat.dropped++;
		}
	}
	if (!checking()) return;
	const uint64_t now = now_ns_monotonic();
	if (now - g_stat.at_ns < 10000000000ull) return;
	log("[elf] pictures: %zu, packed %zu MB, unpacked %zu MB; since the last line %llu unpacked in %llu ms (worst %.1f ms), %llu put away",
		g_by_texture.size(), g_packed >> 20, g_in >> 20, (unsigned long long)g_stat.unpacked, (unsigned long long)g_stat.unpack_us / 1000,
		double(g_stat.worst_us) / 1000, (unsigned long long)g_stat.dropped);
	g_stat = {};
	g_stat.at_ns = now;
}

} // namespace elf_host
