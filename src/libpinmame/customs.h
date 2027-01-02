// license:BSD-3-Clause

// Custom sets: a game the library runs, changed by someone else (other videos, sounds, pictures or rules on the same
// machine), which the library has no driver of its own for. Its zip says what it is, in a small text file inside
// (CUSTOMS_INFO): the set of the library's it is a version of - the base - and the size and CRC-32 of each ROM. The
// library then runs the base's machine with the custom's files, under the custom's own name, so its settings and
// scores are its own. VPMU's app writes that file when it makes the set.
//
// A custom's name is <game>_<name>.zip, where <game> is the base's part before the '_' (a table's system script knows
// the machine by it) and <name> starts with a letter, where the library's own sets have a version. A name the library
// has a driver for is never a custom: those sets keep their exact check.
//
// The file, a line each, "key=value", in any order but the first:
//   VPMU custom 1
//   base=jpark_116h               the set whose machine it runs on
//   title=Jurassic Park (...)     as lists show it
//   version=1.2                   the custom's own version, as its maker names it (may be missing)
//   date=2026-12-30               the day its software was made or packed (may be missing)
//   rom=<size> <crc> <path>       each of its ROMs, size in bytes, CRC-32 in hex, the path as it is in the zip
//   coil=<number> <name>          the manual's number of a coil by the game's name for it, from the base: only for a program
//                                 of an older kind, which has none (spike2.c)
// A key it does not know is passed over.
#pragma once

#define CUSTOMS_INFO "vpmu/custom.txt"

#ifdef __cplusplus
extern "C" {
#endif

// The custom of that name on the ROM path: its index in drivers[], where it is put when it is not there yet or its zip
// is another one by now; -1 if there is none, or it can not run (the log says why)
int customs_find(const char* name);

// Puts every custom on the ROM path in drivers[], and takes those out that are gone. Not while a game runs
void customs_scan(void);

// How many drivers are the library's own: customs follow them in drivers[]
int customs_first(void);

// The customs on the ROM path as customs_scan() found them, those that can not run too (problem says why, NULL for the
// others). The strings are valid until the next customs_scan()
typedef struct {
	const char* name;
	const char* base;
	const char* title;
	const char* version;
	const char* date;
	const char* problem;
} customs_entry;
// The coil numbers in a custom's info file, for a driver of drivers[]: how many, 0 for the library's own or when it has none.
// The strings are valid as long as the library is loaded
typedef struct {
	const char* name;
	int number;
} customs_coil;
int customs_coils(const char* driver, const customs_coil** coils);

int customs_count(void);
const customs_entry* customs_get(int index);

#ifdef __cplusplus
}
#endif
