// license:BSD-3-Clause

#include "pyinstaller.h"

#include "zlib.h"

#include <cstring>
#include <map>

namespace rombuild
{

namespace
{

// PyInstaller's archive ends with its cookie: the magic, then (big-endian) the archive's length, its table's place and
// length, the Python version (27), and - from PyInstaller 2.1 on - 64 bytes of the Python library's name
const uint8_t k_cookie[8] = { 'M', 'E', 'I', 014, 013, 012, 013, 016 };
const size_t k_cookie_old = 24, k_cookie_new = 88;

uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

std::vector<uint8_t> inflate_all(const uint8_t* data, size_t n, size_t hint, const std::string& what)
{
   std::vector<uint8_t> out(hint ? hint : n * 4 + 64);
   z_stream z {};
   if (inflateInit(&z) != Z_OK)
      throw BuildError("zlib could not start.");
   z.next_in = const_cast<Bytef*>(data);
   z.avail_in = static_cast<uInt>(n);
   int r = Z_OK;
   while (r == Z_OK)
   {
      if (z.total_out == out.size())
         out.resize(out.size() * 2);
      z.next_out = out.data() + z.total_out;
      z.avail_out = static_cast<uInt>(out.size() - z.total_out);
      r = inflate(&z, Z_NO_FLUSH);
      if (r == Z_BUF_ERROR && z.avail_out)
         break;
   }
   out.resize(z.total_out);
   inflateEnd(&z);
   if (r != Z_STREAM_END)
      throw BuildError(what + ": a packed part of its Python does not unpack (zlib " + std::to_string(r) + ").");
   return out;
}

// The little of Python 2.7's marshal format a PYZ archive's table is written in: None, True, False, ints, longs (a
// program built on Windows: Python 2's file positions are longs there), strings (interned ones, and references to
// them), tuples, lists and dicts
struct Value
{
   enum Kind { none, boolean, integer, string, tuple, dict } kind = none;
   int64_t i = 0;
   std::string s;
   std::vector<Value> items;   // a tuple's or list's; a dict's as key, value, key, value...
};

class Marshal
{
public:
   Marshal(const uint8_t* p, size_t n, const std::string& what) : m_p(p), m_n(n), m_what(what) {}

   Value read(int depth = 0)
   {
      if (depth > 16)
         bad();
      const char type = static_cast<char>(byte());
      Value v;
      switch (type)
      {
      case 'N': return v;
      case 'T': v.kind = Value::boolean; v.i = 1; return v;
      case 'F': v.kind = Value::boolean; return v;
      case 'i': v.kind = Value::integer; v.i = static_cast<int32_t>(u32()); return v;
      case 'I':
      {
         v.kind = Value::integer;
         const uint64_t lo = u32(), hi = u32();
         v.i = static_cast<int64_t>(lo | (hi << 32));
         return v;
      }
      case 'l':   // a long: its count of 15-bit digits (negative for a negative number), then each, low first, in 16 bits
      {
         v.kind = Value::integer;
         const int32_t n = static_cast<int32_t>(u32());
         const uint32_t digits = n < 0 ? 0u - static_cast<uint32_t>(n) : static_cast<uint32_t>(n);
         if (digits > 4)
            bad();   // past 60 bits: no place or length in an archive
         uint64_t x = 0;
         for (uint32_t d = 0; d < digits; d++)
         {
            need(2);
            const uint32_t digit = uint32_t(m_p[m_at]) | (uint32_t(m_p[m_at + 1]) << 8);
            m_at += 2;
            if (digit >= 0x8000)
               bad();
            x |= uint64_t(digit) << (15 * d);
         }
         v.i = n < 0 ? -static_cast<int64_t>(x) : static_cast<int64_t>(x);
         return v;
      }
      case 's': case 't': case 'u':
      {
         v.kind = Value::string;
         const uint32_t n = u32();
         need(n);
         v.s.assign(reinterpret_cast<const char*>(m_p + m_at), n);
         m_at += n;
         if (type == 't')
            m_interned.push_back(v.s);
         return v;
      }
      case 'R':
      {
         const uint32_t k = u32();
         if (k >= m_interned.size())
            bad();
         v.kind = Value::string;
         v.s = m_interned[k];
         return v;
      }
      case '(': case '[':
      {
         v.kind = Value::tuple;
         const uint32_t n = u32();
         if (n > m_n)
            bad();
         for (uint32_t k = 0; k < n; k++)
            v.items.push_back(read(depth + 1));
         return v;
      }
      case '{':
         v.kind = Value::dict;
         for (;;)
         {
            need(1);
            if (m_p[m_at] == '0')
            {
               m_at++;
               return v;
            }
            v.items.push_back(read(depth + 1));
            v.items.push_back(read(depth + 1));
         }
      default:
         bad();
      }
      return v;
   }

private:
   void need(size_t n) const
   {
      if (m_at + n > m_n)
         bad();
   }
   uint8_t byte()
   {
      need(1);
      return m_p[m_at++];
   }
   uint32_t u32()
   {
      need(4);
      const uint32_t v = le32(m_p + m_at);
      m_at += 4;
      return v;
   }
   [[noreturn]] void bad() const { throw BuildError(m_what + ": the table of its Python's modules can not be read."); }

   const uint8_t* m_p;
   size_t m_n, m_at = 0;
   std::string m_what;
   std::vector<std::string> m_interned;
};

// Python 2.7's .pyc: its magic number and a time of 0, before the code
const uint8_t k_pyc27[8] = { 0x03, 0xf3, 0x0d, 0x0a, 0, 0, 0, 0 };

} // namespace

std::vector<PythonFile> pyinstaller_python(const std::vector<uint8_t>& program, const std::set<std::string>& tops, const std::string& what)
{
   const auto bad = [&what](const std::string& why) { return BuildError(what + " is not a PyInstaller program VPMU reads: " + why + "."); };
   size_t at = std::string::npos;
   for (size_t k = program.size() >= k_cookie_old ? program.size() - k_cookie_old + 1 : 0; k-- > 0;)
      if (std::memcmp(program.data() + k, k_cookie, sizeof k_cookie) == 0)
      {
         at = k;
         break;
      }
   if (at == std::string::npos)
      throw bad("no PyInstaller archive at its end");
   const size_t cookie = program.size() - at >= k_cookie_new ? k_cookie_new : k_cookie_old;
   const uint32_t length = be32(&program[at + 8]), toc = be32(&program[at + 12]), toc_length = be32(&program[at + 16]),
                  python = be32(&program[at + 20]);
   if (python != 27)
      throw bad("its Python is version " + std::to_string(python) + ", not 2.7");
   if (length > at + cookie || toc + uint64_t(toc_length) > length)
      throw bad("its archive's lengths do not agree");
   const size_t start = at + cookie - length;

   std::vector<PythonFile> files;
   std::map<std::string, size_t> seen;
   const auto add = [&files, &seen, &what](std::string path, std::vector<uint8_t> data) {
      if (seen.count(path))
         throw BuildError(what + " holds " + path + " twice.");
      seen[path] = files.size();
      files.push_back({ std::move(path), std::move(data) });
   };
   for (size_t p = start + toc, end = start + toc + toc_length; p < end;)
   {
      if (p + 18 > end)
         throw bad("its archive's table is cut short");
      const uint32_t entry = be32(&program[p]), pos = be32(&program[p + 4]), packed = be32(&program[p + 8]), size = be32(&program[p + 12]);
      const uint8_t compressed = program[p + 16];
      const char type = static_cast<char>(program[p + 17]);
      if (entry < 18 || p + entry > end || pos + uint64_t(packed) > length)
         throw bad("its archive's table is damaged");
      std::string name(reinterpret_cast<const char*>(&program[p + 18]), entry - 18);
      name.resize(std::strlen(name.c_str()));
      p += entry;
      if (type != 's' && type != 'z')
         continue;   // the program's own libraries, PyInstaller's bootstrap modules: not Python a set needs
      const uint8_t* raw = &program[start + pos];
      std::vector<uint8_t> data = compressed ? inflate_all(raw, packed, size, what) : std::vector<uint8_t>(raw, raw + packed);
      if (type == 's')
      {
         if (name.rfind("pyi", 0) == 0)
            continue;   // PyInstaller's own scripts (pyiboot01_bootstrap, pyi_rth_*): they start a frozen program only
         // PyInstaller 2 keeps a script as its source, which it ends with a NUL that Python does not compile; 3 on
         // as a marshalled code object (VPMU's host runs either), which may end with a 0 that belongs to it. Source
         // holds no NUL; a code object starts with 'c' and a NUL in its first fields
         const bool compiled = data.size() >= 17 && data[0] == 'c' && std::memchr(data.data(), 0, 17) != nullptr;
         while (!compiled && !data.empty() && data.back() == 0)
            data.pop_back();
         add(name + ".py", std::move(data));
         continue;
      }
      // a PYZ: "PYZ\0", the Python's magic number, the place of its table (big-endian), the table (marshal): the
      // modules, as {name: (is a package, place, length)} or a list of (name, (...)); each module's code, zlib-packed
      if (data.size() < 12 || std::memcmp(data.data(), "PYZ\0", 4) != 0)
         throw bad("its module archive " + name + " is not a PYZ archive");
      if (std::memcmp(data.data() + 4, k_pyc27, 4) != 0)
         throw bad("its modules are not compiled for Python 2.7");
      const uint32_t table = be32(&data[8]);
      if (table >= data.size())
         throw bad("its module archive's table lies outside it");
      Marshal reader(data.data() + table, data.size() - table, what);
      const Value t = reader.read();
      std::vector<std::pair<const Value*, const Value*>> modules;
      if (t.kind == Value::dict)
         for (size_t k = 0; k + 1 < t.items.size(); k += 2)
            modules.emplace_back(&t.items[k], &t.items[k + 1]);
      else if (t.kind == Value::tuple)
         for (const Value& e : t.items)
            if (e.kind == Value::tuple && e.items.size() == 2)
               modules.emplace_back(&e.items[0], &e.items[1]);
      for (const auto& [key, val] : modules)
      {
         if (key->kind != Value::string || val->kind != Value::tuple || val->items.size() != 3)
            throw bad("its module archive's table is not as PyInstaller writes it");
         const std::string& module = key->s;
         if (!tops.empty() && !tops.count(module.substr(0, module.find('.'))))
            continue;
         const bool package = val->items[0].i != 0;
         const int64_t place = val->items[1].i, packed_length = val->items[2].i;
         if (place < 0 || packed_length < 0 || uint64_t(place) + uint64_t(packed_length) > data.size())
            throw bad("its module " + module + " lies outside its archive");
         std::vector<uint8_t> code = inflate_all(data.data() + place, static_cast<size_t>(packed_length), 0, what);
         std::vector<uint8_t> pyc(k_pyc27, k_pyc27 + sizeof k_pyc27);
         pyc.insert(pyc.end(), code.begin(), code.end());
         std::string path = module;
         for (char& c : path)
            if (c == '.')
               c = '/';
         add(path + (package ? "/__init__.pyc" : ".pyc"), std::move(pyc));
      }
   }
   if (files.empty())
      throw bad("it holds no Python");
   return files;
}

} // namespace rombuild
