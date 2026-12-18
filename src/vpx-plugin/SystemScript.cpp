// license:GPLv3+

#include "SystemScript.h"

#include "vpmu_system_scripts.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string_view>
#include <system_error>
#include <vector>

namespace PinMAME {

using namespace std::string_literals;
using namespace std::string_view_literals;

static std::string Lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   return s;
}

static const EmbeddedScripts::Script* Find(const std::string& system)
{
   for (const EmbeddedScripts::Script* s = EmbeddedScripts::scripts; s->system; s++)
      if (system == s->system)
         return s;
   return nullptr;
}

std::string SystemScriptFor(const std::string& sourceFile)
{
   // By the driver, not the manufacturer: a library with all of PinMAME's games has Stern's Whitestar, SAM and
   // Spike 1 games too. spike2.c holds every Spike 2 game (the modified cards made for it too), cgcpf.c Chicago
   // Gaming's own board (Pulp Fiction)
   const std::string file = Lower(sourceFile);
   if (file == "spike2.c"sv)
      return "spike2";
   if (file == "cgcpf.c"sv)
      return "cgc";
   return {};
}

std::string SystemScriptFile(const std::string& system)
{
   const EmbeddedScripts::Script* s = Find(system);
   return s ? s->file : "";
}

std::string SystemScriptContribution(const std::string& system)
{
   const EmbeddedScripts::Script* s = Find(system);
   if (s == nullptr)
      return {};

   // The script goes in as VBScript text that ExecuteGlobal runs, as controller.vbs's LoadVBSFiles runs a system
   // script it reads: a line of it at a time, with its quotes doubled. Then it is only read when the table has no
   // system script yet: one loaded twice stops VBScript with "Name redefined" (its Consts and Classes)
   std::string out;
   out.reserve(s->size * 2 + 4096);
   out += "' VPMU: "s + s->file + ", built into the plugin, added when the table named its game\n"
      // VPX's core.vbs, which a system script loads, has vpmInit. GetRef, as Eval of a name the script does not
      // have yet would make it a variable, and core.vbs's Const of that name then stops VBScript
      "Private Function VPMUHasSystemScript()\n"
      "\tDim r\n"
      "\tOn Error Resume Next\n"
      "\tSet r = GetRef(\"vpmInit\")\n"
      "\tVPMUHasSystemScript = (Err.Number = 0)\n"
      "\tErr.Clear\n"
      "End Function\n"
      "Private Sub VPMUAddSystemScript()\n"
      "\tDim t, c\n"
      "\tOn Error Resume Next\n"
      "\tSet c = Controller\n"
      "\tOn Error Goto 0\n"
      "\tt = \"\"\n";
   const std::string_view text(reinterpret_cast<const char*>(s->data), s->size);
   size_t pos = 0;
   while (pos < text.size())
   {
      size_t end = text.find('\n', pos);
      if (end == std::string_view::npos)
         end = text.size();
      std::string_view line = text.substr(pos, end - pos);
      if (!line.empty() && line.back() == '\r')
         line.remove_suffix(1);
      out += "\tt = t & \"";
      for (const char ch : line)
      {
         if (ch == '"')
            out += "\"\"";
         else
            out += ch;
      }
      out += "\" & vbLf\n";
      pos = end + 1;
   }
   out += "\tExecuteGlobal t\n"
      // core.vbs declares Controller again: VBScript keeps its object, an engine that drops it gets it back
      "\tOn Error Resume Next\n"
      "\tIf Not IsObject(Controller) And IsObject(c) Then Set Controller = c\n"
      // the rest of controller.vbs's LoadVPMALT, which a table that names its game to VPMU does not call: the
      // table's options, then B2S.Server beside VPMU for the backglass and DOF (when the table loaded
      // controller.vbs and B2S is not switched off). Its LoadVPinMAME would make another controller: the table's
      // one is kept
      "\tExecuteGlobal \"Sub LoadVPinMAME(VPMver, VBSfile, VBSver) : End Sub\"\n"
      "\tErr.Clear\n"
      "\tInitializeOptions\n"
      "\tErr.Clear\n"
      "\tLoadController \"VPMALT\", \"\", \"\", 0\n"
      "\tOn Error Goto 0\n"
      "End Sub\n"
      "If Not VPMUHasSystemScript() Then VPMUAddSystemScript\n";
   return out;
}

std::string SystemScriptText(const std::string& system)
{
   const EmbeddedScripts::Script* s = Find(system);
   return s ? std::string(reinterpret_cast<const char*>(s->data), s->size) : std::string();
}

// A table's path as the list compares it: on Windows, letter case and the kind of slash do not matter
static std::string TableKey(std::string path)
{
#ifdef _WIN32
   std::replace(path.begin(), path.end(), '/', '\\');
   return Lower(std::move(path));
#else
   return path;
#endif
}

bool NoteTableToUpdate(const std::filesystem::path& list, const std::string& table, const std::string& file)
{
   const std::string entry = file.empty() ? std::string() : file + '\t' + table;
   std::vector<std::string> entries;
   bool listed = false;
   {
      std::ifstream in(list, std::ios::binary);
      for (std::string l; std::getline(in, l);)
      {
         if (!l.empty() && l.back() == '\r')
            l.pop_back();
         if (l.empty() || l[0] == '#')
            continue;
         const size_t tab = l.find('\t');
         if (tab != std::string::npos && TableKey(l.substr(tab + 1)) == TableKey(table))
         {
            if (l == entry)
               return true; // listed as it is
            listed = true;
            continue;
         }
         entries.push_back(l);
      }
   }
   if (entry.empty() && !listed)
      return true; // not listed, and not to be
   if (!entry.empty())
      entries.push_back(entry);
   std::error_code ec;
   if (entries.empty())
   {
      std::filesystem::remove(list, ec);
      return !ec;
   }
   const std::filesystem::path temp = std::filesystem::path(list).concat(".vpmu-new");
   {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      out << "# Tables VPMU ran that load spike2.vbs or cgc.vbs themselves, the older start of a table's script (VPMU\n"
             "# writes this file). They run, but should be updated: after loading controller.vbs, a table makes VPMU's\n"
             "# controller and names its game, Set Controller = CreateObject(\"VPMU.Controller\") : Controller.GameName = cGameName\n";
      for (const std::string& e : entries)
         out << e << '\n';
      out.flush();
      if (!out)
      {
         out.close();
         std::filesystem::remove(temp, ec);
         return false;
      }
   }
   std::filesystem::rename(temp, list, ec);
   if (ec)
   {
      std::error_code ignored;
      std::filesystem::remove(temp, ignored);
      return false;
   }
   return true;
}

}
