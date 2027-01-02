// license:BSD-3-Clause

// VPMU app: custom sets beside the games' own (rombuild/custom_set.h makes them, library.h lists them): which version of a
// game the tables play, and taking a custom away
//
// A table asks for a set by name (cGameName). alias.txt in the PinMAME folder it uses says when another one is played
// instead, "jpark_116h,jpark_dino" a line, so the table stays as it is: a table with its own pinmame folder has its own
// choice, those that share one share it
#pragma once

#include "common.h"
#include "library.h"

#include <map>
#include <string>
#include <vector>

// The PinMAME folder's aliases: what is asked for (lower case), what is played
std::map<std::string, std::string> read_aliases(const fs::path& pinmame);
// The sets of VPMU's a table for the custom's machine may ask for: all versions of its base's game and model
std::vector<std::string> sets_of_machine(const std::string& base);
// The custom played in that folder's tables for that machine, or "" for the version each table asks for (or that a line the
// user wrote has them play)
std::string version_played(const fs::path& pinmame, const std::string& base);
// Has them play `custom`, or with "" what they ask for again. The custom's lines go before the file's others, which all stay as
// they are: one the user wrote for the same set counts again without the custom. A file that can not be read is left alone
bool play_version(const fs::path& pinmame, const std::string& base, const std::string& custom, std::string& error);
// Deletes the custom's zip in each place it is, and has no table play it any more. Its settings and scores stay
bool remove_custom(const GameRow& g, std::string& error);
