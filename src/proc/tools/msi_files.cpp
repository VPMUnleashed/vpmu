// license:BSD-3-Clause

// A build tool (cmake/proc.cmake): files out of a Windows Installer package, read with the ROM builder's reader
// (src/vpmu-app/rombuild/msi.h). pinproc.pyd is built against Python 2.7's headers and import library, which come
// out of python.org's installer this way: nothing is installed or run.
//
//    proc_msi_files <package.msi> <folder> <path>...
//
// Each path is a file's path below the install folder ("libs/python27.lib"), or a folder's, ending in '/'
// ("include/"), for every file below it. The files go below <folder> at their paths. Exit 1 when one is missing.

#include "msi.h"

#include <cstdio>
#include <fstream>
#include <iterator>

std::string u8(const fs::path& p)
{
   const std::u8string s = p.u8string();
   return std::string(s.begin(), s.end());
}

static fs::path from_u8(std::string_view s)
{
   return fs::path(std::u8string(s.begin(), s.end()));
}

int main(int argc, char** argv)
{
   if (argc < 4)
   {
      std::fprintf(stderr, "usage: proc_msi_files <package.msi> <folder> <path>...\n");
      return 2;
   }
   try
   {
      std::ifstream in(from_u8(argv[1]), std::ios::binary);
      if (!in)
         throw rombuild::BuildError(std::string(argv[1]) + " can not be read.");
      std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      const rombuild::MsiPackage msi(std::move(bytes), u8(from_u8(argv[1]).filename()));
      const fs::path out = from_u8(argv[2]);
      std::vector<std::string> keys;
      for (int a = 3; a < argc; a++)
      {
         const std::string want = argv[a];
         const bool folder = !want.empty() && want.back() == '/';
         size_t found = 0;
         for (const rombuild::MsiFile& f : msi.files())
            if (folder ? f.path.rfind(want, 0) == 0 : f.path == want)
            {
               keys.push_back(f.key);
               found++;
            }
         if (found == 0)
            throw rombuild::BuildError(want + " is not in " + argv[1] + ".");
      }
      size_t written = 0;
      msi.extract(keys, [&](const rombuild::MsiFile& f, std::vector<uint8_t>& d) {
         if (f.path.find("..") != std::string::npos || f.path.find(':') != std::string::npos || f.path.empty() || f.path[0] == '/')
            throw rombuild::BuildError(f.path + " lies outside the install folder.");
         const fs::path to = out / from_u8(f.path);
         fs::create_directories(to.parent_path());
         std::ofstream o(to, std::ios::binary | std::ios::trunc);
         o.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
         if (!o)
            throw rombuild::BuildError(u8(to) + " can not be written.");
         written++;
      }, nullptr);
      std::printf("proc_msi_files: %zu files from %s\n", written, argv[1]);
      return 0;
   }
   catch (const std::exception& e)
   {
      std::fprintf(stderr, "proc_msi_files: %s\n", e.what());
      return 1;
   }
}
