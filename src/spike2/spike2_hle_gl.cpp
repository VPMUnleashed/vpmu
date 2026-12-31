// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the LCD: the game's EGL and OpenGL ES, drawn by the host. See spike2_hle.h
//
// The board's GPU is a Vivante GC2000 behind EGL on the framebuffer and OpenGL ES 2.0 (with a few
// ES 3.0 calls: vertex arrays, fences, draw buffers). The host draws with ANGLE - OpenGL ES on
// Direct3D 11 - loaded at run time from a directory the host names (display_config::gl_dir), so
// shaders, blending and render-to-texture behave as OpenGL ES says. Without it the null renderer in
// spike2_hle_libs.cpp stands in and nothing is drawn.
//
// The game's calls go to ANGLE as they are: object names are ANGLE's, handed to the game as they
// come; pointers into guest memory are host pointers into the guest's address space (one block of
// host memory), so client-side vertex arrays and indices work as they do on the board. EGL is the
// board's: one display, a window surface the size of the LCD - an off-screen surface here, read
// back when the host wants a frame. Every guest thread has its own EGL binding; the host has one
// thread, so a call from a thread bound to something else rebinds first.
//
// Vivante's direct textures (GL_VIV_direct_texture) give the game memory to write a texture's
// pixels into (glTexDirectVIV), or take memory it already has (glTexDirectVIVMap: a video picture
// from the decoder, in I420); glTexDirectInvalidateVIV says the pixels changed. Here the pixels are
// converted to RGBA and uploaded then. A direct texture the game renders into (an FBO's colour
// buffer) keeps what the GPU drew; a texture mapped onto its memory - from another context, as
// Star Wars draws its playfield LCD: the picture into a texture in the LCD's context, then that
// memory, mapped, on the playfield LCD's - is that texture: the contexts share their textures
// here, so a bind of the one binds the other.

#include "spike2_hle.h"
#include "spike2_s3tc.h"
#include "../wpc/core_rgb_cxx.h"

#include <algorithm>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <memory>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

using call = spike2_hle::call;

// ---------------------------------------------------------------- the host's EGL and GL ES

using EGLDisplay = void *;
using EGLConfig = void *;
using EGLSurface = void *;
using EGLContext = void *;
using EGLint = int32_t;
using EGLBoolean = uint32_t;
using GLenum = uint32_t;
using GLuint = uint32_t;
using GLint = int32_t;
using GLsizei = int32_t;
using GLfloat = float;
using GLboolean = uint8_t;
using GLbitfield = uint32_t;
using GLintptr = intptr_t;
using GLsizeiptr = intptr_t;
using GLsync = void *;
using GLuint64 = uint64_t;

#if defined(_WIN32) && !defined(_WIN64)
#define GLAPI __stdcall
#else
#define GLAPI
#endif

constexpr EGLint EGL_NONE = 0x3038, EGL_RED_SIZE = 0x3024, EGL_GREEN_SIZE = 0x3023, EGL_BLUE_SIZE = 0x3022, EGL_ALPHA_SIZE = 0x3021;
constexpr EGLint EGL_DEPTH_SIZE = 0x3025, EGL_STENCIL_SIZE = 0x3026, EGL_SURFACE_TYPE = 0x3033, EGL_PBUFFER_BIT = 0x0001;
constexpr EGLint EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES2_BIT = 0x0004, EGL_OPENGL_ES3_BIT = 0x0040;
constexpr EGLint EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056, EGL_CONTEXT_CLIENT_VERSION = 0x3098;
constexpr uint32_t EGL_OPENGL_ES_API = 0x30A0, EGL_SUCCESS = 0x3000, EGL_TRUE = 1;

constexpr GLenum GL_TEXTURE_2D = 0x0DE1, GL_RGBA = 0x1908, GL_RGB = 0x1907, GL_UNSIGNED_BYTE = 0x1401;
constexpr GLenum GL_ARRAY_BUFFER_BINDING = 0x8894, GL_ELEMENT_ARRAY_BUFFER_BINDING = 0x8895, GL_TEXTURE_BINDING_2D = 0x8069;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40, GL_FRAMEBUFFER_BINDING = 0x8CA6, GL_EXTENSIONS = 0x1F03;
constexpr GLenum GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82, GL_SHADER_SOURCE_LENGTH = 0x8B88;
constexpr GLenum GL_ETC1_RGB8_OES = 0x8D64, GL_COMPRESSED_RGB8_ETC2 = 0x9274, GL_BGRA_EXT = 0x80E1;
constexpr GLenum GL_UNSIGNED_SHORT_5_6_5 = 0x8363, GL_PIXEL_UNPACK_BUFFER_BINDING = 0x88EF;
constexpr GLenum GL_INVALID_OPERATION = 0x0502;
constexpr GLenum GL_PIXEL_PACK_BUFFER = 0x88EB, GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED, GL_STREAM_READ = 0x88E1, GL_MAP_READ_BIT = 0x0001;
// GL_VIV_direct_texture formats
constexpr GLenum GL_VIV_YV12 = 0x8FC0, GL_VIV_NV12 = 0x8FC1, GL_VIV_YUY2 = 0x8FC2, GL_VIV_UYVY = 0x8FC3, GL_VIV_NV21 = 0x8FC4, GL_VIV_I420 = 0x8FC5;

struct host_api
{
#ifdef _WIN32
	HMODULE egl_lib = nullptr, gles_lib = nullptr;
#else
	void *egl_lib = nullptr, *gles_lib = nullptr;
#endif
	// EGL
	EGLDisplay (GLAPI *eglGetDisplay)(void *) = nullptr;
	EGLBoolean (GLAPI *eglInitialize)(EGLDisplay, EGLint *, EGLint *) = nullptr;
	EGLBoolean (GLAPI *eglBindAPI)(uint32_t) = nullptr;
	EGLBoolean (GLAPI *eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = nullptr;
	EGLSurface (GLAPI *eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = nullptr;
	EGLContext (GLAPI *eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = nullptr;
	EGLBoolean (GLAPI *eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
	EGLBoolean (GLAPI *eglDestroyContext)(EGLDisplay, EGLContext) = nullptr;
	EGLBoolean (GLAPI *eglDestroySurface)(EGLDisplay, EGLSurface) = nullptr;
	EGLBoolean (GLAPI *eglTerminate)(EGLDisplay) = nullptr;
	EGLint (GLAPI *eglGetError)() = nullptr;
	void *(GLAPI *eglGetProcAddress)(const char *) = nullptr;
	// GL ES
	void (GLAPI *glActiveTexture)(GLenum) = nullptr;
	void (GLAPI *glAttachShader)(GLuint, GLuint) = nullptr;
	void (GLAPI *glBindAttribLocation)(GLuint, GLuint, const char *) = nullptr;
	void (GLAPI *glBindBuffer)(GLenum, GLuint) = nullptr;
	void (GLAPI *glBindFramebuffer)(GLenum, GLuint) = nullptr;
	void (GLAPI *glBindTexture)(GLenum, GLuint) = nullptr;
	void (GLAPI *glBindVertexArray)(GLuint) = nullptr;
	void (GLAPI *glBlendEquation)(GLenum) = nullptr;
	void (GLAPI *glBlendEquationSeparate)(GLenum, GLenum) = nullptr;
	void (GLAPI *glBlendFunc)(GLenum, GLenum) = nullptr;
	void (GLAPI *glBlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum) = nullptr;
	void (GLAPI *glBufferData)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;
	void (GLAPI *glBufferSubData)(GLenum, GLintptr, GLsizeiptr, const void *) = nullptr;
	GLenum (GLAPI *glCheckFramebufferStatus)(GLenum) = nullptr;
	void (GLAPI *glClear)(GLbitfield) = nullptr;
	void (GLAPI *glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
	GLenum (GLAPI *glClientWaitSync)(GLsync, GLbitfield, GLuint64) = nullptr;
	void (GLAPI *glCompileShader)(GLuint) = nullptr;
	void (GLAPI *glCompressedTexImage2D)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *) = nullptr;
	void (GLAPI *glCompressedTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *) = nullptr;
	GLuint (GLAPI *glCreateProgram)() = nullptr;
	GLuint (GLAPI *glCreateShader)(GLenum) = nullptr;
	void (GLAPI *glDeleteBuffers)(GLsizei, const GLuint *) = nullptr;
	void (GLAPI *glDeleteProgram)(GLuint) = nullptr;
	void (GLAPI *glDeleteShader)(GLuint) = nullptr;
	void (GLAPI *glDeleteSync)(GLsync) = nullptr;
	void (GLAPI *glDeleteTextures)(GLsizei, const GLuint *) = nullptr;
	void (GLAPI *glDeleteVertexArrays)(GLsizei, const GLuint *) = nullptr;
	void (GLAPI *glDetachShader)(GLuint, GLuint) = nullptr;
	void (GLAPI *glDisable)(GLenum) = nullptr;
	void (GLAPI *glDisableVertexAttribArray)(GLuint) = nullptr;
	void (GLAPI *glDrawArrays)(GLenum, GLint, GLsizei) = nullptr;
	void (GLAPI *glDrawBuffers)(GLsizei, const GLenum *) = nullptr;
	void (GLAPI *glDrawElements)(GLenum, GLsizei, GLenum, const void *) = nullptr;
	void (GLAPI *glDrawRangeElements)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *) = nullptr;
	void (GLAPI *glEnable)(GLenum) = nullptr;
	void (GLAPI *glEnableVertexAttribArray)(GLuint) = nullptr;
	GLsync (GLAPI *glFenceSync)(GLenum, GLbitfield) = nullptr;
	void (GLAPI *glFinish)() = nullptr;
	void (GLAPI *glFlush)() = nullptr;
	void (GLAPI *glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
	void (GLAPI *glGenBuffers)(GLsizei, GLuint *) = nullptr;
	void (GLAPI *glGenFramebuffers)(GLsizei, GLuint *) = nullptr;
	void (GLAPI *glGenTextures)(GLsizei, GLuint *) = nullptr;
	void (GLAPI *glGenVertexArrays)(GLsizei, GLuint *) = nullptr;
	GLint (GLAPI *glGetAttribLocation)(GLuint, const char *) = nullptr;
	void (GLAPI *glGetBooleanv)(GLenum, GLboolean *) = nullptr;
	GLenum (GLAPI *glGetError)() = nullptr;
	void (GLAPI *glGetIntegerv)(GLenum, GLint *) = nullptr;
	void (GLAPI *glGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, char *) = nullptr;
	void (GLAPI *glGetProgramiv)(GLuint, GLenum, GLint *) = nullptr;
	void (GLAPI *glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *) = nullptr;
	void (GLAPI *glGetShaderiv)(GLuint, GLenum, GLint *) = nullptr;
	void (GLAPI *glGetShaderSource)(GLuint, GLsizei, GLsizei *, char *) = nullptr;
	const uint8_t *(GLAPI *glGetString)(GLenum) = nullptr;
	GLint (GLAPI *glGetUniformLocation)(GLuint, const char *) = nullptr;
	GLboolean (GLAPI *glIsEnabled)(GLenum) = nullptr;
	void (GLAPI *glLineWidth)(GLfloat) = nullptr;
	void (GLAPI *glLinkProgram)(GLuint) = nullptr;
	void (GLAPI *glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = nullptr;
	void *(GLAPI *glMapBufferRange)(GLenum, intptr_t, intptr_t, uint32_t) = nullptr; // the frame's readback, when there
	uint8_t (GLAPI *glUnmapBuffer)(GLenum) = nullptr;
	void (GLAPI *glScissor)(GLint, GLint, GLsizei, GLsizei) = nullptr;
	void (GLAPI *glShaderSource)(GLuint, GLsizei, const char *const *, const GLint *) = nullptr;
	void (GLAPI *glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *) = nullptr;
	void (GLAPI *glTexParameteri)(GLenum, GLenum, GLint) = nullptr;
	void (GLAPI *glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *) = nullptr;
	void (GLAPI *glUniform1f)(GLint, GLfloat) = nullptr;
	void (GLAPI *glUniform1i)(GLint, GLint) = nullptr;
	void (GLAPI *glUniform2f)(GLint, GLfloat, GLfloat) = nullptr;
	void (GLAPI *glUniform3f)(GLint, GLfloat, GLfloat, GLfloat) = nullptr;
	void (GLAPI *glUniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
	void (GLAPI *glUniform4fv)(GLint, GLsizei, const GLfloat *) = nullptr;
	void (GLAPI *glUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat *) = nullptr;
	void (GLAPI *glUseProgram)(GLuint) = nullptr;
	void (GLAPI *glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *) = nullptr;
	void (GLAPI *glViewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
};

// What the game has of EGL: its surfaces and contexts, by the handles it was given
struct guest_surface
{
	EGLSurface host = nullptr;
	uint32_t width = 0, height = 0, display = 0;
	// its frames read back through pixel buffers in turn, each behind a fence, so a read does not
	// wait for the GPU (made in the context of the first read, pbo_context)
	static constexpr int PBOS = 4;
	GLuint pbo[PBOS] = {};
	GLsync fence[PBOS] = {};
	int pbo_next = 0;
	uint32_t pbo_context = 0;
};
struct binding { uint32_t draw = 0, read = 0, context = 0; bool operator==(const binding &o) const { return draw == o.draw && read == o.read && context == o.context; } };

// A direct texture: where the game keeps its pixels
struct direct_texture { uint32_t pixels = 0, width = 0, height = 0; GLenum format = 0; bool owned = false; uint32_t uploaded_w = 0, uploaded_h = 0; };

struct gl_state
{
	host_api api;
	EGLDisplay display = nullptr;
	EGLConfig config = nullptr;
	std::map<uint32_t, guest_surface> surfaces;      // guest handle -> host surface
	std::map<uint32_t, EGLContext> contexts;         // guest handle -> host context
	uint32_t next_surface = 0x3001, next_context = 0x4001;
	std::map<uint32_t, binding> bound;                // per guest thread
	binding host_bound;                               // what the host has current
	std::map<uint32_t, GLsync> syncs;                 // guest handle -> host fence
	uint32_t next_sync = 1;
	std::map<GLuint, direct_texture> direct;          // host texture -> its guest pixels
	std::map<GLuint, GLuint> alias;                   // a texture mapped onto another's memory -> that texture
	std::map<GLuint, bool> rendered;                  // direct textures an FBO draws into: not uploaded
	EGLContext share_root = nullptr;                  // every context shares its textures with the first
	std::map<uint32_t, uint32_t> strings;             // glGetString name -> guest string
	std::vector<uint8_t> rgba;                        // conversion scratch
	std::vector<uint8_t> frame;                       // read back
	bool etc1 = false;                                // the host takes ETC1 as it is
	bool read_bgra = false;                           // the host reads pixels back as b,g,r,a (GL_EXT_read_format_bgra)
	uint64_t next_swap_ns = 0, swaps = 0;
	std::map<std::string, bool> noted;                // things logged once
	std::map<uint32_t, GLuint> program;               // guest context -> its program in use (glUseProgram)
	std::set<uint32_t> draw_error;                    // contexts owed GL_INVALID_OPERATION for a draw not sent
};
std::unique_ptr<gl_state> S;
const spike2_hle *S_owner = nullptr;              // the HLE that registered S: S goes with it (spike2_hle_release_gl)

constexpr uint64_t FRAME_NS = 1000000000ull / 60; // the LCD's refresh

void note_once(call &c, const std::string &key, const std::string &line)
{
	if (S->noted[key]) return;
	S->noted[key] = true;
	c.hle().log(line);
}

// A guest pointer as a host pointer (guest memory is one host block), null for 0
inline void *gp(call &c, uint32_t addr) { return addr ? c.mem().host(addr, 0) : nullptr; }
template <typename T> inline T *gpt(call &c, uint32_t addr) { return static_cast<T *>(gp(c, addr)); }

// ---------------------------------------------------------------- loading ANGLE

template <typename F> bool load(host_api &a, F &fn, const char *name)
{
	void *p = nullptr;
#ifdef _WIN32
	p = reinterpret_cast<void *>(GetProcAddress(a.gles_lib, name));
	if (!p) p = reinterpret_cast<void *>(GetProcAddress(a.egl_lib, name));
#else
	p = dlsym(a.gles_lib, name);
	if (!p) p = dlsym(a.egl_lib, name);
#endif
	if (!p && a.eglGetProcAddress) p = a.eglGetProcAddress(name);
	fn = reinterpret_cast<F>(p);
	return p != nullptr;
}

bool open_host(host_api &a, const std::string &dir, std::string &error)
{
#ifdef _WIN32
	auto open = [&](const char *file) {
		const std::string path = dir + "\\" + file; // UTF-8: a folder may have any letters (a user's name)
		std::wstring w(path.size(), L'\0');
		w.resize(size_t(MultiByteToWideChar(CP_UTF8, 0, path.data(), int(path.size()), w.data(), int(w.size()))));
		return LoadLibraryExW(w.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	};
	a.gles_lib = open("libGLESv2.dll");
	a.egl_lib = open("libEGL.dll");
#elif defined(__APPLE__)
	// macOS has no EGL or GLES of its own: ANGLE's (on Metal), beside the library
	a.gles_lib = dlopen((dir + "/libGLESv2.dylib").c_str(), RTLD_NOW);
	a.egl_lib = dlopen((dir + "/libEGL.dylib").c_str(), RTLD_NOW);
#else
	a.gles_lib = dlopen((dir + "/libGLESv2.so").c_str(), RTLD_NOW);
	a.egl_lib = dlopen((dir + "/libEGL.so").c_str(), RTLD_NOW);
	// none there: the system's (Mesa's, on a Linux desktop)
	if (!a.gles_lib || !a.egl_lib) {
		if (a.gles_lib) dlclose(a.gles_lib);
		if (a.egl_lib) dlclose(a.egl_lib);
		a.gles_lib = dlopen("libGLESv2.so.2", RTLD_NOW);
		a.egl_lib = dlopen("libEGL.so.1", RTLD_NOW);
	}
#endif
	if (!a.gles_lib || !a.egl_lib) { error = "no libEGL/libGLESv2 in " + dir + " or the system's"; return false; }
	bool ok = true;
	ok &= load(a, a.eglGetProcAddress, "eglGetProcAddress");
#define L(name) ok &= load(a, a.name, #name)
	L(eglGetDisplay); L(eglInitialize); L(eglBindAPI); L(eglChooseConfig); L(eglCreatePbufferSurface); L(eglCreateContext);
	L(eglMakeCurrent); L(eglDestroyContext); L(eglDestroySurface); L(eglTerminate); L(eglGetError);
	L(glActiveTexture); L(glAttachShader); L(glBindAttribLocation); L(glBindBuffer); L(glBindFramebuffer); L(glBindTexture);
	L(glBindVertexArray); L(glBlendEquation); L(glBlendEquationSeparate); L(glBlendFunc); L(glBlendFuncSeparate); L(glBufferData);
	L(glBufferSubData); L(glCheckFramebufferStatus); L(glClear); L(glClearColor); L(glClientWaitSync); L(glCompileShader);
	L(glCompressedTexImage2D); L(glCompressedTexSubImage2D); L(glCreateProgram); L(glCreateShader); L(glDeleteBuffers);
	L(glDeleteProgram); L(glDeleteShader); L(glDeleteSync); L(glDeleteTextures); L(glDeleteVertexArrays); L(glDetachShader);
	L(glDisable); L(glDisableVertexAttribArray); L(glDrawArrays); L(glDrawBuffers); L(glDrawElements); L(glDrawRangeElements);
	L(glEnable); L(glEnableVertexAttribArray); L(glFenceSync); L(glFinish); L(glFlush); L(glFramebufferTexture2D); L(glGenBuffers);
	L(glGenFramebuffers); L(glGenTextures); L(glGenVertexArrays); L(glGetAttribLocation); L(glGetBooleanv); L(glGetError);
	L(glGetIntegerv); L(glGetProgramInfoLog); L(glGetProgramiv); L(glGetShaderInfoLog); L(glGetShaderiv); L(glGetShaderSource);
	L(glGetString); L(glGetUniformLocation); L(glIsEnabled); L(glLineWidth); L(glLinkProgram); L(glReadPixels); L(glScissor);
	L(glShaderSource); L(glTexImage2D); L(glTexParameteri); L(glTexSubImage2D); L(glUniform1f); L(glUniform1i); L(glUniform2f);
	L(glUniform3f); L(glUniform4f); L(glUniform4fv); L(glUniformMatrix4fv); L(glUseProgram); L(glVertexAttribPointer); L(glViewport);
#undef L
	load(a, a.glMapBufferRange, "glMapBufferRange");
	load(a, a.glUnmapBuffer, "glUnmapBuffer");
	if (!ok) { error = "libEGL/libGLESv2 in " + dir + " lack functions the game uses"; return false; }
	return true;
}

const EGLint PBUFFER_CONFIG[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
	EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };

#if !defined(_WIN32) && !defined(__APPLE__)

// Linux: the system's EGL with its default display can land on Mesa's software renderer
// (llvmpipe) though the machine has a GPU - glvnd picking Mesa's vendor, a Wayland session, a
// display EGL cannot open from here - and the LCD then draws on the CPU, beside the emulator, which
// falls behind on scenes heavy with drawing (Godzilla's city map) and the sound runs dry. The LCD
// draws off-screen only (pbuffers), so a GPU device needs no window system: EGL_EXT_device_
// enumeration's devices that are not Mesa's software one, those with a DRM node first, each tried
// with EGL_EXT_platform_device until one opens. SPIKE2_EGL_DEVICE=N picks device N (as the log
// lists them), =default keeps the default display. None that opens: the default display
EGLDisplay gpu_display(spike2_hle &hle)
{
	host_api &a = S->api;
	constexpr EGLint EGL_EXTENSIONS = 0x3055, EGL_PLATFORM_DEVICE_EXT = 0x313F, EGL_DRM_DEVICE_FILE_EXT = 0x3233;
	const char *pick = std::getenv("SPIKE2_EGL_DEVICE");
	if (pick && !*pick) pick = nullptr;
	if (pick && std::strcmp(pick, "default") == 0) return nullptr;
	auto query_string = reinterpret_cast<const char *(GLAPI *)(EGLDisplay, EGLint)>(dlsym(a.egl_lib, "eglQueryString"));
	const char *client = query_string ? query_string(nullptr, EGL_EXTENSIONS) : nullptr;
	if (!client || !std::strstr(client, "EGL_EXT_device_enumeration") || !std::strstr(client, "EGL_EXT_platform_device")) return nullptr;
	auto query_devices = reinterpret_cast<EGLBoolean (GLAPI *)(EGLint, void **, EGLint *)>(a.eglGetProcAddress("eglQueryDevicesEXT"));
	auto device_string = reinterpret_cast<const char *(GLAPI *)(void *, EGLint)>(a.eglGetProcAddress("eglQueryDeviceStringEXT"));
	auto platform_display = reinterpret_cast<EGLDisplay (GLAPI *)(uint32_t, void *, const EGLint *)>(a.eglGetProcAddress("eglGetPlatformDisplayEXT"));
	if (!query_devices || !device_string || !platform_display) return nullptr;
	void *devices[16] = {};
	EGLint count = 0;
	if (!query_devices(16, devices, &count) || count <= 0) return nullptr;
	std::vector<int> order, no_node;
	for (EGLint i = 0; i < count; i++) {
		const char *ext = device_string(devices[i], EGL_EXTENSIONS);
		const bool software = ext && std::strstr(ext, "EGL_MESA_device_software");
		const bool drm = ext && std::strstr(ext, "EGL_EXT_device_drm");
		const char *file = drm && !software ? device_string(devices[i], EGL_DRM_DEVICE_FILE_EXT) : nullptr;
		hle.log("gl: EGL device " + std::to_string(i) + ": " + (file ? file : software ? "software" : "?"));
		if (pick ? pick == std::to_string(i) : !software) (pick || file ? order : no_node).push_back(int(i));
	}
	order.insert(order.end(), no_node.begin(), no_node.end());
	if (pick && order.empty()) hle.log("gl: SPIKE2_EGL_DEVICE: there is no EGL device " + std::string(pick));
	for (const int i : order) {
		EGLDisplay d = platform_display(EGL_PLATFORM_DEVICE_EXT, devices[i], nullptr);
		EGLint major = 0, minor = 0, n = 0;
		EGLConfig config = nullptr;
		if (d && a.eglInitialize(d, &major, &minor) && a.eglChooseConfig(d, PBUFFER_CONFIG, &config, 1, &n) && n > 0) {
			hle.log("gl: the LCD is drawn on EGL device " + std::to_string(i));
			return d;
		}
		hle.log("gl: EGL device " + std::to_string(i) + " does not open (" + std::to_string(a.eglGetError()) + ")");
	}
	return nullptr;
}

#endif

bool start_host(call *c, spike2_hle &hle, std::string &error)
{
	host_api &a = S->api;
	S->display = nullptr;
#if !defined(_WIN32) && !defined(__APPLE__)
	S->display = gpu_display(hle);
#endif
	if (!S->display) S->display = a.eglGetDisplay(nullptr);
	EGLint major = 0, minor = 0;
	if (!S->display || !a.eglInitialize(S->display, &major, &minor)) { error = "eglInitialize failed"; return false; }
	a.eglBindAPI(EGL_OPENGL_ES_API);
	EGLint n = 0;
	if (!a.eglChooseConfig(S->display, PBUFFER_CONFIG, &S->config, 1, &n) || n < 1) { error = "no EGL config for an OpenGL ES 3 pbuffer"; return false; }
	(void)c;
	hle.log("gl: ANGLE EGL " + std::to_string(major) + "." + std::to_string(minor) + " - the LCD is drawn by the host");
	return true;
}

// ---------------------------------------------------------------- per-thread binding

void make_current(call &c, const binding &b)
{
	if (b == S->host_bound) return;
	auto surface = [](uint32_t h) { auto it = S->surfaces.find(h); return it == S->surfaces.end() ? nullptr : it->second.host; };
	auto context = [](uint32_t h) { auto it = S->contexts.find(h); return it == S->contexts.end() ? nullptr : it->second; };
	if (!S->api.eglMakeCurrent(S->display, surface(b.draw), surface(b.read), context(b.context)))
		note_once(c, "makecurrent", "gl: eglMakeCurrent failed (" + std::to_string(S->api.eglGetError()) + ")");
	S->host_bound = b;
}

// Before a GL call: the calling thread's context
inline host_api &gl(call &c)
{
	auto it = S->bound.find(c.tid());
	if (it != S->bound.end()) make_current(c, it->second);
	return S->api;
}

// After gl(c), before a draw: true if no program is in use, and the draw is then not sent. GLES draws nothing
// then; ANGLE and Mesa refuse the draw (GL_INVALID_OPERATION), but NVIDIA's driver still reads every enabled
// vertex array. D&D's dungeon crawl makes such draws with client arrays at 0 and 8, unmapped in the game's
// memory, so NULL here: NVIDIA's driver crashed reading them (VPMU issue 11). glGetError owes the error.
bool no_program(call &c)
{
	auto it = S->program.find(S->host_bound.context);
	if (it != S->program.end() && it->second) return false;
	S->draw_error.insert(S->host_bound.context);
	note_once(c, "noprogram", "gl: a draw with no program in use is not sent to the host (GLES draws nothing for it)");
	return true;
}

// S3TC (DXT1, DXT3, DXT5), which Deadpool's art is in: Vivante's GPU takes it at any size, Direct3D
// (under ANGLE) only in whole 4x4 blocks, so it goes up decoded to RGBA
bool s3tc_format(GLenum f) { return f >= 0x83F0 && f <= 0x83F3; }

// SPIKE2_GLCHECK=1: the host's GL error after the calls that upload, attach and draw, logged once a kind
const bool g_glcheck = std::getenv("SPIKE2_GLCHECK") != nullptr;

void check(call &c, const char *what, const std::string &detail = std::string())
{
	if (!g_glcheck) return;
	const GLenum e = gl(c).glGetError();
	if (e) note_once(c, std::string("err") + what + std::to_string(e) + detail, "gl: " + std::string(what) + " " + detail + " -> error 0x" + [e] { char b[16]; std::snprintf(b, sizeof(b), "%x", unsigned(e)); return std::string(b); }());
}

std::string hexs(uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "0x%x", v); return b; }

// ---------------------------------------------------------------- direct textures

uint32_t direct_bytes(GLenum format, uint32_t w, uint32_t h)
{
	switch (format) {
	case GL_VIV_YV12: case GL_VIV_I420: case GL_VIV_NV12: case GL_VIV_NV21: return w * h + 2 * ((w + 1) / 2) * ((h + 1) / 2);
	case GL_VIV_YUY2: case GL_VIV_UYVY: return w * h * 2;
	case GL_RGB: return w * h * 3;
	case 0x8D62: case GL_UNSIGNED_SHORT_5_6_5: return w * h * 2; // RGB565
	default: return w * h * 4;
	}
}

inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

// BT.601, studio range
inline void yuv_to_rgba(int y, int u, int v, uint8_t *o)
{
	const int c = 298 * (y - 16), d = u - 128, e = v - 128;
	o[0] = clamp8((c + 409 * e + 128) >> 8);
	o[1] = clamp8((c - 100 * d - 208 * e + 128) >> 8);
	o[2] = clamp8((c + 516 * d + 128) >> 8);
	o[3] = 255;
}

#if defined(_M_X64) || defined(__SSE2__)
// Same BT.601 integer arithmetic as yuv_to_rgba, eight luma samples
// and four pairs of chroma samples. Keep intermediate sums in 32 bits.
inline void planar8(const uint8_t *y, const uint8_t *u, const uint8_t *v, uint8_t *dst)
{
	const __m128i zero = _mm_setzero_si128();
	const __m128i luma = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)y), zero), _mm_set1_epi16(16));
	const auto chroma = [&](const uint8_t *src) {
		int word;
		std::memcpy(&word, src, 4);
		const __m128i c = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(word), zero), _mm_set1_epi16(128));
		return _mm_unpacklo_epi16(c, c);
	};
	const __m128i d = chroma(u), e = chroma(v);
	const auto pairs = [] (int a, int b) { return _mm_setr_epi16(a,b,a,b,a,b,a,b); };
	const auto four = [&](const __m128i yc, const __m128i uv, uint8_t *out) {
		// yc = (Y, 1) pairs, uv = (U, V) pairs.
		const __m128i base = _mm_madd_epi16(yc, pairs(298, 128));
		const auto channel = [&](int du, int dv) {
			return _mm_srai_epi32(_mm_add_epi32(base, _mm_madd_epi16(uv, pairs(du, dv))), 8);
		};
		const __m128i rg = _mm_packs_epi32(channel(0, 409), channel(-100, -208));
		const __m128i ba = _mm_packs_epi32(channel(516, 0), _mm_set1_epi32(255));
		const __m128i rgba = _mm_packus_epi16(rg, ba);
		const __m128i rbga = _mm_unpacklo_epi8(rgba, _mm_srli_si128(rgba, 8));
		_mm_storeu_si128((__m128i *)out, _mm_unpacklo_epi8(rbga, _mm_srli_si128(rbga, 8)));
	};
	const __m128i one = _mm_set1_epi16(1);
	four(_mm_unpacklo_epi16(luma, one), _mm_unpacklo_epi16(d, e), dst);
	four(_mm_unpackhi_epi16(luma, one), _mm_unpackhi_epi16(d, e), dst + 16);
}
#endif

// The texture's pixels from guest memory as RGBA; false for a format not known here
bool convert(const uint8_t *src, const direct_texture &t, std::vector<uint8_t> &out)
{
	const uint32_t w = t.width, h = t.height, cw = (w + 1) / 2, ch = (h + 1) / 2;
	out.resize(size_t(w) * h * 4);
	uint8_t *o = out.data();
	switch (t.format) {
	case GL_VIV_I420: case GL_VIV_YV12: {
		const uint8_t *Y = src, *U = src + size_t(w) * h, *V = U + size_t(cw) * ch;
		if (t.format == GL_VIV_YV12) std::swap(U, V);
		for (uint32_t y = 0; y < h; y++) {
			const uint8_t *yr = Y + size_t(y) * w, *ur = U + size_t(y / 2) * cw, *vr = V + size_t(y / 2) * cw;
			uint32_t x = 0;
#if defined(_M_X64) || defined(__SSE2__)
			for (; w - x >= 8; x += 8, o += 32) planar8(yr + x, ur + x / 2, vr + x / 2, o);
#endif
			for (; x < w; x++, o += 4) yuv_to_rgba(yr[x], ur[x / 2], vr[x / 2], o);
		}
		return true;
	}
	case GL_VIV_NV12: case GL_VIV_NV21: {
		const uint8_t *Y = src, *UV = src + size_t(w) * h;
		const int ui = t.format == GL_VIV_NV12 ? 0 : 1;
		for (uint32_t y = 0; y < h; y++) {
			const uint8_t *yr = Y + size_t(y) * w, *uvr = UV + size_t(y / 2) * cw * 2;
			for (uint32_t x = 0; x < w; x++, o += 4) yuv_to_rgba(yr[x], uvr[(x / 2) * 2 + ui], uvr[(x / 2) * 2 + 1 - ui], o);
		}
		return true;
	}
	case GL_VIV_YUY2: case GL_VIV_UYVY: {
		const bool yuy2 = t.format == GL_VIV_YUY2;
		for (uint32_t y = 0; y < h; y++) {
			const uint8_t *r = src + size_t(y) * w * 2;
			for (uint32_t x = 0; x < w; x++, o += 4) {
				const uint8_t *p = r + (x / 2) * 4;
				const int Y = yuy2 ? p[(x & 1) * 2] : p[1 + (x & 1) * 2];
				const int U = yuy2 ? p[1] : p[0], V = yuy2 ? p[3] : p[2];
				yuv_to_rgba(Y, U, V, o);
			}
		}
		return true;
	}
	case GL_RGBA: std::memcpy(o, src, out.size()); return true;
	case GL_BGRA_EXT:
		for (size_t i = 0; i < size_t(w) * h; i++, o += 4, src += 4) { o[0] = src[2]; o[1] = src[1]; o[2] = src[0]; o[3] = src[3]; }
		return true;
	case GL_RGB:
		for (size_t i = 0; i < size_t(w) * h; i++, o += 4, src += 3) { o[0] = src[0]; o[1] = src[1]; o[2] = src[2]; o[3] = 255; }
		return true;
	case 0x8D62: case GL_UNSIGNED_SHORT_5_6_5:
		for (size_t i = 0; i < size_t(w) * h; i++, o += 4, src += 2) {
			const uint16_t p = uint16_t(src[0] | (src[1] << 8));
			o[0] = uint8_t(((p >> 11) & 31) * 255 / 31); o[1] = uint8_t(((p >> 5) & 63) * 255 / 63); o[2] = uint8_t((p & 31) * 255 / 31); o[3] = 255;
		}
		return true;
	default:
		return false;
	}
}

void upload_direct(call &c, GLenum target)
{
	host_api &a = gl(c);
	GLint tex = 0;
	a.glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
	auto it = S->direct.find(GLuint(tex));
	if (it == S->direct.end() || S->rendered.count(GLuint(tex))) return;
	direct_texture &t = it->second;
	const uint8_t *src = c.mem().host(t.pixels, direct_bytes(t.format, t.width, t.height), false);
	if (!src) { note_once(c, "direct-src", "gl: a direct texture's pixels are not in guest memory"); return; }
	if (!convert(src, t, S->rgba)) { note_once(c, "direct-fmt" + std::to_string(t.format), "gl: direct texture format " + std::to_string(t.format) + " is not converted"); return; }
	GLint unpack = 0;
	a.glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
	if (unpack) a.glBindBuffer(0x88EC, 0);
	if (t.uploaded_w != t.width || t.uploaded_h != t.height) {
		a.glTexImage2D(target, 0, GL_RGBA, GLsizei(t.width), GLsizei(t.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, S->rgba.data());
		t.uploaded_w = t.width;
		t.uploaded_h = t.height;
	} else {
		a.glTexSubImage2D(target, 0, 0, 0, GLsizei(t.width), GLsizei(t.height), GL_RGBA, GL_UNSIGNED_BYTE, S->rgba.data());
	}
	if (unpack) a.glBindBuffer(0x88EC, GLuint(unpack));
}

// ---------------------------------------------------------------- the frame

// The frame a swap shows: the LCD's (display 0) to on_frame, the other display's to on_second_frame
void read_frame(call &c, uint32_t surface)
{
	auto &cfg = c.hle().cfg().display;
	auto it = S->surfaces.find(surface);
	if (it == S->surfaces.end()) return;
	const bool lcd = it->second.display == 0;
	const auto &deliver = lcd ? cfg.on_frame : cfg.on_second_frame;
	if (!deliver || (lcd && cfg.want_frame && !cfg.want_frame(S->swaps, c.now_ns()))) return;
	host_api &a = gl(c);
	guest_surface &sf = it->second;
	const uint32_t w = sf.width, h = sf.height;
	const size_t row = size_t(w) * 4, bytes = row * h;
	// b,g,r,x frames (cfg.bgra): read back so, or swapped while the rows are copied (GL's run bottom up, so they are anyway)
	const GLenum format = cfg.bgra && S->read_bgra ? GL_BGRA_EXT : GL_RGBA;
	const bool swap = cfg.bgra && !S->read_bgra;
	const auto copy_row = [&](uint8_t *dst, const uint8_t *src) {
		if (swap) core_rgba_to_xrgb(reinterpret_cast<UINT32 *>(dst), src, int(w)); // r,g,b,a to 0x00RRGGBB words (SIMD)
		else std::memcpy(dst, src, row);
	};
	GLint fb = 0;
	a.glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
	if (fb) a.glBindFramebuffer(GL_FRAMEBUFFER, 0);
	// Hand off directly into the primary LCD store when dimensions agree.
	// Standalone, other surfaces and mismatches retain the scratch path.
	uint8_t *out;
	if (lcd && w == cfg.width && h == cfg.height && bytes && cfg.lcd_storage.size() == bytes)
		out = cfg.lcd_storage.data();
	else {
		S->frame.resize(bytes);
		out = S->frame.data();
	}
	bool got = false;
	if (a.glMapBufferRange && a.glUnmapBuffer && (!sf.pbo_context || sf.pbo_context == S->host_bound.context)) {
		// this frame into the next buffer; out of the others the newest the GPU has finished. A frame
		// it has not finished by the time its buffer comes round again is dropped
		GLint pack = 0;
		a.glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
		if (!sf.pbo_context) {
			a.glGenBuffers(guest_surface::PBOS, sf.pbo);
			for (GLuint b : sf.pbo) { a.glBindBuffer(GL_PIXEL_PACK_BUFFER, b); a.glBufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, GL_STREAM_READ); }
			sf.pbo_context = S->host_bound.context;
		}
		const int n = guest_surface::PBOS, cur = sf.pbo_next;
		if (sf.fence[cur]) { a.glDeleteSync(sf.fence[cur]); sf.fence[cur] = nullptr; }
		a.glBindBuffer(GL_PIXEL_PACK_BUFFER, sf.pbo[cur]);
		a.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, nullptr);
		sf.fence[cur] = a.glFenceSync(0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
		// and the GPU starts on it now: the host draws into no window, so nothing else sends the
		// frame's commands before the next swap looks at its fence - which then found it not done
		// (ANGLE on an RTX: 32-50 of 57 pictures a second taken, the rest dropped)
		if (a.glFlush) a.glFlush();
		sf.pbo_next = (cur + 1) % n;
		for (int k = 1; k < n; k++) {
			const int i = (cur - k + n) % n;
			if (!sf.fence[i]) continue;
			// GL_SYNC_FLUSH_COMMANDS_BIT, no wait: GL_ALREADY_SIGNALED or GL_CONDITION_SATISFIED
			const GLenum st = a.glClientWaitSync(sf.fence[i], 0x1, 0);
			if (st != 0x911A && st != 0x911C) continue;
			a.glBindBuffer(GL_PIXEL_PACK_BUFFER, sf.pbo[i]);
			if (const uint8_t *p = static_cast<const uint8_t *>(a.glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, intptr_t(bytes), GL_MAP_READ_BIT))) {
				// GL's rows run bottom up
				for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * row, p + size_t(h - 1 - y) * row);
				a.glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
				got = true;
			}
			// it and the older ones are done with
			for (int j = k; j < n; j++) {
				const int o = (cur - j + n) % n;
				if (sf.fence[o]) { a.glDeleteSync(sf.fence[o]); sf.fence[o] = nullptr; }
			}
			break;
		}
		a.glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(pack));
		if (fb) a.glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fb));
		if (!got) return;
	} else {
		std::vector<uint8_t> pixels(bytes);
		a.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, pixels.data());
		if (fb) a.glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fb));
		for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * row, &pixels[size_t(h - 1 - y) * row]);
	}
	deliver(out, w, h, S->swaps, c.now_ns());
}

// ---------------------------------------------------------------- shaders

void check_shader(call &c, GLuint shader)
{
	host_api &a = S->api;
	GLint ok = 0;
	a.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (ok) return;
	char log[2048] = {};
	GLsizei n = 0;
	a.glGetShaderInfoLog(shader, sizeof(log) - 1, &n, log);
	std::string src(8192, '\0');
	GLsizei m = 0;
	a.glGetShaderSource(shader, GLsizei(src.size()), &m, src.data());
	src.resize(size_t(std::max<GLsizei>(m, 0)));
	note_once(c, "shader" + std::to_string(shader), "gl: shader " + std::to_string(shader) + " does not compile: " + log + "\n--- source:\n" + src + "\n---");
}

void check_program(call &c, GLuint program)
{
	host_api &a = S->api;
	GLint ok = 0;
	a.glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (ok) return;
	char log[2048] = {};
	GLsizei n = 0;
	a.glGetProgramInfoLog(program, sizeof(log) - 1, &n, log);
	note_once(c, "program" + std::to_string(program), "gl: program " + std::to_string(program) + " does not link: " + log);
}

} // anonymous namespace

// Gives back what the game made on the host, when its machine ends: the game itself never does, it runs until the power
// goes. Its contexts share their textures and buffers, which go with the last of them. On the thread that ran the game,
// which has one of them current. On Windows the display closes too: ANGLE keeps each game's last off-screen surface (15 MB
// of a 1360x768 LCD's on the graphics card) until then, and the ANGLE beside the library is nobody else's. Elsewhere it
// stays open: it can be the system's, and another part of the host program may use the same one
void spike2_hle_release_gl(const spike2_hle &hle)
{
	if (S_owner != &hle) return;
	S_owner = nullptr;
	if (!S) return;
	host_api &a = S->api;
	a.eglMakeCurrent(S->display, nullptr, nullptr, nullptr);
	for (const auto &x : S->contexts) a.eglDestroyContext(S->display, x.second);
	for (const auto &s : S->surfaces) a.eglDestroySurface(S->display, s.second.host);
#ifdef _WIN32
	a.eglTerminate(S->display);
#endif
	S.reset();
}

// Sets up the host's drawing if the host named ANGLE's directory and it loads; false: the null renderer stays
bool spike2_hle_register_gl(spike2_hle &hle)
{
	const std::string dir = hle.cfg().display.gl_dir;
	if (dir.empty()) return false;
	S = std::make_unique<gl_state>();
	S_owner = &hle;
	std::string error;
	if (!open_host(S->api, dir, error) || !start_host(nullptr, hle, error)) {
		hle.log("gl: " + error + " - nothing is drawn");
		S.reset();
		return false;
	}
	{
		// the host's own extensions, for what it takes as it is
		host_api &a = S->api;
		const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
		const EGLint ctx[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
		EGLSurface s = a.eglCreatePbufferSurface(S->display, S->config, pb);
		EGLContext x = a.eglCreateContext(S->display, S->config, nullptr, ctx);
		if (s && x && a.eglMakeCurrent(S->display, s, s, x)) {
			const char *ext = reinterpret_cast<const char *>(a.glGetString(GL_EXTENSIONS));
			S->etc1 = ext && std::strstr(ext, "GL_OES_compressed_ETC1_RGB8_texture");
			S->read_bgra = ext && std::strstr(ext, "GL_EXT_read_format_bgra");
			const char *renderer = reinterpret_cast<const char *>(a.glGetString(0x1F01));
			hle.log(std::string("gl: host renderer ") + (renderer ? renderer : "?") + (S->etc1 ? "" : "; ETC1 goes in as ETC2") + (S->read_bgra ? "" : "; frames read back as RGBA"));
			a.eglMakeCurrent(S->display, nullptr, nullptr, nullptr);
		}
		if (x) a.eglDestroyContext(S->display, x);
		if (s) a.eglDestroySurface(S->display, s);
	}

	// ---- the board's EGL
	// Vivante's framebuffer displays by index: 0 the LCD, 2 the other one (/dev/fb2) a title may draw
	// on, Star Wars' playfield mini LCD. A display handle is 0x1000 + its index, a window 0x2000 + it
	hle.add_handler("fbGetDisplayByIndex", [](call &c) { c.ret(0x1000 + (c.arg(0) & 0xff)); });
	hle.add_handler("fbGetDisplayGeometry", [](call &c) {
		const bool lcd = c.arg(0) == 0x1000;
		const auto &d = c.hle().cfg().display;
		if (c.arg(1)) c.mem().write32(c.arg(1), lcd ? c.hle().cfg().display_width : d.second_width);
		if (c.arg(2)) c.mem().write32(c.arg(2), lcd ? c.hle().cfg().display_height : d.second_height);
		c.ret(0);
	});
	hle.add_handler("fbCreateWindow", [](call &c) { c.ret(0x2000 + (c.arg(0) & 0xff)); });
	hle.add_handler("eglGetDisplay", [](call &c) { c.ret(1); });
	hle.add_handler("eglInitialize", [](call &c) {
		if (c.arg(1)) c.mem().write32(c.arg(1), 1);
		if (c.arg(2)) c.mem().write32(c.arg(2), 4);
		c.ret(EGL_TRUE);
	});
	hle.add_handler("eglBindAPI", [](call &c) { c.ret(EGL_TRUE); });
	hle.add_handler("eglChooseConfig", [](call &c) {
		if (c.arg(2) && c.arg(3)) c.mem().write32(c.arg(2), 1);
		if (c.arg(4)) c.mem().write32(c.arg(4), 1);
		c.ret(EGL_TRUE);
	});
	hle.add_handler("eglCreateWindowSurface", [](call &c) {
		// (display, config, window): an off-screen surface the window's display's size
		const uint32_t display = c.arg(2) >= 0x2000 ? (c.arg(2) - 0x2000) & 0xff : 0;
		const auto &d = c.hle().cfg().display;
		const uint32_t w = display ? d.second_width : c.hle().cfg().display_width, h = display ? d.second_height : c.hle().cfg().display_height;
		const EGLint pb[] = { EGL_WIDTH, EGLint(w), EGL_HEIGHT, EGLint(h), EGL_NONE };
		EGLSurface s = S->api.eglCreatePbufferSurface(S->display, S->config, pb);
		if (!s) { c.hle().log("gl: the LCD's surface could not be made"); c.ret(0); return; }
		const uint32_t handle = S->next_surface++;
		S->surfaces[handle] = { s, w, h, display };
		c.ret(handle);
	});
	hle.add_handler("eglCreateContext", [](call &c) {
		// (display, config, share, attributes): an OpenGL ES 3 context, sharing as the game asks
		// - and with the first context in any case, so a direct texture can be mapped across them
		auto share = S->contexts.find(c.arg(2));
		const EGLint attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
		EGLContext x = S->api.eglCreateContext(S->display, S->config, share == S->contexts.end() ? S->share_root : share->second, attrs);
		if (!x) { c.hle().log("gl: a context could not be made"); c.ret(0); return; }
		if (!S->share_root) S->share_root = x;
		const uint32_t handle = S->next_context++;
		S->contexts[handle] = x;
		c.ret(handle);
	});
	hle.add_handler("eglMakeCurrent", [](call &c) {
		// (display, draw, read, context), for the calling thread
		S->bound[c.tid()] = { c.arg(1), c.arg(2), c.arg(3) };
		make_current(c, S->bound[c.tid()]);
		c.ret(EGL_TRUE);
	});
	hle.add_handler("eglReleaseThread", [](call &c) { S->bound.erase(c.tid()); c.ret(EGL_TRUE); });
	hle.add_handler("eglTerminate", [](call &c) { c.ret(EGL_TRUE); });
	hle.add_handler("eglGetError", [](call &c) { c.ret(EGL_SUCCESS); });
	hle.add_handler("eglGetProcAddress", [](call &c) {
		const std::string name = c.str(0);
		const uint32_t addr = c.hle().address_of(name);
		if (!addr) c.hle().log("hle: eglGetProcAddress(\"" + name + "\") - not provided");
		c.ret(addr);
	});
	// A display shows a frame at each vertical blank: a swap waits for the next one, which is what
	// paces the game's render thread. Star Wars swaps the LCD and then the playfield LCD from one
	// thread, each waiting, so it renders about 30 frames a second - and times its scenes' text and
	// animations by those frames (not waiting on the second swap ran them twice as fast)
	hle.add_handler("eglSwapBuffers", [](call &c) {
		const uint64_t now = c.now_ns();
		auto it = S->surfaces.find(c.arg(1));
		const bool lcd = it == S->surfaces.end() || it->second.display == 0;
		if (lcd) ++S->swaps;
		read_frame(c, c.arg(1));
		uint64_t next = S->next_swap_ns;
		if (next <= now) next = (now / FRAME_NS + 1) * FRAME_NS;
		S->next_swap_ns = next + FRAME_NS;
		if (lcd && (S->swaps == 1 || S->swaps % 600 == 0))
			c.hle().log("hle: eglSwapBuffers - frame " + std::to_string(S->swaps) + " at " + std::to_string(now / 1000000) + " ms");
		c.ret(EGL_TRUE);
		c.wait_until(next, false);
	});

	// ---- OpenGL ES: what the board's driver says it is
	hle.add_handler("glGetString", [](call &c) {
		const uint32_t name = c.arg(0);
		auto it = S->strings.find(name);
		if (it == S->strings.end()) {
			const char *s = name == 0x1F00 ? "Vivante Corporation"
				: name == 0x1F01 ? "Vivante GC2000"
				: name == 0x1F02 ? "OpenGL ES 2.0"
				: name == 0x8B8C ? "OpenGL ES GLSL ES 1.00"
				: name == 0x1F03 ? "GL_OES_vertex_array_object GL_OES_mapbuffer GL_OES_element_index_uint GL_OES_texture_npot "
				                   "GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_packed_depth_stencil GL_EXT_texture_format_BGRA8888 "
				                   "GL_VIV_direct_texture GL_OES_compressed_ETC1_RGB8_texture"
				: "";
			it = S->strings.emplace(name, c.hle().alloc_string(s)).first;
		}
		c.ret(it->second);
	});

	// ---- OpenGL ES: to the host
	hle.add_handler("glActiveTexture", [](call &c) { gl(c).glActiveTexture(c.arg(0)); });
	hle.add_handler("glAttachShader", [](call &c) { gl(c).glAttachShader(c.arg(0), c.arg(1)); });
	hle.add_handler("glBindAttribLocation", [](call &c) { gl(c).glBindAttribLocation(c.arg(0), c.arg(1), c.str(2).c_str()); });
	hle.add_handler("glBindBuffer", [](call &c) { gl(c).glBindBuffer(c.arg(0), c.arg(1)); });
	hle.add_handler("glBindFramebuffer", [](call &c) { gl(c).glBindFramebuffer(c.arg(0), c.arg(1)); });
	hle.add_handler("glBindTexture", [](call &c) {
		auto a = S->alias.find(c.arg(1));
		gl(c).glBindTexture(c.arg(0), a == S->alias.end() ? c.arg(1) : a->second);
	});
	hle.add_handler("glBindVertexArray", [](call &c) { gl(c).glBindVertexArray(c.arg(0)); });
	hle.add_handler("glBlendEquation", [](call &c) { gl(c).glBlendEquation(c.arg(0)); });
	hle.add_handler("glBlendEquationSeparate", [](call &c) { gl(c).glBlendEquationSeparate(c.arg(0), c.arg(1)); });
	hle.add_handler("glBlendFunc", [](call &c) { gl(c).glBlendFunc(c.arg(0), c.arg(1)); });
	hle.add_handler("glBlendFuncSeparate", [](call &c) { gl(c).glBlendFuncSeparate(c.arg(0), c.arg(1), c.arg(2), c.arg(3)); });
	hle.add_handler("glBufferData", [](call &c) {
		// (target, size, data, usage)
		const uint32_t size = c.arg(1);
		gl(c).glBufferData(c.arg(0), GLsizeiptr(size), c.arg(2) ? c.mem().host(c.arg(2), size, false) : nullptr, c.arg(3));
	});
	hle.add_handler("glBufferSubData", [](call &c) {
		const uint32_t size = c.arg(2);
		gl(c).glBufferSubData(c.arg(0), GLintptr(c.arg(1)), GLsizeiptr(size), c.mem().host(c.arg(3), size, false));
	});
	hle.add_handler("glCheckFramebufferStatus", [](call &c) {
		const GLenum st = gl(c).glCheckFramebufferStatus(c.arg(0));
		if (g_glcheck && st != 0x8CD5) note_once(c, "fbstatus" + std::to_string(st), "gl: framebuffer incomplete " + hexs(st)); // GL_FRAMEBUFFER_COMPLETE
		c.ret(st);
	});
	hle.add_handler("glClear", [](call &c) { gl(c).glClear(c.arg(0)); });
	hle.add_handler("glClearColor", [](call &c) { gl(c).glClearColor(c.farg(0), c.farg(1), c.farg(2), c.farg(3)); });
	hle.add_handler("glClientWaitSync", [](call &c) {
		// (sync, flags, timeout as a 64-bit word in r2:r3): the host's GPU is done when it says so
		auto it = S->syncs.find(c.arg(0));
		if (it == S->syncs.end()) { c.ret(0x911A); return; } // GL_ALREADY_SIGNALED
		c.ret(gl(c).glClientWaitSync(it->second, c.arg(1), uint64_t(c.arg(2)) | (uint64_t(c.arg(3)) << 32)));
	});
	hle.add_handler("glCompileShader", [](call &c) { gl(c).glCompileShader(c.arg(0)); check_shader(c, c.arg(0)); });
	hle.add_handler("glCompressedTexImage2D", [](call &c) {
		// (target, level, internalformat, width, height, border, imageSize, data)
		GLenum format = c.arg(2);
		if (format == GL_ETC1_RGB8_OES && !S->etc1) format = GL_COMPRESSED_RGB8_ETC2;
		const uint32_t size = c.arg(6);
		const uint8_t *data = c.arg(7) ? c.mem().host(c.arg(7), size, false) : nullptr;
		if (s3tc_format(format)) {
			spike2_s3tc::decode(format, data, size, c.arg(3), c.arg(4), S->rgba);
			gl(c).glTexImage2D(c.arg(0), GLint(c.arg(1)), GL_RGBA, GLsizei(c.arg(3)), GLsizei(c.arg(4)), GLint(c.arg(5)), GL_RGBA, GL_UNSIGNED_BYTE, S->rgba.data());
		} else
			gl(c).glCompressedTexImage2D(c.arg(0), GLint(c.arg(1)), format, GLsizei(c.arg(3)), GLsizei(c.arg(4)), GLint(c.arg(5)), GLsizei(size), data);
		if (g_glcheck) check(c, "glCompressedTexImage2D", hexs(c.arg(2)) + " " + std::to_string(c.arg(3)) + "x" + std::to_string(c.arg(4)) + " level " + std::to_string(c.arg(1)));
	});
	hle.add_handler("glCompressedTexSubImage2D", [](call &c) {
		// (target, level, xoffset, yoffset, width, height, format, imageSize, data)
		GLenum format = c.arg(6);
		if (format == GL_ETC1_RGB8_OES && !S->etc1) format = GL_COMPRESSED_RGB8_ETC2;
		const uint32_t size = c.arg(7);
		const uint8_t *data = c.mem().host(c.arg(8), size, false);
		if (s3tc_format(format)) {
			spike2_s3tc::decode(format, data, size, c.arg(4), c.arg(5), S->rgba);
			gl(c).glTexSubImage2D(c.arg(0), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLsizei(c.arg(4)), GLsizei(c.arg(5)), GL_RGBA, GL_UNSIGNED_BYTE, S->rgba.data());
		} else
			gl(c).glCompressedTexSubImage2D(c.arg(0), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLsizei(c.arg(4)), GLsizei(c.arg(5)), format,
				GLsizei(size), data);
		if (g_glcheck) check(c, "glCompressedTexSubImage2D", hexs(c.arg(6)));
	});
	hle.add_handler("glCreateProgram", [](call &c) { c.ret(gl(c).glCreateProgram()); });
	hle.add_handler("glCreateShader", [](call &c) { c.ret(gl(c).glCreateShader(c.arg(0))); });
	hle.add_handler("glDeleteBuffers", [](call &c) { gl(c).glDeleteBuffers(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glDeleteProgram", [](call &c) { gl(c).glDeleteProgram(c.arg(0)); });
	hle.add_handler("glDeleteShader", [](call &c) { gl(c).glDeleteShader(c.arg(0)); });
	hle.add_handler("glDeleteSync", [](call &c) {
		auto it = S->syncs.find(c.arg(0));
		if (it == S->syncs.end()) return;
		gl(c).glDeleteSync(it->second);
		S->syncs.erase(it);
	});
	hle.add_handler("glDeleteTextures", [](call &c) {
		const GLuint *names = gpt<GLuint>(c, c.arg(1));
		for (uint32_t i = 0; names && i < c.arg(0); i++) { S->direct.erase(names[i]); S->alias.erase(names[i]); S->rendered.erase(names[i]); }
		gl(c).glDeleteTextures(GLsizei(c.arg(0)), names);
	});
	hle.add_handler("glDeleteVertexArrays", [](call &c) { gl(c).glDeleteVertexArrays(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glDetachShader", [](call &c) { gl(c).glDetachShader(c.arg(0), c.arg(1)); });
	hle.add_handler("glDisable", [](call &c) { gl(c).glDisable(c.arg(0)); });
	hle.add_handler("glDisableVertexAttribArray", [](call &c) { gl(c).glDisableVertexAttribArray(c.arg(0)); });
	hle.add_handler("glDrawArrays", [](call &c) {
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawArrays(c.arg(0), GLint(c.arg(1)), GLsizei(c.arg(2)));
		check(c, "glDrawArrays");
	});
	hle.add_handler("glDrawBuffers", [](call &c) { gl(c).glDrawBuffers(GLsizei(c.arg(0)), gpt<GLenum>(c, c.arg(1))); });
	auto indices = [](call &c, host_api &a, uint32_t p) -> const void * {
		// an offset into the bound element buffer, or the game's own memory
		GLint ebo = 0;
		a.glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ebo);
		return ebo ? reinterpret_cast<const void *>(uintptr_t(p)) : gp(c, p);
	};
	hle.add_handler("glDrawElements", [indices](call &c) {
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawElements(c.arg(0), GLsizei(c.arg(1)), c.arg(2), indices(c, a, c.arg(3)));
		check(c, "glDrawElements");
	});
	hle.add_handler("glDrawRangeElements", [indices](call &c) {
		// (mode, start, end, count, type, indices)
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawRangeElements(c.arg(0), c.arg(1), c.arg(2), GLsizei(c.arg(3)), c.arg(4), indices(c, a, c.arg(5)));
	});
	hle.add_handler("glEnable", [](call &c) { gl(c).glEnable(c.arg(0)); });
	hle.add_handler("glEnableVertexAttribArray", [](call &c) { gl(c).glEnableVertexAttribArray(c.arg(0)); });
	hle.add_handler("glFenceSync", [](call &c) {
		GLsync s = gl(c).glFenceSync(c.arg(0), c.arg(1));
		if (!s) { c.ret(0); return; }
		const uint32_t handle = S->next_sync++;
		S->syncs[handle] = s;
		c.ret(handle);
	});
	hle.add_handler("glFramebufferTexture2D", [](call &c) {
		gl(c).glFramebufferTexture2D(c.arg(0), c.arg(1), c.arg(2), c.arg(3), GLint(c.arg(4)));
		check(c, "glFramebufferTexture2D");
		if (c.arg(3) && S->direct.count(c.arg(3))) S->rendered[c.arg(3)] = true; // the GPU fills it now
	});
	hle.add_handler("glGenBuffers", [](call &c) { gl(c).glGenBuffers(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glGenFramebuffers", [](call &c) { gl(c).glGenFramebuffers(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glGenTextures", [](call &c) { gl(c).glGenTextures(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glGenVertexArrays", [](call &c) { gl(c).glGenVertexArrays(GLsizei(c.arg(0)), gpt<GLuint>(c, c.arg(1))); });
	hle.add_handler("glGetAttribLocation", [](call &c) { c.ret(uint32_t(gl(c).glGetAttribLocation(c.arg(0), c.str(1).c_str()))); });
	hle.add_handler("glGetBooleanv", [](call &c) { gl(c).glGetBooleanv(c.arg(0), gpt<GLboolean>(c, c.arg(1))); });
	hle.add_handler("glGetError", [](call &c) {
		host_api &a = gl(c);
		if (S->draw_error.erase(S->host_bound.context)) { c.ret(GL_INVALID_OPERATION); return; }
		c.ret(a.glGetError());
	});
	hle.add_handler("glGetIntegerv", [](call &c) { gl(c).glGetIntegerv(c.arg(0), gpt<GLint>(c, c.arg(1))); });
	hle.add_handler("glGetProgramInfoLog", [](call &c) { gl(c).glGetProgramInfoLog(c.arg(0), GLsizei(c.arg(1)), gpt<GLsizei>(c, c.arg(2)), gpt<char>(c, c.arg(3))); });
	hle.add_handler("glGetProgramiv", [](call &c) { gl(c).glGetProgramiv(c.arg(0), c.arg(1), gpt<GLint>(c, c.arg(2))); });
	hle.add_handler("glGetShaderInfoLog", [](call &c) { gl(c).glGetShaderInfoLog(c.arg(0), GLsizei(c.arg(1)), gpt<GLsizei>(c, c.arg(2)), gpt<char>(c, c.arg(3))); });
	hle.add_handler("glGetShaderiv", [](call &c) { gl(c).glGetShaderiv(c.arg(0), c.arg(1), gpt<GLint>(c, c.arg(2))); });
	hle.add_handler("glGetUniformLocation", [](call &c) { c.ret(uint32_t(gl(c).glGetUniformLocation(c.arg(0), c.str(1).c_str()))); });
	hle.add_handler("glIsEnabled", [](call &c) { c.ret(gl(c).glIsEnabled(c.arg(0))); });
	hle.add_handler("glLineWidth", [](call &c) { gl(c).glLineWidth(c.farg(0)); });
	hle.add_handler("glLinkProgram", [](call &c) { gl(c).glLinkProgram(c.arg(0)); check_program(c, c.arg(0)); });
	hle.add_handler("glReadPixels", [](call &c) {
		// (x, y, width, height, format, type, pixels)
		gl(c).glReadPixels(GLint(c.arg(0)), GLint(c.arg(1)), GLsizei(c.arg(2)), GLsizei(c.arg(3)), c.arg(4), c.arg(5), gp(c, c.arg(6)));
	});
	hle.add_handler("glScissor", [](call &c) { gl(c).glScissor(GLint(c.arg(0)), GLint(c.arg(1)), GLsizei(c.arg(2)), GLsizei(c.arg(3))); });
	hle.add_handler("glShaderSource", [](call &c) {
		// (shader, count, const char *const *strings, const GLint *lengths)
		const uint32_t count = c.arg(1);
		std::vector<const char *> strings(count);
		for (uint32_t i = 0; i < count; i++) {
			uint32_t p = 0;
			c.mem().read32(c.arg(2) + 4 * i, p);
			strings[i] = static_cast<const char *>(gp(c, p));
		}
		gl(c).glShaderSource(c.arg(0), GLsizei(count), strings.data(), gpt<GLint>(c, c.arg(3)));
	});
	hle.add_handler("glTexImage2D", [](call &c) {
		// (target, level, internalformat, width, height, border, format, type, pixels)
		gl(c).glTexImage2D(c.arg(0), GLint(c.arg(1)), GLint(c.arg(2)), GLsizei(c.arg(3)), GLsizei(c.arg(4)), GLint(c.arg(5)), c.arg(6), c.arg(7), gp(c, c.arg(8)));
		check(c, "glTexImage2D", hexs(c.arg(2)) + "/" + hexs(c.arg(6)) + "/" + hexs(c.arg(7)) + " " + std::to_string(c.arg(3)) + "x" + std::to_string(c.arg(4)));
	});
	hle.add_handler("glTexParameteri", [](call &c) { gl(c).glTexParameteri(c.arg(0), c.arg(1), GLint(c.arg(2))); });
	hle.add_handler("glTexSubImage2D", [](call &c) {
		// (target, level, xoffset, yoffset, width, height, format, type, pixels)
		gl(c).glTexSubImage2D(c.arg(0), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLsizei(c.arg(4)), GLsizei(c.arg(5)), c.arg(6), c.arg(7), gp(c, c.arg(8)));
		check(c, "glTexSubImage2D", hexs(c.arg(6)) + "/" + hexs(c.arg(7)));
	});
	hle.add_handler("glUniform1f", [](call &c) { gl(c).glUniform1f(GLint(c.arg(0)), c.farg(0)); });
	hle.add_handler("glUniform1i", [](call &c) { gl(c).glUniform1i(GLint(c.arg(0)), GLint(c.arg(1))); });
	hle.add_handler("glUniform2f", [](call &c) { gl(c).glUniform2f(GLint(c.arg(0)), c.farg(0), c.farg(1)); });
	hle.add_handler("glUniform3f", [](call &c) { gl(c).glUniform3f(GLint(c.arg(0)), c.farg(0), c.farg(1), c.farg(2)); });
	hle.add_handler("glUniform4f", [](call &c) { gl(c).glUniform4f(GLint(c.arg(0)), c.farg(0), c.farg(1), c.farg(2), c.farg(3)); });
	hle.add_handler("glUniform4fv", [](call &c) { gl(c).glUniform4fv(GLint(c.arg(0)), GLsizei(c.arg(1)), gpt<GLfloat>(c, c.arg(2))); });
	hle.add_handler("glUniformMatrix4fv", [](call &c) { gl(c).glUniformMatrix4fv(GLint(c.arg(0)), GLsizei(c.arg(1)), GLboolean(c.arg(2)), gpt<GLfloat>(c, c.arg(3))); });
	hle.add_handler("glUseProgram", [](call &c) {
		gl(c).glUseProgram(c.arg(0));
		S->program[S->host_bound.context] = c.arg(0);
	});
	hle.add_handler("glVertexAttribPointer", [](call &c) {
		// (index, size, type, normalized, stride, pointer): an offset into the bound buffer, or the game's own memory
		host_api &a = gl(c);
		GLint vbo = 0;
		a.glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
		const uint32_t p = c.arg(5);
		a.glVertexAttribPointer(c.arg(0), GLint(c.arg(1)), c.arg(2), GLboolean(c.arg(3)), GLsizei(c.arg(4)),
			vbo ? reinterpret_cast<const void *>(uintptr_t(p)) : gp(c, p));
	});
	hle.add_handler("glViewport", [](call &c) { gl(c).glViewport(GLint(c.arg(0)), GLint(c.arg(1)), GLsizei(c.arg(2)), GLsizei(c.arg(3))); });

	// ---- Vivante's direct textures
	hle.add_handler("glTexDirectVIV", [](call &c) {
		// (target, width, height, format, void **pixels): memory for the bound texture's pixels
		host_api &a = gl(c);
		GLint tex = 0;
		a.glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
		direct_texture &t = S->direct[GLuint(tex)];
		const uint32_t w = c.arg(1), h = c.arg(2), format = c.arg(3);
		if (!t.owned || t.width != w || t.height != h || t.format != format) {
			t.pixels = c.hle().alloc(direct_bytes(format, w, h) + 64, 64);
			t.owned = true;
		}
		t.width = w; t.height = h; t.format = format;
		if (c.arg(4)) c.mem().write32(c.arg(4), t.pixels);
		// its storage now: an FBO may draw into it before any picture goes up (Star Wars' playfield LCD)
		if (t.uploaded_w != w || t.uploaded_h != h) {
			GLint unpack = 0;
			a.glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
			if (unpack) a.glBindBuffer(0x88EC, 0);
			a.glTexImage2D(c.arg(0), 0, GL_RGBA, GLsizei(w), GLsizei(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
			if (unpack) a.glBindBuffer(0x88EC, GLuint(unpack));
			t.uploaded_w = w;
			t.uploaded_h = h;
		}
	});
	auto map = [](call &c) {
		// (target, width, height, format, void **logical, const GLuint *physical): the bound texture's
		// pixels are where the game keeps them
		host_api &a = gl(c);
		GLint tex = 0;
		a.glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
		direct_texture &t = S->direct[GLuint(tex)];
		uint32_t logical = 0;
		if (c.arg(4)) c.mem().read32(c.arg(4), logical);
		t.pixels = logical;
		t.width = c.arg(1); t.height = c.arg(2); t.format = c.arg(3);
		t.owned = false;
		// another texture's memory (one the game renders into): this texture is that one
		S->alias.erase(GLuint(tex));
		for (const auto &d : S->direct)
			if (d.first != GLuint(tex) && d.second.owned && d.second.pixels == logical) {
				S->alias[GLuint(tex)] = d.first;
				a.glBindTexture(c.arg(0), d.first);
				break;
			}
	};
	hle.add_handler("glTexDirectVIVMap", map);
	hle.add_handler("glTexDirectMapVIV", map);
	hle.add_handler("glTexDirectInvalidateVIV", [](call &c) { upload_direct(c, c.arg(0)); });
	return true;
}
