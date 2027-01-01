// license:BSD-3-Clause

// A game on Godot or Unity drawn on the GPU with no window system: no X server, no compositor, no window anywhere.
//
// Godot's official build draws only with a window system (its "headless" display draws nothing). Its X11 display finds
// libX11, GLX and Vulkan with dlsym, which libspooky_host.so already answers (spooky_host_linux.c). With
// SPOOKY_HOST_SCREEN ("3286x768") it is given the functions here:
//
//   X11      a display with one screen of that size, which knows only this program's windows. A game that opens full
//            screen gets the screen's size, which is its own. No input, no other program, nothing to focus. A function
//            not named below answers 0: Godot's X11 code takes that as "none" or "not there", and so does SDL's, which
//            is the window code of Unity's player.
//   OpenGL   GLX over EGL's device platform (as VirtualGL's EGL back end): the GPU itself, the window a pbuffer.
//   Vulkan   the window's surface and swapchain are ours: images of the GPU's memory, handed out in turn and never shown.
//            Core Vulkan alone. Not VK_EXT_headless_surface: the loader lists that when any driver installed has it,
//            which need not be the one that draws.
//
// A Godot game's pictures are read inside the engine by VPMU's extension (src/fast/gd), a Unity game's at its buffer swap
// (spooky_host_linux.c, 6), both as with a window. What cannot be done here ends the game,
// with the reason on a line that starts "vpmu: ": VPMU starts it once more in a window, if there can be one, else it shows
// that line (../godot_screen_mode.h). A driver that draws on the CPU (llvmpipe, lavapipe) is such a reason, as the window
// may have the card, unless SPOOKY_HOST_SCREEN_CPU is 1: then the game draws with it, slowly.
//
// The types are written out as they lie in memory (Xlib.h, vulkan_core.h; 64-bit), so that building VPMU needs no
// graphics headers.

#define _GNU_SOURCE
#include "godot_screen.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

static void (*say)(const char *fmt, ...);
static int g_w, g_h;   // the screen
static int g_cpu;      // SPOOKY_HOST_SCREEN_CPU: a driver that draws on the CPU will do
static int g_err = STDERR_FILENO;   // the error output the game was started with: Unity's player turns its own into its log

// the game cannot draw as it should: the reason where VPMU looks for it, and the end
_Noreturn static void refuse(const char *what, const char *which)
{
	say("[screen] %s%s: the game ends", what, which);
	dprintf(g_err, "vpmu: %s%s\n", what, which);
	_exit(1);
}

static int on_cpu(const char *renderer)
{
	return strstr(renderer, "llvmpipe") || strstr(renderer, "softpipe") || strstr(renderer, "swrast") || strstr(renderer, "lavapipe");
}
static void drawn_on_cpu(const char *renderer)
{
	if (!g_cpu) refuse("no graphics card draws the game, only the CPU: ", renderer);
	say("[screen] no graphics card draws the game, only the CPU: it will be slow");
}

// ------------------------------------------------------------------------------------------------------------- X11
typedef unsigned long xid;
struct visual { void *ext; xid id; int cls; unsigned long red, green, blue; int bits, entries; };
struct visual_info { struct visual *visual; xid id; int screen, depth, cls; unsigned long red, green, blue; int entries, bits; };
struct screen {
	void *ext, *display;
	xid root;
	int width, height, mwidth, mheight, ndepths;
	void *depths;
	int root_depth;
	struct visual *root_visual;
	void *gc;
	xid cmap;
	unsigned long white, black;
	int max_maps, min_maps, backing_store, save_unders;
	long root_input_mask;
};
// Xlib's own Display is bigger; what its macros read of it (ConnectionNumber, DefaultScreen, RootWindow) is all here
struct display {
	void *ext, *p1;
	int fd, p2, major, minor;
	const char *vendor;
	xid p3, p4, p5;
	int p6;
	void *alloc;
	int byte_order, bitmap_unit, bitmap_pad, bitmap_bit_order, nformats;
	void *formats;
	int p8, release;
	void *p9, *p10;
	int qlen;
	unsigned long last_read, request;
	void *p11, *p12, *p13, *p14;
	unsigned max_request;
	void *db, *p15;
	const char *name;
	int default_screen, nscreens;
	struct screen *screens;
	unsigned long motion, p16;
	int min_keycode, max_keycode;
	char rest[4096];
};
struct window_attributes {
	int x, y, width, height, border, depth;
	struct visual *visual;
	xid root;
	int cls, bit_gravity, win_gravity, backing_store;
	unsigned long planes, pixel;
	int save_under;
	xid colormap;
	int map_installed, map_state;
	long all_masks, your_mask, no_propagate;
	int override_redirect;
	struct screen *screen;
};
// XMapEvent and XConfigureEvent begin alike; an XEvent is 24 longs
union event {
	struct { int type; unsigned long serial; int sent; void *display; xid event, window; int x, y, width, height, border; xid above; int override_redirect; } e;
	long pad[24];
};
struct cursor_image { unsigned version, size, width, height, xhot, yhot, delay; unsigned *pixels; };
#define MAP_NOTIFY 19
#define CONFIGURE_NOTIFY 22
#define TRUE_COLOR 4
#define INPUT_OUTPUT 1
#define ROOT 1UL
typedef int (*predicate)(void *, union event *, void *);

static struct visual g_visual = { NULL, 0x21, TRUE_COLOR, 0xff0000, 0xff00, 0xff, 8, 256 };
static struct screen g_screen;
static struct display g_display;

static pthread_mutex_t g_x_mu = PTHREAD_MUTEX_INITIALIZER;   // all below
#define WINDOWS 256
static struct window { int used, mapped, x, y, w, h; } g_windows[WINDOWS];   // by id - 2
#define EVENTS 256
static union event g_events[EVENTS];
static unsigned g_event_count;

static struct window *window_of(xid w) { return w >= 2 && w < 2 + WINDOWS && g_windows[w - 2].used ? &g_windows[w - 2] : NULL; }

// what the X server would tell the program of its window (under the lock; none when it does not listen)
static void tell(int type, xid w)
{
	const struct window *at = window_of(w);
	if (!at || g_event_count == EVENTS) return;
	union event *ev = &g_events[g_event_count++];
	memset(ev, 0, sizeof *ev);
	ev->e.type = type;
	ev->e.display = &g_display;
	ev->e.event = ev->e.window = w;
	if (type != CONFIGURE_NOTIFY) return;
	ev->e.x = at->x;
	ev->e.y = at->y;
	ev->e.width = at->w;
	ev->e.height = at->h;
}

static void *x_open_display(const char *name)
{
	(void)name;
	pthread_mutex_lock(&g_x_mu);
	if (!g_display.screens) {
		g_screen.display = &g_display;
		g_screen.root = ROOT;
		g_screen.width = g_w;
		g_screen.height = g_h;
		g_screen.mwidth = g_w * 254 / 960;   // 96 dots an inch
		g_screen.mheight = g_h * 254 / 960;
		g_screen.root_depth = 24;
		g_screen.root_visual = &g_visual;
		g_screen.cmap = 1;
		g_display.fd = eventfd(0, EFD_CLOEXEC);   // never readable: Godot's event thread waits on it, a ms at a time
		g_display.name = g_display.vendor = "vpmu";
		g_display.nscreens = 1;
		g_display.screens = &g_screen;
	}
	pthread_mutex_unlock(&g_x_mu);
	return &g_display;
}

static xid x_intern_atom(void *d, const char *name, int only_if_exists)
{
	static char *names[1024];
	static unsigned count;
	(void)d;
	(void)only_if_exists;
	pthread_mutex_lock(&g_x_mu);
	unsigned i = 0;
	while (i < count && strcmp(names[i], name) != 0) i++;
	if (i == count && count < 1024) names[count++] = strdup(name);
	pthread_mutex_unlock(&g_x_mu);
	return 100 + i;   // past the atoms Xlib has numbers for
}

static xid x_create_window(void *d, xid parent, int x, int y, unsigned width, unsigned height, unsigned border, int depth, unsigned cls,
	void *visual, unsigned long mask, void *attributes)
{
	(void)d; (void)parent; (void)border; (void)depth; (void)visual; (void)mask; (void)attributes;
	xid w = 0;
	pthread_mutex_lock(&g_x_mu);
	for (int i = 0; i < WINDOWS && !w; i++)
		if (!g_windows[i].used) {
			g_windows[i] = (struct window){ 1, 0, x, y, (int)width, (int)height };
			w = (xid)i + 2;
		}
	pthread_mutex_unlock(&g_x_mu);
	if (cls == INPUT_OUTPUT) say("[screen] the program's window 0x%lx: %ux%u, on no screen", w, width, height);
	return w;
}

static int x_destroy_window(void *d, xid w)
{
	(void)d;
	pthread_mutex_lock(&g_x_mu);
	struct window *at = window_of(w);
	if (at) at->used = 0;
	unsigned kept = 0;
	for (unsigned i = 0; i < g_event_count; i++)
		if (g_events[i].e.window != w) g_events[kept++] = g_events[i];
	g_event_count = kept;
	pthread_mutex_unlock(&g_x_mu);
	return 1;
}

static int map_window(xid w, int mapped)
{
	pthread_mutex_lock(&g_x_mu);
	struct window *at = window_of(w);
	if (at) at->mapped = mapped;
	if (mapped) {
		tell(MAP_NOTIFY, w);
		tell(CONFIGURE_NOTIFY, w);
	}
	pthread_mutex_unlock(&g_x_mu);
	return 1;
}
static int x_map_window(void *d, xid w) { (void)d; return map_window(w, 1); }
static int x_unmap_window(void *d, xid w) { (void)d; return map_window(w, 0); }

static int place(xid w, const int *x, const int *y, const unsigned *width, const unsigned *height)
{
	pthread_mutex_lock(&g_x_mu);
	struct window *at = window_of(w);
	if (at) {
		if (x) { at->x = *x; at->y = *y; }
		if (width) { at->w = (int)*width; at->h = (int)*height; }
		tell(CONFIGURE_NOTIFY, w);
	}
	pthread_mutex_unlock(&g_x_mu);
	return 1;
}
static int x_move_window(void *d, xid w, int x, int y) { (void)d; return place(w, &x, &y, NULL, NULL); }
static int x_resize_window(void *d, xid w, unsigned width, unsigned height) { (void)d; return place(w, NULL, NULL, &width, &height); }
static int x_move_resize_window(void *d, xid w, int x, int y, unsigned width, unsigned height) { (void)d; return place(w, &x, &y, &width, &height); }

static int x_get_window_attributes(void *d, xid w, struct window_attributes *a)
{
	(void)d;
	memset(a, 0, sizeof *a);
	a->width = g_w;
	a->height = g_h;
	a->map_state = 2;   // IsViewable
	pthread_mutex_lock(&g_x_mu);
	const struct window *at = window_of(w);
	if (at) {
		a->x = at->x;
		a->y = at->y;
		a->width = at->w;
		a->height = at->h;
		a->map_state = at->mapped ? 2 : 0;
	}
	pthread_mutex_unlock(&g_x_mu);
	a->depth = 24;
	a->visual = &g_visual;
	a->root = ROOT;
	a->cls = INPUT_OUTPUT;
	a->screen = &g_screen;
	return 1;
}

static int x_get_window_property(void *d, xid w, xid property, long offset, long length, int del, xid want, xid *type, int *format,
	unsigned long *items, unsigned long *after, unsigned char **data)
{
	(void)d; (void)w; (void)property; (void)offset; (void)length; (void)del; (void)want;
	*type = 0;
	*format = 0;
	*items = *after = 0;
	*data = NULL;
	return 0;   // Success: there is no such property
}

static int take_event(union event *to, predicate wanted, void *arg)
{
	int hit = 0;
	pthread_mutex_lock(&g_x_mu);
	for (unsigned i = 0; i < g_event_count && !hit; i++)
		if (wanted(&g_display, &g_events[i], arg)) {
			*to = g_events[i];
			g_event_count--;
			memmove(&g_events[i], &g_events[i + 1], (g_event_count - i) * sizeof g_events[0]);
			hit = 1;
		}
	pthread_mutex_unlock(&g_x_mu);
	return hit;
}
static int x_check_if_event(void *d, union event *to, predicate wanted, void *arg) { (void)d; return take_event(to, wanted, arg); }
// the one that waits: nothing else will come, so it is told of a window mapped (what Godot waits for)
static int x_if_event(void *d, union event *to, predicate wanted, void *arg)
{
	if (take_event(to, wanted, arg)) return 0;
	memset(to, 0, sizeof *to);
	to->e.type = MAP_NOTIFY;
	to->e.display = d;
	return 0;
}

// SDL's way to the events: how many there are, then one at a time
static int x_pending(void *d)
{
	(void)d;
	pthread_mutex_lock(&g_x_mu);
	const int n = (int)g_event_count;
	pthread_mutex_unlock(&g_x_mu);
	return n;
}
static int x_any(void *d, union event *ev, void *arg) { (void)d; (void)ev; (void)arg; return 1; }
static int x_next_event(void *d, union event *to)
{
	(void)d;
	if (!take_event(to, x_any, NULL)) memset(to, 0, sizeof *to);   // Xlib waits for one: none will come, so an event of no kind
	return 0;
}
static int x_peek_event(void *d, union event *to)
{
	(void)d;
	memset(to, 0, sizeof *to);
	pthread_mutex_lock(&g_x_mu);
	if (g_event_count) *to = g_events[0];
	pthread_mutex_unlock(&g_x_mu);
	return 0;
}

static int x_query_pointer(void *d, xid w, xid *root, xid *child, int *rx, int *ry, int *x, int *y, unsigned *mask)
{
	(void)d; (void)w;
	*root = ROOT;
	*child = 0;
	*rx = *ry = *x = *y = 0;
	*mask = 0;
	return 1;
}

static int x_translate_coordinates(void *d, xid from, xid to, int x, int y, int *tx, int *ty, xid *child)
{
	(void)d;
	pthread_mutex_lock(&g_x_mu);
	const struct window *a = window_of(from), *b = window_of(to);
	*tx = x + (a ? a->x : 0) - (b ? b->x : 0);
	*ty = y + (a ? a->y : 0) - (b ? b->y : 0);
	pthread_mutex_unlock(&g_x_mu);
	*child = 0;
	return 1;
}

static int x_get_input_focus(void *d, xid *w, int *revert) { (void)d; *w = 0; *revert = 0; return 1; }
static int x_query_tree(void *d, xid w, xid *root, xid *parent, xid **children, unsigned *count)
{
	(void)d; (void)w;
	*root = *parent = ROOT;
	*children = NULL;
	*count = 0;
	return 1;
}

static struct visual_info *the_visual(void)
{
	struct visual_info *v = calloc(1, sizeof *v);
	if (v) *v = (struct visual_info){ &g_visual, g_visual.id, 0, 24, TRUE_COLOR, g_visual.red, g_visual.green, g_visual.blue, 256, 8 };
	return v;
}
static struct visual_info *x_get_visual_info(void *d, long mask, void *like, int *count) { (void)d; (void)mask; (void)like; *count = 1; return the_visual(); }
static int x_match_visual(void *d, int screen, int depth, int cls, struct visual_info *to)
{
	(void)d; (void)screen;
	if (depth != 24 || cls != TRUE_COLOR) return 0;
	struct visual_info *v = the_visual();
	if (!v) return 0;
	*to = *v;
	free(v);
	return 1;
}
static xid x_visual_id(const struct visual *v) { return v ? v->id : 0; }

// a keyboard with no key down, and no modifiers (x_some_struct: an XModifierKeymap of none)
static int x_display_keycodes(void *d, int *least, int *most) { (void)d; *least = 8; *most = 255; return 1; }
static int x_query_keymap(void *d, char keys[32]) { (void)d; memset(keys, 0, 32); return 1; }
// a window's title as a property: an empty one
static int x_text_property(void *d, char **list, int count, int style, void *property) { (void)d; (void)list; (void)count; (void)style; memset(property, 0, 32); return 0; }

// Godot asks for XInput 2 or does not start; there is no device
static int x_query_extension(void *d, const char *name, int *opcode, int *event, int *error)
{
	(void)d;
	*opcode = 131;
	*event = *error = 0;
	return strcmp(name, "XInputExtension") == 0;
}
static void *xi_query_device(void *d, int id, int *count) { (void)d; (void)id; *count = 0; return calloc(1, 64); }
static int xrender_query_version(void *d, int *major, int *minor) { (void)d; *major = 0; *minor = 11; return 1; }

static struct cursor_image *xcursor_image_create(int width, int height)
{
	struct cursor_image *i = calloc(1, sizeof *i + 4 * (size_t)width * (size_t)height);
	if (!i) return NULL;
	i->width = (unsigned)width;
	i->height = (unsigned)height;
	i->pixels = (unsigned *)(i + 1);
	return i;
}

static int x_free(void *p) { free(p); return 1; }
static void *x_some_struct(void) { return calloc(1, 512); }   // XAllocSizeHints and the like: Godot fills them in
static char *x_empty_name(void) { return strdup(""); }
static const char *x_empty(void) { return ""; }
static struct screen *x_the_screen(void) { return &g_screen; }
static long x_one(void) { return 1; }
static long x_24(void) { return 24; }
static long x_none(void) { return 0; }

struct named { const char *name; void *fn; };
static const struct named k_x11[] = {
	{ "XOpenDisplay", x_open_display }, { "XInternAtom", x_intern_atom }, { "XCreateWindow", x_create_window },
	{ "XDestroyWindow", x_destroy_window }, { "XMapWindow", x_map_window }, { "XMapRaised", x_map_window },
	{ "XUnmapWindow", x_unmap_window }, { "XMoveWindow", x_move_window }, { "XResizeWindow", x_resize_window },
	{ "XMoveResizeWindow", x_move_resize_window }, { "XGetWindowAttributes", x_get_window_attributes },
	{ "XGetWindowProperty", x_get_window_property }, { "XCheckIfEvent", x_check_if_event }, { "XIfEvent", x_if_event },
	{ "XQueryPointer", x_query_pointer }, { "XTranslateCoordinates", x_translate_coordinates },
	{ "XGetInputFocus", x_get_input_focus }, { "XQueryTree", x_query_tree }, { "XGetVisualInfo", x_get_visual_info },
	{ "XQueryExtension", x_query_extension }, { "XIQueryDevice", xi_query_device }, { "XIFreeDeviceInfo", x_free },
	{ "XRenderQueryVersion", xrender_query_version }, { "XcursorImageCreate", xcursor_image_create },
	{ "XcursorImageDestroy", x_free }, { "XcursorGetDefaultSize", x_24 }, { "XFree", x_free },
	{ "XAllocSizeHints", x_some_struct }, { "XAllocClassHint", x_some_struct }, { "XAllocWMHints", x_some_struct },
	{ "XPending", x_pending }, { "XEventsQueued", x_pending }, { "XNextEvent", x_next_event }, { "XPeekEvent", x_peek_event },
	{ "XMatchVisualInfo", x_match_visual }, { "XVisualIDFromVisual", x_visual_id }, { "XDisplayKeycodes", x_display_keycodes },
	{ "XQueryKeymap", x_query_keymap }, { "XGetModifierMapping", x_some_struct }, { "XFreeModifiermap", x_free },
	{ "Xutf8TextListToTextProperty", x_text_property }, { "XWithdrawWindow", x_unmap_window },
	{ "XDisplayName", x_empty }, { "XDisplayString", x_empty },
	{ "XGetAtomName", x_empty_name }, { "XSetLocaleModifiers", x_empty }, { "XDefaultScreenOfDisplay", x_the_screen },
	// 1: done, or an id
	{ "XInitThreads", x_one }, { "XkbSetDetectableAutoRepeat", x_one }, { "XRootWindow", x_one }, { "XDefaultRootWindow", x_one },
	{ "XScreenCount", x_one }, { "XCreateColormap", x_one }, { "XDefaultColormap", x_one }, { "XCreatePixmap", x_one },
	{ "XCreatePixmapCursor", x_one }, { "XCreateGC", x_one }, { "XSendEvent", x_one }, { "XSync", x_one }, { "XFlush", x_one },
};

static void *named_fn(const struct named *all, size_t count, const char *name)
{
	for (size_t i = 0; i < count; i++)
		if (strcmp(all[i].name, name) == 0) return all[i].fn;
	return NULL;
}
#define NAMED(all, name) named_fn(all, sizeof all / sizeof *all, name)

// ------------------------------------------------------------------------------------------------- OpenGL: GLX over EGL
#define EGL_NONE 0x3038
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 1
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_BIT 8
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_DEPTH_SIZE 0x3025
#define EGL_STENCIL_SIZE 0x3026
#define EGL_EXTENSIONS 0x3055
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_OPENGL_API 0x30A2
#define EGL_PLATFORM_DEVICE_EXT 0x313F
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK 0x30FD   // the bits are GLX's
#define GLX_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define GLX_CONTEXT_MINOR_VERSION_ARB 0x2092
#define GLX_CONTEXT_PROFILE_MASK_ARB 0x9126
#define GLX_WIDTH 0x801D
#define GLX_HEIGHT 0x801E
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01

static struct {
	void *(*get_proc)(const char *);
	unsigned (*initialize)(void *, int *, int *);
	unsigned (*bind_api)(unsigned);
	unsigned (*choose_config)(void *, const int *, void **, int, int *);
	void *(*create_context)(void *, void *, void *, const int *);
	unsigned (*destroy_context)(void *, void *);
	void *(*create_pbuffer)(void *, void *, const int *);
	unsigned (*destroy_surface)(void *, void *);
	unsigned (*make_current)(void *, void *, void *, void *);
	int (*get_error)(void);
	void (*flush)(void);
	void *display, *config, *surface;
	int w, h;           // the pbuffer
	int device_named;
} g_egl;
static __thread xid t_drawable;     // what this thread draws into, and with
static __thread void *t_context;

#ifndef DRM_CLASS
#define DRM_CLASS "/sys/class/drm"
#endif
// which of EGL's devices is asked first. Godot, on X11, tries the graphics cards out and takes another before Intel's, which
// is mostly the processor's own; so do we, by the maker of the device's card (a PCI vendor). Last, and only when it will do,
// what draws on the CPU (EGL_MESA_device_software)
static int device_rank(const char *extensions, const char *file)
{
	if (extensions && strstr(extensions, "software")) return g_cpu ? 1 : 0;
	const char *card = file ? strrchr(file, '/') : NULL;
	char path[128];
	unsigned vendor = 0;
	if (card) {
		snprintf(path, sizeof path, DRM_CLASS "%s/device/vendor", card);
		FILE *f = fopen(path, "r");
		if (f) {
			if (fscanf(f, "%x", &vendor) != 1) vendor = 0;
			fclose(f);
		}
	}
	return vendor == 0x8086 ? 2 : 3;
}

static void egl_open(void)
{
	void *lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib) { say("[screen] OpenGL: no libEGL.so.1"); return; }
	const struct { const char *name; void *to; } all[] = {
		{ "eglGetProcAddress", &g_egl.get_proc }, { "eglInitialize", &g_egl.initialize }, { "eglBindAPI", &g_egl.bind_api },
		{ "eglChooseConfig", &g_egl.choose_config }, { "eglCreateContext", &g_egl.create_context },
		{ "eglDestroyContext", &g_egl.destroy_context }, { "eglCreatePbufferSurface", &g_egl.create_pbuffer },
		{ "eglDestroySurface", &g_egl.destroy_surface }, { "eglMakeCurrent", &g_egl.make_current }, { "eglGetError", &g_egl.get_error },
	};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		if (!(*(void **)all[i].to = dlsym(lib, all[i].name))) { say("[screen] OpenGL: EGL has no %s", all[i].name); return; }
	unsigned (*devices)(int, void **, int *);
	const char *(*device_string)(void *, int);
	void *(*platform_display)(unsigned, void *, const int *);
	*(void **)&devices = g_egl.get_proc("eglQueryDevicesEXT");
	*(void **)&device_string = g_egl.get_proc("eglQueryDeviceStringEXT");
	*(void **)&platform_display = g_egl.get_proc("eglGetPlatformDisplayEXT");
	*(void **)&g_egl.flush = g_egl.get_proc("glFlush");
	void *found[16];
	int count = 0, rank[16];
	if (!devices || !device_string || !platform_display || !devices(16, found, &count)) { say("[screen] OpenGL: EGL names no devices"); return; }
	for (int i = 0; i < count; i++) {
		const char *has = device_string(found[i], EGL_EXTENSIONS);
		rank[i] = device_rank(has, has && strstr(has, "EGL_EXT_device_drm") ? device_string(found[i], EGL_DRM_DEVICE_FILE_EXT) : NULL);
	}
	for (int now = 3; now > 0; now--) for (int i = 0; i < count; i++) {   // each rank in EGL's order
		if (rank[i] != now) continue;
		void *display = platform_display(EGL_PLATFORM_DEVICE_EXT, found[i], NULL);
		int major = 0, minor = 0, configs = 0;
		if (!display || !g_egl.initialize(display, &major, &minor)) continue;
		g_egl.bind_api(EGL_OPENGL_API);
		static const int want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8,
			EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE };
		if (!g_egl.choose_config(display, want, &g_egl.config, 1, &configs) || configs < 1) continue;
		g_egl.display = display;
		say("[screen] OpenGL: EGL %d.%d on device %d of %d", major, minor, i, count);
		return;
	}
	say("[screen] OpenGL: none of EGL's %d devices draws OpenGL%s", count, g_cpu ? "" : " on a graphics card");
}
static int egl_ready(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, egl_open);
	return g_egl.display != NULL;
}

static int glx_query_version(void *d, int *major, int *minor) { (void)d; *major = 1; *minor = 4; return egl_ready(); }
static const char *glx_extensions(void *d, int screen)
{
	(void)d; (void)screen;
	return "GLX_ARB_create_context GLX_ARB_create_context_profile GLX_ARB_get_proc_address GLX_EXT_swap_control";
}
static void need_egl(void) { if (!egl_ready()) refuse("no graphics card to draw OpenGL on without a window", ""); }
static void **glx_choose_config(void *d, int screen, const int *want, int *count)
{
	(void)d; (void)screen; (void)want;
	*count = 0;
	need_egl();
	void **one = malloc(sizeof *one);
	if (!one) return NULL;
	*one = g_egl.config;
	*count = 1;
	return one;
}
static struct visual_info *glx_visual(void *d, void *config) { (void)d; (void)config; return the_visual(); }

static void *glx_create_context(void *d, void *config, void *share, int direct, const int *asked)
{
	(void)d; (void)config; (void)direct;
	int a[8], n = 0;
	for (; asked && asked[0] && n < 6; asked += 2) {
		const int name = asked[0] == GLX_CONTEXT_MAJOR_VERSION_ARB ? EGL_CONTEXT_MAJOR_VERSION
			: asked[0] == GLX_CONTEXT_MINOR_VERSION_ARB ? EGL_CONTEXT_MINOR_VERSION
			: asked[0] == GLX_CONTEXT_PROFILE_MASK_ARB ? EGL_CONTEXT_OPENGL_PROFILE_MASK : 0;
		if (!name) continue;
		a[n++] = name;
		a[n++] = asked[1];
	}
	a[n] = EGL_NONE;
	g_egl.bind_api(EGL_OPENGL_API);
	void *context = g_egl.create_context(g_egl.display, g_egl.config, share, a);
	if (!context) {
		say("[screen] OpenGL: no context (EGL error 0x%x)", g_egl.get_error());
		refuse("the graphics driver does not give the OpenGL the game asks for", "");
	}
	return context;
}
static void *glx_create_plain_context(void *d, void *visual, void *share, int direct) { (void)visual; return glx_create_context(d, NULL, share, direct, NULL); }
static void glx_destroy_context(void *d, void *context) { (void)d; g_egl.destroy_context(g_egl.display, context); }

static void drawable_size(xid drawable, int *w, int *h)
{
	pthread_mutex_lock(&g_x_mu);
	const struct window *at = window_of(drawable);
	*w = at && at->w > 0 ? at->w : g_w;
	*h = at && at->h > 0 ? at->h : g_h;
	pthread_mutex_unlock(&g_x_mu);
}

static int glx_make_current(void *d, xid drawable, void *context)
{
	(void)d;
	g_egl.bind_api(EGL_OPENGL_API);   // each thread's own
	if (!context) {
		t_drawable = 0;
		t_context = NULL;
		return (int)g_egl.make_current(g_egl.display, NULL, NULL, NULL);
	}
	int w, h;
	drawable_size(drawable, &w, &h);
	void *old = NULL;
	if (!g_egl.surface || w != g_egl.w || h != g_egl.h) {
		const int size[] = { EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE };
		void *made = g_egl.create_pbuffer(g_egl.display, g_egl.config, size);
		if (!made) { say("[screen] OpenGL: no %dx%d pbuffer (EGL error 0x%x)", w, h, g_egl.get_error()); return 0; }
		old = g_egl.surface;
		g_egl.surface = made;
		g_egl.w = w;
		g_egl.h = h;
	}
	if (!g_egl.make_current(g_egl.display, g_egl.surface, g_egl.surface, context)) {
		say("[screen] OpenGL: the context does not take the pbuffer (EGL error 0x%x)", g_egl.get_error());
		return 0;
	}
	if (old) g_egl.destroy_surface(g_egl.display, old);
	t_drawable = drawable;
	t_context = context;
	if (!g_egl.device_named) {
		g_egl.device_named = 1;
		const char *(*get_string)(unsigned);
		*(void **)&get_string = g_egl.get_proc("glGetString");
		const char *renderer = get_string ? get_string(GL_RENDERER) : NULL, *vendor = get_string ? get_string(GL_VENDOR) : NULL;
		if (renderer && on_cpu(renderer)) drawn_on_cpu(renderer);
		say("[screen] the game draws without a window, OpenGL on %s (%s)", renderer ? renderer : "?", vendor ? vendor : "?");
	}
	return 1;
}
// nothing is shown: the frame's commands go to the GPU, as a swap would send them. A window that has changed its size has
// its pbuffer change too, between two frames: a GLX window's buffers do so by themselves
static void glx_swap_buffers(void *d, xid drawable)
{
	if (g_egl.flush) g_egl.flush();
	int w, h;
	drawable_size(drawable, &w, &h);
	if (t_context && drawable == t_drawable && (w != g_egl.w || h != g_egl.h)) glx_make_current(d, drawable, t_context);
}
static xid glx_current_drawable(void) { return t_drawable; }
static void *glx_current_context(void) { return t_context; }
// the first thing SDL asks: with no for an answer Unity ends by itself, without a reason
static int glx_query_extension(void *d, int *error, int *event) { (void)d; if (error) *error = 0; if (event) *event = 0; need_egl(); return 1; }
static struct visual_info *glx_choose_visual(void *d, int screen, int *want) { (void)d; (void)screen; (void)want; need_egl(); return the_visual(); }
// the size is the pbuffer's: what is drawn into now, whatever size the window has got since
static void glx_query_drawable(void *d, xid drawable, int what, unsigned *value)
{
	(void)d; (void)drawable;
	*value = what == GLX_WIDTH ? (unsigned)g_egl.w : what == GLX_HEIGHT ? (unsigned)g_egl.h : 0;
}
static void *glx_get_proc(const char *name);

static const struct named k_glx[] = {
	{ "glXQueryVersion", glx_query_version }, { "glXQueryExtensionsString", glx_extensions }, { "glXChooseFBConfig", glx_choose_config },
	{ "glXGetVisualFromFBConfig", glx_visual }, { "glXCreateContextAttribsARB", glx_create_context },
	{ "glXDestroyContext", glx_destroy_context }, { "glXMakeCurrent", glx_make_current }, { "glXSwapBuffers", glx_swap_buffers },
	{ "glXGetCurrentDrawable", glx_current_drawable }, { "glXGetProcAddress", glx_get_proc }, { "glXGetProcAddressARB", glx_get_proc },
	{ "glXQueryExtension", glx_query_extension }, { "glXChooseVisual", glx_choose_visual }, { "glXCreateContext", glx_create_plain_context },
	{ "glXGetCurrentContext", glx_current_context }, { "glXQueryDrawable", glx_query_drawable },
	{ "glXIsDirect", x_one }, { "glXSwapIntervalEXT", x_none },
};
static void *glx_get_proc(const char *name)
{
	if (strncmp(name, "glX", 3) == 0) return NAMED(k_glx, name);
	return egl_ready() ? g_egl.get_proc(name) : NULL;
}

// ------------------------------------------------------------------------------- Vulkan: a surface and swapchain of ours
typedef uint64_t vk_handle;   // a non-dispatchable one; the others are pointers
struct vk_instance_info { int type; const void *next; uint32_t flags; const void *app; uint32_t layers; const char *const *layer_names; uint32_t extensions; const char *const *extension_names; };
struct vk_queue_info { int type; const void *next; uint32_t flags, family, count; const float *priorities; };
struct vk_device_info { int type; const void *next; uint32_t flags, queues; const struct vk_queue_info *queue; };   // its beginning
struct vk_queue_family { uint32_t flags, count, timestamp_bits, granularity[3]; };
struct vk_surface_caps { uint32_t min_images, max_images, current[2], min_size[2], max_size[2], max_layers, transforms, transform, alpha, usage; };
struct vk_format { int format, colour_space; };
struct vk_swapchain_info {
	int type;
	const void *next;
	uint32_t flags;
	vk_handle surface;
	uint32_t min_images;
	int format, colour_space;
	uint32_t width, height, layers, usage;
	int sharing;
	uint32_t families;
	const uint32_t *family;
};   // its beginning
struct vk_image_info {
	int type;
	const void *next;
	uint32_t flags;
	int image_type, format;
	uint32_t width, height, depth, mips, layers;
	int samples, tiling;
	uint32_t usage;
	int sharing;
	uint32_t families;
	const uint32_t *family;
	int layout;
};
struct vk_memory_needs { uint64_t size, alignment; uint32_t types; };
struct vk_memory_info { int type; const void *next; uint64_t size; uint32_t memory_type; };
struct vk_memory_types { uint32_t count; struct { uint32_t flags, heap; } type[32]; uint32_t heaps; struct { uint64_t size; uint32_t flags; } heap[16]; };
struct vk_submit { int type; const void *next; uint32_t waits; const vk_handle *wait; const uint32_t *wait_stage; uint32_t buffers; const void *buffer; uint32_t signals; const vk_handle *signal; };
struct vk_present { int type; const void *next; uint32_t waits; const vk_handle *wait; uint32_t swapchains; const vk_handle *swapchain; const uint32_t *image; int *results; };
struct vk_device_name { uint32_t api, driver, vendor, device; int type; char name[256]; };   // VkPhysicalDeviceProperties' beginning: 824 bytes in all
#define VK_NOT_THERE (-3)            // VK_ERROR_INITIALIZATION_FAILED
#define VK_NO_MEMORY (-2)            // VK_ERROR_OUT_OF_DEVICE_MEMORY
#define VK_TYPE_SUBMIT 4
#define VK_TYPE_MEMORY 5
#define VK_TYPE_IMAGE 14
#define VK_DEVICE_CPU 4
#define VK_QUEUE_GRAPHICS 1u
#define VK_MEMORY_DEVICE_LOCAL 1u
#define VK_STAGE_ALL_COMMANDS 0x10000u
#define VK_FORMAT_B8G8R8A8 44

typedef void (*vk_fn)(void);
static vk_fn as_fn(void *p) { return (vk_fn)p; }
static void *as_ptr(vk_fn f) { return (void *)f; }
static struct {
	vk_fn (*instance_proc)(void *, const char *);
	vk_fn (*device_proc)(void *, const char *);
	int (*create_instance)(const struct vk_instance_info *, const void *, void **);
	int (*create_device)(void *, const struct vk_device_info *, const void *, void **);
	void *instance, *gpu, *device;
	uint32_t family;                 // of the device's first queue
	pthread_mutex_t queue_mu;        // a queue takes one call at a time; ours come from any of the engine's threads
	void *queue;                     // the last one the engine drew with
	int (*submit)(void *, uint32_t, const struct vk_submit *, vk_handle);
	int (*queue_idle)(void *);
	int (*device_idle)(void *);
	int (*create_image)(void *, const struct vk_image_info *, const void *, vk_handle *);
	void (*destroy_image)(void *, vk_handle, const void *);
	void (*image_needs)(void *, vk_handle, struct vk_memory_needs *);
	int (*allocate)(void *, const struct vk_memory_info *, const void *, vk_handle *);
	void (*free_memory)(void *, vk_handle, const void *);
	int (*bind_image)(void *, vk_handle, vk_handle, uint64_t);
	void (*get_queue)(void *, uint32_t, uint32_t, void **);
} g_vk = { .queue_mu = PTHREAD_MUTEX_INITIALIZER };

#define IMAGES 8
struct swapchain { uint32_t count, next; vk_handle image[IMAGES], memory[IMAGES]; };

// the engine's instance, without the X11 surface it asks for
static int vk_create_instance(const struct vk_instance_info *info, const void *alloc, void **instance)
{
	struct vk_instance_info ours = *info;
	const char **names = calloc(info->extensions + 1, sizeof *names);
	if (!names) return VK_NO_MEMORY;
	ours.extensions = 0;
	for (uint32_t i = 0; i < info->extensions; i++)
		if (strcmp(info->extension_names[i], "VK_KHR_xlib_surface") != 0) names[ours.extensions++] = info->extension_names[i];
	ours.extension_names = names;
	const int r = g_vk.create_instance(&ours, alloc, instance);
	free(names);
	if (r == 0) g_vk.instance = *instance;
	else say("[screen] Vulkan: no instance (%d)", r);
	return r;
}

static int vk_create_device(void *gpu, const struct vk_device_info *info, const void *alloc, void **device)
{
	union { struct vk_device_name is; uint64_t room[256]; } about;
	memset(&about, 0, sizeof about);
	void (*properties)(void *, void *);
	*(void **)&properties = as_ptr(g_vk.instance_proc(g_vk.instance, "vkGetPhysicalDeviceProperties"));
	if (properties) properties(gpu, &about);
	if (about.is.type == VK_DEVICE_CPU || on_cpu(about.is.name)) drawn_on_cpu(about.is.name);
	const int r = g_vk.create_device(gpu, info, alloc, device);
	if (r != 0) { say("[screen] Vulkan: %s gives no device (%d)", about.is.name, r); return r; }
	g_vk.gpu = gpu;
	g_vk.device = *device;
	g_vk.family = info->queues ? info->queue[0].family : 0;
	g_vk.queue = NULL;
	const struct { const char *name; void *to; } all[] = {
		{ "vkQueueSubmit", &g_vk.submit }, { "vkQueueWaitIdle", &g_vk.queue_idle }, { "vkDeviceWaitIdle", &g_vk.device_idle },
		{ "vkCreateImage", &g_vk.create_image }, { "vkDestroyImage", &g_vk.destroy_image },
		{ "vkGetImageMemoryRequirements", &g_vk.image_needs }, { "vkAllocateMemory", &g_vk.allocate }, { "vkFreeMemory", &g_vk.free_memory },
		{ "vkBindImageMemory", &g_vk.bind_image }, { "vkGetDeviceQueue", &g_vk.get_queue },
	};
	for (size_t i = 0; i < sizeof all / sizeof *all; i++)
		if (!(*(void **)all[i].to = as_ptr(g_vk.device_proc(*device, all[i].name)))) refuse("the graphics driver has no ", all[i].name);
	say("[screen] the game draws without a window, Vulkan on %s", about.is.name);
	return 0;
}

static int vk_create_surface(void *instance, const void *info, const void *alloc, vk_handle *surface)
{
	(void)instance; (void)info; (void)alloc;
	*surface = 1;   // never seen by the driver
	return 0;
}
static void vk_destroy_surface(void *instance, vk_handle surface, const void *alloc) { (void)instance; (void)surface; (void)alloc; }

static int vk_surface_support(void *gpu, uint32_t family, vk_handle surface, uint32_t *yes)
{
	(void)surface;
	struct vk_queue_family all[64];
	uint32_t count = 64;
	void (*families)(void *, uint32_t *, struct vk_queue_family *);
	*(void **)&families = as_ptr(g_vk.instance_proc(g_vk.instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
	*yes = 0;
	if (!families) return VK_NOT_THERE;
	families(gpu, &count, all);
	*yes = family < count && (all[family].flags & VK_QUEUE_GRAPHICS);
	return 0;
}
static int vk_surface_caps(void *gpu, vk_handle surface, struct vk_surface_caps *c)
{
	(void)gpu; (void)surface;
	// any size: the swapchain says which. Transform: identity; alpha: opaque or inherit; usage: transfers, sampled,
	// storage, colour and input attachment
	*c = (struct vk_surface_caps){ 2, IMAGES, { UINT32_MAX, UINT32_MAX }, { 1, 1 }, { 16384, 16384 }, 1, 1, 1, 1 | 8, 0x9f };
	return 0;
}
static int vk_surface_formats(void *gpu, vk_handle surface, uint32_t *count, struct vk_format *formats)
{
	(void)gpu; (void)surface;
	if (formats && *count) formats[0] = (struct vk_format){ VK_FORMAT_B8G8R8A8, 0 };
	*count = 1;
	return 0;
}
static int vk_present_modes(void *gpu, vk_handle surface, uint32_t *count, int *modes)
{
	(void)gpu; (void)surface;
	for (uint32_t i = 0; modes && i < 3 && i < *count; i++) modes[i] = (int)i;   // immediate, mailbox, FIFO: none of them waits
	if (!modes || *count > 3) *count = 3;
	return 0;
}

static int vk_queue_submit(void *queue, uint32_t count, const struct vk_submit *submits, vk_handle fence)
{
	pthread_mutex_lock(&g_vk.queue_mu);
	g_vk.queue = queue;
	const int r = g_vk.submit(queue, count, submits, fence);
	pthread_mutex_unlock(&g_vk.queue_mu);
	return r;
}
static int vk_queue_wait_idle(void *queue)
{
	pthread_mutex_lock(&g_vk.queue_mu);
	const int r = g_vk.queue_idle(queue);
	pthread_mutex_unlock(&g_vk.queue_mu);
	return r;
}
static int vk_device_wait_idle(void *device)
{
	pthread_mutex_lock(&g_vk.queue_mu);
	const int r = g_vk.device_idle(device);
	pthread_mutex_unlock(&g_vk.queue_mu);
	return r;
}

static void vk_destroy_swapchain(void *device, vk_handle handle, const void *alloc)
{
	(void)alloc;
	struct swapchain *s = (struct swapchain *)(uintptr_t)handle;
	if (!s) return;
	vk_device_wait_idle(device);
	for (uint32_t i = 0; i < IMAGES; i++) {
		if (s->image[i]) g_vk.destroy_image(device, s->image[i], NULL);
		if (s->memory[i]) g_vk.free_memory(device, s->memory[i], NULL);
	}
	free(s);
}
static int vk_create_swapchain(void *device, const struct vk_swapchain_info *info, const void *alloc, vk_handle *handle)
{
	(void)alloc;
	struct vk_memory_types types;
	memset(&types, 0, sizeof types);
	void (*memory_types)(void *, struct vk_memory_types *);
	*(void **)&memory_types = as_ptr(g_vk.instance_proc(g_vk.instance, "vkGetPhysicalDeviceMemoryProperties"));
	struct swapchain *s = calloc(1, sizeof *s);
	if (!memory_types || !s) { free(s); return VK_NO_MEMORY; }
	memory_types(g_vk.gpu, &types);
	s->count = info->min_images < 3 ? 3 : info->min_images > IMAGES ? IMAGES : info->min_images;
	int r = 0;
	for (uint32_t i = 0; i < s->count && r == 0; i++) {
		const struct vk_image_info image = { .type = VK_TYPE_IMAGE, .image_type = 1 /* 2D */, .format = info->format, .width = info->width,
			.height = info->height, .depth = 1, .mips = 1, .layers = info->layers, .samples = 1, .usage = info->usage,
			.sharing = info->sharing, .families = info->families, .family = info->family };
		r = g_vk.create_image(device, &image, NULL, &s->image[i]);
		if (r != 0) { s->image[i] = 0; break; }
		struct vk_memory_needs needs;
		g_vk.image_needs(device, s->image[i], &needs);
		uint32_t t = 0;
		while (t < types.count && !((needs.types >> t & 1) && (types.type[t].flags & VK_MEMORY_DEVICE_LOCAL))) t++;
		if (t == types.count) { r = VK_NO_MEMORY; break; }
		const struct vk_memory_info memory = { VK_TYPE_MEMORY, NULL, needs.size, t };
		r = g_vk.allocate(device, &memory, NULL, &s->memory[i]);
		if (r != 0) { s->memory[i] = 0; break; }
		r = g_vk.bind_image(device, s->image[i], s->memory[i], 0);
	}
	if (r != 0) {
		say("[screen] Vulkan: no %ux%u images to draw in (%d)", info->width, info->height, r);
		refuse("the graphics card has no room for the game's pictures", "");
	}
	say("[screen] Vulkan: %u images, %ux%u", s->count, info->width, info->height);
	*handle = (vk_handle)(uintptr_t)s;
	return 0;
}
static int vk_swapchain_images(void *device, vk_handle handle, uint32_t *count, vk_handle *images)
{
	(void)device;
	const struct swapchain *s = (const struct swapchain *)(uintptr_t)handle;
	if (images) {
		if (*count > s->count) *count = s->count;
		memcpy(images, s->image, *count * sizeof *images);
	} else *count = s->count;
	return 0;
}

// the next image: free at once, as no screen holds one. The engine waits on what it hands in, so the GPU signals that
static int vk_acquire_image(void *device, vk_handle handle, uint64_t timeout, vk_handle semaphore, vk_handle fence, uint32_t *index)
{
	(void)timeout;
	struct swapchain *s = (struct swapchain *)(uintptr_t)handle;
	const struct vk_submit submit = { .type = VK_TYPE_SUBMIT, .signals = semaphore != 0, .signal = &semaphore };
	pthread_mutex_lock(&g_vk.queue_mu);
	if (!g_vk.queue) g_vk.get_queue(device, g_vk.family, 0, &g_vk.queue);
	const int r = g_vk.submit(g_vk.queue, 1, &submit, fence);
	*index = s->next++ % s->count;
	pthread_mutex_unlock(&g_vk.queue_mu);
	return r;
}
// a finished image, shown nowhere: what it waits for is waited for, so that the engine can use it again
static int vk_queue_present(void *queue, const struct vk_present *p)
{
	int r = 0;
	for (uint32_t done = 0; done < p->waits && r == 0;) {
		static const uint32_t stages[4] = { VK_STAGE_ALL_COMMANDS, VK_STAGE_ALL_COMMANDS, VK_STAGE_ALL_COMMANDS, VK_STAGE_ALL_COMMANDS };
		const uint32_t n = p->waits - done < 4 ? p->waits - done : 4;
		const struct vk_submit submit = { .type = VK_TYPE_SUBMIT, .waits = n, .wait = p->wait + done, .wait_stage = stages };
		r = vk_queue_submit(queue, 1, &submit, 0);
		done += n;
	}
	for (uint32_t i = 0; p->results && i < p->swapchains; i++) p->results[i] = r;
	return r;
}

static vk_fn vk_device_proc(void *device, const char *name);
static vk_fn vk_instance_proc(void *instance, const char *name);
static const struct named k_vulkan[] = {
	{ "vkGetInstanceProcAddr", vk_instance_proc }, { "vkCreateXlibSurfaceKHR", vk_create_surface }, { "vkDestroySurfaceKHR", vk_destroy_surface },
	{ "vkGetPhysicalDeviceSurfaceSupportKHR", vk_surface_support }, { "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vk_surface_caps },
	{ "vkGetPhysicalDeviceSurfaceFormatsKHR", vk_surface_formats }, { "vkGetPhysicalDeviceSurfacePresentModesKHR", vk_present_modes },
	{ "vkCreateSwapchainKHR", vk_create_swapchain }, { "vkDestroySwapchainKHR", vk_destroy_swapchain },
	{ "vkGetSwapchainImagesKHR", vk_swapchain_images }, { "vkAcquireNextImageKHR", vk_acquire_image },
	{ "vkQueuePresentKHR", vk_queue_present }, { "vkQueueSubmit", vk_queue_submit }, { "vkQueueWaitIdle", vk_queue_wait_idle },
	{ "vkDeviceWaitIdle", vk_device_wait_idle },
};
static vk_fn vk_device_proc(void *device, const char *name)
{
	void *ours = NAMED(k_vulkan, name);
	return ours ? as_fn(ours) : g_vk.device_proc(device, name);
}
static vk_fn vk_instance_proc(void *instance, const char *name)
{
	void *ours = NAMED(k_vulkan, name);
	if (ours) return as_fn(ours);
	const vk_fn real = g_vk.instance_proc(instance, name);
	if (!real) return NULL;
	if (strcmp(name, "vkCreateInstance") == 0) { *(void **)&g_vk.create_instance = as_ptr(real); return as_fn((void *)vk_create_instance); }
	if (strcmp(name, "vkCreateDevice") == 0) { *(void **)&g_vk.create_device = as_ptr(real); return as_fn((void *)vk_create_device); }
	if (strcmp(name, "vkGetDeviceProcAddr") == 0) { *(void **)&g_vk.device_proc = as_ptr(real); return as_fn((void *)vk_device_proc); }
	return real;
}

// ------------------------------------------------------------------------------------------------------------ the host's
int godot_screen_init(const char *size, void (*log)(const char *fmt, ...))
{
	int w = 0, h = 0;
	say = log;
	if (!size || sscanf(size, "%dx%d", &w, &h) != 2 || w < 64 || h < 64 || w > 16384 || h > 16384) return 0;
	g_w = w;
	g_h = h;
	const char *cpu = getenv("SPOOKY_HOST_SCREEN_CPU");
	g_cpu = cpu && strcmp(cpu, "1") == 0;
	unsetenv("SPOOKY_HOST_SCREEN_CPU");
	// with OpenGL Godot tries the graphics cards out in processes it forks, on X11, unless this says which: here
	// device_rank does
	setenv("DRI_PRIME", "0", 0);
	const int err = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
	if (err >= 0) g_err = err;
	return 1;
}

void *godot_screen_fn(const char *name, void *real)
{
	if (name[0] == 'X') {
		void *ours = NAMED(k_x11, name);
		return ours ? ours : (void *)x_none;
	}
	if (strncmp(name, "glX", 3) == 0) return glx_get_proc(name);
	if (strcmp(name, "vkGetInstanceProcAddr") == 0 && real) {
		*(void **)&g_vk.instance_proc = real;
		return (void *)vk_instance_proc;
	}
	return NULL;
}
