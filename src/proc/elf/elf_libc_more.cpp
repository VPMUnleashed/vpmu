// license:BSD-3-Clause

// VPMU's ELF host - more of glibc, for older programs (Pinball Brothers' pinprog and vidprog: glibc 2.30).
//
// rand_r as glibc's (its three steps of the same LCG, 31 bits), and bzero.
//
// The rest of gettext (GLib's messages: dcgettext and the plural ones, textdomain): no translations, the message
// itself, as glibc gives in the C locale. iconv between the charsets a program in the C locale meets (GLib
// converts its messages from UTF-8 to the locale's ANSI_X3.4-1968): UTF-8, ASCII and Latin-1, with //TRANSLIT and
// //IGNORE (a '?' or nothing for what the target cannot hold); any other: EINVAL, as glibc says of one it lacks.
//
// getopt and getopt_long, and their variables. A program that copies optind/optarg into itself (a COPY relocation,
// as pinprog does) reads its own copies, so these functions read and write the program's copy when it has one
// (copied_data), else ours. (Not find_symbol: it finds ours first, and the game then reads a NULL optarg.) Short options in a group (-ab), an argument
// joined or next (-ofile, -o file), optional ones ("o::"), long options exact or by a unique prefix, --name=value.
// A leading '+' in the option string, or POSIXLY_CORRECT, stops at the first non-option as GNU's does; argv is not
// reordered here in either case (GNU moves the non-options to the end), so a program that reads operands after its
// options must give them after them.

#include "elf_host.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace elf_host {

namespace {

int g_optind = 1, g_opterr = 1, g_optopt = '?';
char *g_optarg = nullptr;

struct opt_vars { int *optind, *opterr, *optopt; char **optarg; };
opt_vars &vars()
{
	static opt_vars v = [] {
		opt_vars o;
		o.optind = static_cast<int *>(copied_data("optind"));
		o.opterr = static_cast<int *>(copied_data("opterr"));
		o.optopt = static_cast<int *>(copied_data("optopt"));
		o.optarg = static_cast<char **>(copied_data("optarg"));
		if (!o.optind) o.optind = &g_optind;
		if (!o.opterr) o.opterr = &g_opterr;
		if (!o.optopt) o.optopt = &g_optopt;
		if (!o.optarg) o.optarg = &g_optarg;
		return o;
	}();
	return v;
}

// struct option, LP64: name, has_arg, flag, val (32 bytes; the same in this build)
struct loption { const char *name; int has_arg; int *flag; int val; };
static_assert(sizeof(loption) == 32, "struct option");

const char *g_next = nullptr; // the rest of a group of short options

int complain(const char *prog, const char *what, const char *opt)
{
	if (*vars().opterr) fprintf(stderr, "%s: %s '%s'\n", prog, what, opt);
	return '?';
}

int getopt_core(int argc, char *const *argv, const char *opts, const loption *longopts, int *longindex)
{
	opt_vars &v = vars();
	*v.optarg = nullptr;
	if (*v.optind == 0) { *v.optind = 1; g_next = nullptr; }
	bool colon = false;
	while (*opts == '+' || *opts == '-') opts++; // ordering: see the top; '-' (non-options as 1) is not done
	if (*opts == ':') { colon = true; opts++; }
	const char *prog = argc > 0 && argv[0] ? argv[0] : "?";

	if (!g_next || !*g_next) {
		g_next = nullptr;
		if (*v.optind >= argc) return -1;
		const char *a = argv[*v.optind];
		if (!a || a[0] != '-' || !a[1]) return -1;               // a non-option: stop
		if (a[1] == '-' && !a[2]) { ++*v.optind; return -1; }      // "--"
		if (a[1] == '-' && longopts) {
			const char *name = a + 2, *eq = strchr(name, '=');
			const size_t len = eq ? size_t(eq - name) : strlen(name);
			int found = -1, matches = 0;
			for (int i = 0; longopts[i].name; i++) {
				if (strncmp(longopts[i].name, name, len)) continue;
				if (strlen(longopts[i].name) == len) { found = i; matches = 1; break; } // exact
				found = i; matches++;
			}
			++*v.optind;
			if (matches != 1) { *v.optopt = 0; return complain(prog, matches ? "ambiguous option" : "unrecognized option", a); }
			const loption &o = longopts[found];
			if (longindex) *longindex = found;
			if (eq) {
				if (!o.has_arg) { *v.optopt = o.val; return complain(prog, "option takes no argument", a); }
				*v.optarg = const_cast<char *>(eq + 1);
			} else if (o.has_arg == 1) {
				if (*v.optind >= argc) { *v.optopt = o.val; return colon ? ':' : complain(prog, "option requires an argument", a); }
				*v.optarg = argv[(*v.optind)++];
			}
			if (o.flag) { *o.flag = o.val; return 0; }
			return o.val;
		}
		g_next = a + 1;
	}

	const int c = static_cast<unsigned char>(*g_next++);
	const char *spec = c == ':' ? nullptr : strchr(opts, c);
	const bool last = !*g_next;
	if (!spec) {
		*v.optopt = c;
		if (last) { ++*v.optind; g_next = nullptr; }
		if (*v.opterr && !colon) fprintf(stderr, "%s: invalid option -- '%c'\n", prog, c);
		return '?';
	}
	if (spec[1] != ':') {
		if (last) { ++*v.optind; g_next = nullptr; }
		return c;
	}
	// it takes an argument: the rest of this word, else (unless optional) the next word
	if (!last) { *v.optarg = const_cast<char *>(g_next); ++*v.optind; g_next = nullptr; return c; }
	++*v.optind;
	g_next = nullptr;
	if (spec[2] == ':') return c; // optional, none given
	if (*v.optind >= argc) {
		*v.optopt = c;
		if (colon) return ':';
		if (*v.opterr) fprintf(stderr, "%s: option requires an argument -- '%c'\n", prog, c);
		return '?';
	}
	*v.optarg = argv[(*v.optind)++];
	return c;
}

// a game locks its memory against paging (mlockall(MCL_CURRENT | MCL_FUTURE)): nothing to do here
int l_mlockall(int) { return 0; }
int l_munlockall() { return 0; }

// glibc's rand_r: a seed of the caller's, three rounds of its LCG for 31 bits
int l_rand_r(unsigned *seed)
{
	unsigned next = *seed;
	int result;
	next *= 1103515245; next += 12345;
	result = int((next / 65536) % 2048);
	next *= 1103515245; next += 12345;
	result <<= 10; result ^= int((next / 65536) % 1024);
	next *= 1103515245; next += 12345;
	result <<= 10; result ^= int((next / 65536) % 1024);
	*seed = next;
	return result;
}
void l_bzero(void *p, size_t n) { memset(p, 0, n); }

// prctl: a thread's name (PR_SET_NAME 15, PR_GET_NAME 16) and the like: nothing to do
int l_prctl(int option, uint64_t a2, uint64_t, uint64_t, uint64_t)
{
	if (option == 16 && a2) { memcpy(reinterpret_cast<char *>(a2), "vpmu", 5); }
	return 0;
}

// gettext: no translations
const char *l_dcgettext(const char *, const char *m, int) { return m; }
const char *l_ngettext(const char *m, const char *plural, unsigned long n) { return n == 1 ? m : plural; }
const char *l_dngettext(const char *, const char *m, const char *plural, unsigned long n) { return n == 1 ? m : plural; }
const char *l_dcngettext(const char *, const char *m, const char *plural, unsigned long n, int) { return n == 1 ? m : plural; }
const char *l_textdomain(const char *d)
{
	static std::string current = "messages";
	if (d && *d) current = d;
	return current.c_str();
}

// iconv: UTF-8, ASCII, Latin-1
enum class cs { utf8, ascii, latin1 };
struct conv { uint32_t magic; cs from, to; bool translit, ignore; };
constexpr uint32_t k_conv_magic = 0x49434f4e;   // "ICON"
bool charset(const char *name, cs &c, bool &translit, bool &ignore)
{
	std::string n;
	const char *slash = strstr(name, "//");
	for (const char *p = name; *p && p != slash; p++) if (*p != '-' && *p != '_') n += char(toupper(uint8_t(*p)));
	if (slash) { translit = strstr(slash, "TRANSLIT") != nullptr; ignore = strstr(slash, "IGNORE") != nullptr; }
	if (n == "UTF8") c = cs::utf8;
	else if (n == "ASCII" || n == "USASCII" || n == "ANSIX3.41968" || n == "646" || n == "C" || n == "POSIX") c = cs::ascii;
	else if (n == "ISO88591" || n == "LATIN1" || n == "L1" || n == "ISO885915") c = cs::latin1;
	else return false;
	return true;
}
void *l_iconv_open(const char *to, const char *from)
{
	conv *c = new conv { k_conv_magic, cs::utf8, cs::utf8, false, false };
	bool t2 = false, i2 = false, t1 = false, i1 = false;
	if (!to || !from || !charset(to, c->to, t2, i2) || !charset(from, c->from, t1, i1)) {
		delete c;
		linux_errno() = L_EINVAL;
		return reinterpret_cast<void *>(intptr_t(-1));
	}
	c->translit = t2;
	c->ignore = i2;
	return c;
}
int l_iconv_close(void *h)
{
	conv *c = static_cast<conv *>(h);
	if (!c || c == reinterpret_cast<void *>(intptr_t(-1)) || c->magic != k_conv_magic) return fail(L_EBADF);
	c->magic = 0;
	delete c;
	return 0;
}
size_t l_iconv(void *h, char **in, size_t *in_left, char **out, size_t *out_left)
{
	conv *c = static_cast<conv *>(h);
	if (!c || c == reinterpret_cast<void *>(intptr_t(-1)) || c->magic != k_conv_magic) { linux_errno() = L_EBADF; return size_t(-1); }
	if (!in || !*in) return 0;   // a reset: no state kept
	size_t inexact = 0;
	while (*in_left) {
		const uint8_t *p = reinterpret_cast<const uint8_t *>(*in);
		uint32_t cp;
		size_t used = 1;
		if (c->from != cs::utf8) {
			cp = p[0];
			if (c->from == cs::ascii && cp > 0x7f) { linux_errno() = L_EILSEQ; return size_t(-1); }
		} else {
			if (p[0] < 0x80) cp = p[0];
			else {
				used = p[0] >= 0xf0 ? 4 : p[0] >= 0xe0 ? 3 : p[0] >= 0xc0 ? 2 : 0;
				if (!used || p[0] >= 0xf8) { linux_errno() = L_EILSEQ; return size_t(-1); }
				if (*in_left < used) { linux_errno() = L_EINVAL; return size_t(-1); }   // ends inside a character
				cp = p[0] & (0x7f >> used);
				for (size_t i = 1; i < used; i++) {
					if ((p[i] & 0xc0) != 0x80) { linux_errno() = L_EILSEQ; return size_t(-1); }
					cp = (cp << 6) | (p[i] & 0x3f);
				}
			}
		}
		uint8_t buf[4];
		size_t n = 0;
		if (c->to == cs::utf8) {
			if (cp < 0x80) buf[n++] = uint8_t(cp);
			else if (cp < 0x800) { buf[n++] = uint8_t(0xc0 | (cp >> 6)); buf[n++] = uint8_t(0x80 | (cp & 0x3f)); }
			else if (cp < 0x10000) { buf[n++] = uint8_t(0xe0 | (cp >> 12)); buf[n++] = uint8_t(0x80 | ((cp >> 6) & 0x3f)); buf[n++] = uint8_t(0x80 | (cp & 0x3f)); }
			else { buf[n++] = uint8_t(0xf0 | (cp >> 18)); buf[n++] = uint8_t(0x80 | ((cp >> 12) & 0x3f)); buf[n++] = uint8_t(0x80 | ((cp >> 6) & 0x3f)); buf[n++] = uint8_t(0x80 | (cp & 0x3f)); }
		} else if (cp <= (c->to == cs::ascii ? 0x7fu : 0xffu)) buf[n++] = uint8_t(cp);
		else if (c->translit) { buf[n++] = '?'; inexact++; }
		else if (c->ignore) inexact++;
		else { linux_errno() = L_EILSEQ; return size_t(-1); }
		if (n > *out_left) { linux_errno() = L_E2BIG; return size_t(-1); }
		memcpy(*out, buf, n);
		*out += n;
		*out_left -= n;
		*in += used;
		*in_left -= used;
	}
	return inexact;
}

int l_getopt(int argc, char *const *argv, const char *opts) { return getopt_core(argc, argv, opts, nullptr, nullptr); }
int l_getopt_long(int argc, char *const *argv, const char *opts, const loption *lo, int *li) { return getopt_core(argc, argv, opts, lo, li); }

} // namespace

void register_more()
{
	static const data_entry data[] = {
		{ "optind", &g_optind, sizeof g_optind }, { "opterr", &g_opterr, sizeof g_opterr },
		{ "optopt", &g_optopt, sizeof g_optopt }, { "optarg", &g_optarg, sizeof g_optarg },
	};
	provide_data("libc.so.6", data, sizeof data / sizeof data[0]);
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("getopt", l_getopt, "i:ipp"),
		S("getopt_long", l_getopt_long, "i:ipppp"),
		S("mlockall", l_mlockall, "i:i"),
		S("munlockall", l_munlockall, "i:"),
		S("rand_r", l_rand_r, "i:p"),
		S("bzero", l_bzero, "v:pi"),
		S("prctl", l_prctl, "i:iiiii"),
		S("dcgettext", l_dcgettext, "p:ppi"),
		S("ngettext", l_ngettext, "p:ppi"),
		S("dngettext", l_dngettext, "p:pppi"),
		S("dcngettext", l_dcngettext, "p:pppii"),
		S("textdomain", l_textdomain, "p:p"),
		S("iconv_open", l_iconv_open, "p:pp"),
		S("iconv", l_iconv, "i:ppppp"),
		S("iconv_close", l_iconv_close, "i:p"),
	};
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
