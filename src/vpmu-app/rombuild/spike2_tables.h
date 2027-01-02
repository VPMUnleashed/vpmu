// license:BSD-3-Clause

// The devices of a Stern Spike 2 game - its switches, coils, motors and lamps, where each is wired and the manual's
// number for it - read out of its program without running it. A custom set runs on the machine of a set VPMU has, so
// its program must know the same devices: these are what the two are compared by
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rombuild
{

struct Spike2Device
{
   char kind = 0;        // 's' switch, 'c' coil, 'm' motor (stepper), 'l' lamp
   int board = 0;        // its node board and its place on it
   int position = 0;
   int number = 0;       // the manual's, which a table uses; 0: the program has none for it
   std::string name;     // the game's own
};

// The program's devices (`elf`: the whole "game" file), in the order kind, board, position, number. Empty: no Spike 2
// game's program, or one whose tables are not found. By src/spike2/spike2_devices.cpp's rules (find_tables,
// load_device_table), which the library answers a running game by
std::vector<Spike2Device> spike2_devices_of(const std::vector<uint8_t>& elf);

// The devices of the sets VPMU has, by the set's name: spike2_devices.txt, which the build embeds. Made by
// vpmu_rombuild_tests --spike2-devices (tests/rombuild_tests.cpp)
//    set <name> <name>...                            the sets these devices are of
//    <kind> <board> <position> <number> <name>       a device each; a lamp has no name there
std::string_view known_spike2_devices();
std::string spike2_devices_text(const std::vector<Spike2Device>& devices);
std::map<std::string, std::vector<Spike2Device>> read_spike2_devices(std::string_view text);

// What a table made for the base would miss or find elsewhere with the other program. `differ`: the switches, coils and
// motors that are not the same, and the lamps whose numbers are not, one a line in plain words. A number only one of the
// two has is no difference (older programs have none for the coils: the library gives them the base's), nor a name
std::vector<std::string> spike2_devices_differ(const std::vector<Spike2Device>& base, const std::vector<Spike2Device>& other);

} // namespace rombuild
