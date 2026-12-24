// license:BSD-3-Clause

// The Python of a program made with PyInstaller (Dutch Pinball's games ship one, for Linux or Windows): its archive,
// at the end of the program, holds the scripts it starts with, as their source, and the modules they import,
// compiled, in a PYZ archive. A set of such a game holds those as files, so that VPMU's own Python runs them: each
// script as <name>.py (its source, or from PyInstaller 3 on the marshalled code object it keeps), each module as a
// Python 2.7 .pyc (its magic number, a time of 0, the code as the archive holds it).
#pragma once

#include "source.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace rombuild
{

struct PythonFile
{
   std::string path;            // "start.py", "dp/__init__.pyc", "game/modes/rug.pyc"
   std::vector<uint8_t> data;
};

// The program's scripts (PyInstaller's own, pyi*, left out) and the modules of its PYZ archive whose top-level names
// are in `tops` (every module when it is empty). Python 2.7 programs only. Throws BuildError, naming `what`
std::vector<PythonFile> pyinstaller_python(const std::vector<uint8_t>& program, const std::set<std::string>& tops, const std::string& what);

} // namespace rombuild
