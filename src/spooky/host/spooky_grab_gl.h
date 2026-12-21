// spooky_grab_gl -- the frame the game is about to show, read at its buffer swap into the shared block
// (../spooky_frames.h). Called on the game's render thread, with its OpenGL context current, just before the
// real swap: it reads the window's back buffer into one of two pixel buffers and copies out the one read at
// the swap before, so the game never waits for its own read (the picture is one frame late, ~17 ms). The
// game's GL state is left as it was. Plain OpenGL 3.2 core, so the same code serves every system: the caller
// hands in its own way to find GL functions (wglGetProcAddress, glXGetProcAddress, ...).
#pragma once

#include "../spooky_frames.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace spooky_grab {

#ifdef _WIN32
#define SPOOKY_GLAPI __stdcall
#else
#define SPOOKY_GLAPI
#endif

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLbitfield = unsigned int;
using GLsizeiptr = ptrdiff_t;
using GLintptr = ptrdiff_t;
using GLuint64 = uint64_t;
using GLsync = struct GLsync_ *;

enum : GLenum {
	GL_BACK = 0x0405,
	GL_READ_BUFFER = 0x0C02,
	GL_PACK_ROW_LENGTH = 0x0D02,
	GL_PACK_SKIP_ROWS = 0x0D03,
	GL_PACK_SKIP_PIXELS = 0x0D04,
	GL_PACK_ALIGNMENT = 0x0D05,
	GL_BGRA = 0x80E1,
	GL_UNSIGNED_INT_8_8_8_8_REV = 0x8367,
	GL_STREAM_READ = 0x88E1,
	GL_PIXEL_PACK_BUFFER = 0x88EB,
	GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED,
	GL_READ_FRAMEBUFFER = 0x8CA8,
	GL_READ_FRAMEBUFFER_BINDING = 0x8CAA,
	GL_SYNC_GPU_COMMANDS_COMPLETE = 0x9117,
	GL_ALREADY_SIGNALED = 0x911A,
	GL_CONDITION_SATISFIED = 0x911C,
};
constexpr GLbitfield GL_MAP_READ_BIT = 0x0001;
constexpr GLbitfield GL_SYNC_FLUSH_COMMANDS_BIT = 0x0001;

class Grabber {
public:
	using Loader = void *(*)(const char *name);

	// the GL functions, found with the context current. false: one is missing (the reason in missing())
	bool init(Loader load) {
		bool ok = true;
		auto get = [&](auto &fn, const char *name) {
			fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(load(name));
			if (!fn && ok) { ok = false; m_missing = name; }
		};
		get(GetIntegerv, "glGetIntegerv");
		get(ReadBuffer, "glReadBuffer");
		get(ReadPixels, "glReadPixels");
		get(PixelStorei, "glPixelStorei");
		get(GetError, "glGetError");
		get(BindFramebuffer, "glBindFramebuffer");
		get(GenBuffers, "glGenBuffers");
		get(DeleteBuffers, "glDeleteBuffers");
		get(BindBuffer, "glBindBuffer");
		get(BufferData, "glBufferData");
		get(MapBufferRange, "glMapBufferRange");
		get(UnmapBuffer, "glUnmapBuffer");
		get(FenceSync, "glFenceSync");
		get(ClientWaitSync, "glClientWaitSync");
		get(DeleteSync, "glDeleteSync");
		return ok;
	}
	const char *missing() const { return m_missing; }
	uint32_t errors() const { return m_errors; }

	// the back buffer of the current context's window, width x height, into the block
	void grab(int width, int height, spooky_frames::Header *block) {
		if (width <= 0 || height <= 0) return;
		const bool first = m_w == 0;
		GLint read_fbo = 0, pack_buf = 0, read_buf = 0, align = 4, row = 0, skip_rows = 0, skip_px = 0;
		GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
		GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buf);
		GetIntegerv(GL_PACK_ALIGNMENT, &align);
		GetIntegerv(GL_PACK_ROW_LENGTH, &row);
		GetIntegerv(GL_PACK_SKIP_ROWS, &skip_rows);
		GetIntegerv(GL_PACK_SKIP_PIXELS, &skip_px);
		BindFramebuffer(GL_READ_FRAMEBUFFER, 0);
		GetIntegerv(GL_READ_BUFFER, &read_buf);
		ReadBuffer(GL_BACK);
		PixelStorei(GL_PACK_ALIGNMENT, 4);
		PixelStorei(GL_PACK_ROW_LENGTH, 0);
		PixelStorei(GL_PACK_SKIP_ROWS, 0);
		PixelStorei(GL_PACK_SKIP_PIXELS, 0);

		if (width != m_w || height != m_h) resize(width, height);
		// this swap's frame into one buffer...
		const int k = m_next, o = 1 - m_next;
		BindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[k]);
		ReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
		if (m_fence[k]) DeleteSync(m_fence[k]);
		m_fence[k] = FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
		// ...and the last swap's out of the other, read by now (a frame's time ago)
		if (m_fence[o]) {
			const GLenum r = ClientWaitSync(m_fence[o], GL_SYNC_FLUSH_COMMANDS_BIT, 4000000);   // 4 ms at most
			DeleteSync(m_fence[o]);
			m_fence[o] = nullptr;
			if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED) {
				BindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[o]);
				const size_t bytes = size_t(width) * size_t(height) * 4;
				if (const void *p = MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), GL_MAP_READ_BIT)) {
					spooky_frames::Writer w(block);
					if (uint8_t *dst = w.begin(uint32_t(width), uint32_t(height), uint32_t(width) * 4, spooky_frames::kBottomUp)) {
						memcpy(dst, p, bytes);
						w.commit();
					}
					UnmapBuffer(GL_PIXEL_PACK_BUFFER);
				}
			}
		}
		m_next = o;

		BindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(pack_buf));
		ReadBuffer(GLenum(read_buf));
		BindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read_fbo));
		PixelStorei(GL_PACK_ALIGNMENT, align);
		PixelStorei(GL_PACK_ROW_LENGTH, row);
		PixelStorei(GL_PACK_SKIP_ROWS, skip_rows);
		PixelStorei(GL_PACK_SKIP_PIXELS, skip_px);
		// errors only in the first frames, so the game's own are not taken from it later
		if (first || m_checks < 3) {
			m_checks++;
			while (GetError() != 0) m_errors++;
		}
	}

private:
	void resize(int width, int height) {
		for (int i = 0; i < 2; i++) {
			if (m_fence[i]) DeleteSync(m_fence[i]);
			m_fence[i] = nullptr;
		}
		if (m_pbo[0]) DeleteBuffers(2, m_pbo);
		GenBuffers(2, m_pbo);
		for (int i = 0; i < 2; i++) {
			BindBuffer(GL_PIXEL_PACK_BUFFER, m_pbo[i]);
			BufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(size_t(width) * size_t(height) * 4), nullptr, GL_STREAM_READ);
		}
		m_w = width;
		m_h = height;
		m_next = 0;
	}

	void (SPOOKY_GLAPI *GetIntegerv)(GLenum, GLint *) = nullptr;
	void (SPOOKY_GLAPI *ReadBuffer)(GLenum) = nullptr;
	void (SPOOKY_GLAPI *ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = nullptr;
	void (SPOOKY_GLAPI *PixelStorei)(GLenum, GLint) = nullptr;
	GLenum (SPOOKY_GLAPI *GetError)() = nullptr;
	void (SPOOKY_GLAPI *BindFramebuffer)(GLenum, GLuint) = nullptr;
	void (SPOOKY_GLAPI *GenBuffers)(GLsizei, GLuint *) = nullptr;
	void (SPOOKY_GLAPI *DeleteBuffers)(GLsizei, const GLuint *) = nullptr;
	void (SPOOKY_GLAPI *BindBuffer)(GLenum, GLuint) = nullptr;
	void (SPOOKY_GLAPI *BufferData)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;
	void *(SPOOKY_GLAPI *MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield) = nullptr;
	unsigned char (SPOOKY_GLAPI *UnmapBuffer)(GLenum) = nullptr;
	GLsync (SPOOKY_GLAPI *FenceSync)(GLenum, GLbitfield) = nullptr;
	GLenum (SPOOKY_GLAPI *ClientWaitSync)(GLsync, GLbitfield, GLuint64) = nullptr;
	void (SPOOKY_GLAPI *DeleteSync)(GLsync) = nullptr;

	GLuint m_pbo[2] = { 0, 0 };
	GLsync m_fence[2] = { nullptr, nullptr };
	int m_w = 0, m_h = 0, m_next = 0, m_checks = 0;
	uint32_t m_errors = 0;
	const char *m_missing = nullptr;
};

} // namespace spooky_grab
