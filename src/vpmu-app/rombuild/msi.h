// license:BSD-3-Clause

// A Windows Installer package (.msi), read for the files a set takes from it (python.org's Python 2.7): its compound
// file (MS-CFB), the database's tables that say where each file goes (File, Component, Directory, Media) and the
// cabinets embedded in it (MS-CAB; stored or MSZIP). Nothing is installed or run. The package is read in memory.
#pragma once

#include "source.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace rombuild
{

struct MsiFile
{
   std::string key;         // the File table's key: the file's name in its cabinet
   std::string path;        // where a per-user install puts it, below the install folder, '/'-separated
   std::string component;
   int64_t size = 0;
   int sequence = 0;
};

class MsiPackage
{
public:
   // Throws BuildError when it is not a package this reads. `what` names it in messages
   MsiPackage(std::vector<uint8_t> bytes, std::string what);
   const std::vector<MsiFile>& files() const { return m_files; }
   // The files asked for (by key), out of the cabinets that hold them: each handed over once, whole. Throws
   // BuildError (InvalidData) for a damaged cabinet, or one compressed in a way not read here (Quantum, LZX)
   void extract(const std::vector<std::string>& keys, const std::function<void(const MsiFile&, std::vector<uint8_t>&)>& take,
      const std::function<void()>& check) const;

private:
   struct Entry
   {
      std::string name;
      int type = 0;
      uint32_t left = 0xFFFFFFFF, right = 0xFFFFFFFF, child = 0xFFFFFFFF, start = 0;
      uint64_t size = 0;
   };
   std::vector<uint8_t> stream(const std::string& name) const;
   std::vector<uint32_t> chain(const std::vector<uint32_t>& fat, uint32_t start) const;
   using Row = std::vector<std::string>;   // a table's row: every column as text (integers in decimal, "" for null)
   std::vector<Row> table(const std::string& name, std::vector<std::string>* columns = nullptr) const;

   std::vector<uint8_t> m_b;
   std::string m_what;
   uint32_t m_sector = 512, m_mini_sector = 64, m_mini_cutoff = 4096;
   std::vector<uint32_t> m_fat, m_minifat;
   std::vector<uint8_t> m_ministream;
   std::map<std::string, Entry> m_streams;   // by decoded name
   std::vector<std::string> m_strings;       // the string pool, 1-based
   int m_strref = 2;
   std::vector<MsiFile> m_files;
   std::vector<std::pair<int, std::string>> m_media;   // last sequence, the cabinet's stream
};

} // namespace rombuild
