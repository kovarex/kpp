// irscan: what reading kpp's IR text costs a reader that does only the text's part of the work: every token
// found, every keyword and instruction name looked up in a hash table, every local value's name and every
// global's name looked up (a table per function and one per module, as a reader must to resolve them), every
// number converted, every metadata reference turned into an index. No IR is built: what a reader written for
// kpp's text would spend beside building the module (which irreplay's replay measures).
//
//   irscan [--rounds N] FILE.ll...

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
  struct Hash
  {
    size_t operator()(std::string_view s) const
    {
      // wyhash-like mixing, 8 bytes a step
      uint64_t h = 0x9E3779B97F4A7C15ull ^ s.size();
      const char* p = s.data();
      size_t n = s.size();
      while (n >= 8)
      {
        uint64_t w;
        memcpy(&w, p, 8);
        h = (h ^ w) * 0xBF58476D1CE4E5B9ull;
        h ^= h >> 31;
        p += 8;
        n -= 8;
      }
      uint64_t w = 0;
      memcpy(&w, p, n);
      h = (h ^ w) * 0x94D049BB133111EBull;
      return h ^ (h >> 29);
    }
  };

  const char* keywords[] = {
    "define", "declare", "global", "constant", "private", "internal", "linkonce_odr", "weak_odr", "external", "comdat", "any",
    "unnamed_addr", "local_unnamed_addr", "dso_local", "thread_local", "align", "section", "uwtable", "alwaysinline", "noinline",
    "nounwind", "personality", "attributes", "source_filename", "target", "datalayout", "triple", "type", "opaque", "ptr", "void",
    "i1", "i8", "i16", "i32", "i64", "i128", "float", "double", "x86_fp80", "label", "metadata", "token", "null", "undef", "poison",
    "zeroinitializer", "true", "false", "none", "to", "inbounds", "nuw", "nsw", "exact", "disjoint", "nneg", "volatile", "tail",
    "musttail", "notail", "ret", "br", "switch", "invoke", "resume", "unreachable", "cleanupret", "catchret", "catchswitch",
    "catchpad", "cleanuppad", "within", "unwind", "caller", "fneg", "add", "fadd", "sub", "fsub", "mul", "fmul", "udiv", "sdiv",
    "fdiv", "urem", "srem", "frem", "shl", "lshr", "ashr", "and", "or", "xor", "alloca", "load", "store", "getelementptr", "fence",
    "cmpxchg", "atomicrmw", "trunc", "zext", "sext", "fptoui", "fptosi", "uitofp", "sitofp", "fptrunc", "fpext", "ptrtoint",
    "inttoptr", "bitcast", "addrspacecast", "icmp", "fcmp", "phi", "select", "call", "va_arg", "extractelement", "insertelement",
    "shufflevector", "extractvalue", "insertvalue", "landingpad", "cleanup", "catch", "filter", "freeze", "eq", "ne", "ugt", "uge",
    "ult", "ule", "sgt", "sge", "slt", "sle", "oeq", "ogt", "oge", "olt", "ole", "one", "ord", "uno", "ueq", "une", "x", "distinct",
    "seq_cst", "acquire", "release", "acq_rel", "monotonic", "unordered", "syncscope", "noalias", "nocapture", "nonnull",
    "dereferenceable", "dereferenceable_or_null", "readonly", "writeonly", "readnone", "sret", "byval", "inreg", "zeroext",
    "signext", "noundef", "returned", "immarg", "noreturn", "cold", "hidden", "protected", "default", "dllimport", "dllexport",
    "externally_initialized", "appending", "common", "extern_weak", "linkonce", "weak", "available_externally", "fastcc", "ccc",
    "x86_vectorcallcc", "win64cc", "x86_64_sysvcc", "asm", "sideeffect", "inteldialect", "alignstack", "memory", "argmem", "read",
    "write", "readwrite", "inaccessiblemem", "nofree", "nosync", "willreturn", "mustprogress", "optnone", "noduplicate",
    "nocallback", "speculatable", "nnan", "ninf", "nsz", "arcp", "contract", "afn", "reassoc", "fast", "vscale", "gc", "prefix",
    "prologue", "addrspace", "partition", "no_cfi", "dso_local_equivalent", "blockaddress", "splat", "exactmatch", "largest",
    "noduplicates", "samesize", "nodeduplicate", "inrange", "elementtype", "allocalign", "allocptr", "allockind", "allocsize",
    "uninitialized", "#dbg_declare", "#dbg_value", "#dbg_assign", "#dbg_label"};

  struct Scanner
  {
    std::unordered_map<std::string_view, int, Hash> keywordTable;
    std::unordered_map<std::string_view, uint32_t, Hash> globals;
    std::unordered_map<std::string_view, uint32_t, Hash> locals;
    std::vector<uint32_t> metadata; // a reader's table of metadata by number
    uint64_t checksum = 0, tokens = 0, numbers = 0, localRefs = 0, globalRefs = 0, mdRefs = 0, words = 0;

    Scanner()
    {
      for (const char* k : keywords)
        keywordTable.emplace(k, int(keywordTable.size()));
    }

    static bool identChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$' || c == '-'; }

    // a name after % or @: quoted (with \xx escapes) or plain; returns its text (escapes left in: the
    // lookup is what is timed)
    static std::string_view name(const char*& p, const char* end)
    {
      if (*p == '"')
      {
        const char* start = ++p;
        while (p < end && *p != '"')
          ++p;
        std::string_view s(start, size_t(p - start));
        ++p;
        return s;
      }
      const char* start = p;
      while (p < end && identChar(*p))
        ++p;
      return std::string_view(start, size_t(p - start));
    }

    void scan(std::string_view text)
    {
      const char* p = text.data();
      const char* end = p + text.size();
      while (p < end)
      {
        char c = *p;
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t')
        {
          ++p;
          continue;
        }
        ++tokens;
        if (c == ';')
        {
          while (p < end && *p != '\n')
            ++p;
          continue;
        }
        if (c == '%')
        {
          ++p;
          std::string_view n = name(p, end);
          // a definition or a use: either way one look in the function's table
          auto [it, added] = locals.try_emplace(n, uint32_t(locals.size()));
          checksum += it->second;
          ++localRefs;
          continue;
        }
        if (c == '@')
        {
          ++p;
          std::string_view n = name(p, end);
          auto [it, added] = globals.try_emplace(n, uint32_t(globals.size()));
          checksum += it->second;
          ++globalRefs;
          continue;
        }
        if (c == '!')
        {
          ++p;
          if (p < end && *p >= '0' && *p <= '9')
          {
            uint64_t v = 0;
            while (p < end && *p >= '0' && *p <= '9')
              v = v * 10 + uint64_t(*p++ - '0');
            if (v >= metadata.size())
              metadata.resize(v + 1);
            checksum += metadata[v]++;
            ++mdRefs;
            continue;
          }
          // !DILocation(, !{, !"string", !dbg
          if (p < end && *p == '"')
          {
            ++p;
            while (p < end && *p != '"')
              ++p;
            ++p;
            continue;
          }
          const char* start = p;
          while (p < end && identChar(*p))
            ++p;
          std::string_view w(start, size_t(p - start));
          checksum += Hash()(w);
          continue;
        }
        if (c == '"')
        {
          ++p;
          while (p < end && *p != '"')
            ++p;
          ++p;
          continue;
        }
        if ((c >= '0' && c <= '9') || (c == '-' && p + 1 < end && p[1] >= '0' && p[1] <= '9'))
        {
          bool negative = c == '-';
          if (negative)
            ++p;
          uint64_t v = 0;
          if (p + 1 < end && p[0] == '0' && p[1] == 'x')
          {
            p += 2;
            while (p < end && ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'F') || (*p >= 'a' && *p <= 'f') || *p == 'K' || *p == 'M' || *p == 'L' || *p == 'H'))
              v = v * 16 + uint64_t(*p++ & 15);
          }
          else
          {
            while (p < end && *p >= '0' && *p <= '9')
              v = v * 10 + uint64_t(*p++ - '0');
            if (p < end && (*p == '.' || *p == 'e'))
            {
              char* after;
              double d = strtod(p - 1, &after);
              p = after;
              v += uint64_t(d);
            }
          }
          checksum += negative ? ~v : v;
          ++numbers;
          continue;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '#')
        {
          const char* start = p++;
          while (p < end && identChar(*p))
            ++p;
          std::string_view w(start, size_t(p - start));
          // a label (name:) or a field name (line:) ends with ':'
          if (p < end && *p == ':')
          {
            ++p;
            checksum += Hash()(w);
            ++words;
            continue;
          }
          auto it = keywordTable.find(w);
          if (it != keywordTable.end())
          {
            checksum += uint64_t(it->second);
            if (it->second == 0) // define: a new function's table of locals
              locals.clear();
          }
          else
            checksum += Hash()(w); // DW_TAG_..., DIFlag..., an enum's name
          ++words;
          continue;
        }
        // punctuation
        checksum += uint8_t(c);
        ++p;
      }
    }
  };

  using Clock = std::chrono::steady_clock;
}

int main(int argc, char** argv)
{
  int rounds = 1;
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i)
  {
    std::string a = argv[i];
    if (a == "--rounds" && i + 1 < argc)
      rounds = std::max(1, atoi(argv[++i]));
    else
      files.push_back(a);
  }
  double total = 0;
  size_t bytes = 0;
  uint64_t checksum = 0, tokens = 0;
  for (const std::string& file : files)
  {
    std::ifstream in(file, std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    double best = 1e30;
    for (int round = 0; round < rounds; ++round)
    {
      auto a = Clock::now();
      Scanner scanner;
      scanner.scan(text);
      double t = std::chrono::duration<double>(Clock::now() - a).count();
      best = std::min(best, t);
      if (round == 0)
      {
        checksum += scanner.checksum;
        tokens += scanner.tokens;
      }
    }
    std::string name = file.substr(file.find_last_of('/') + 1);
    printf("%-28s %9.1f MB %8.3f s\n", name.c_str(), text.size() / 1e6, best);
    total += best;
    bytes += text.size();
  }
  printf("total %.1f MB, %.3f s (%.0f MB/s), %llu tokens, checksum %llx\n", bytes / 1e6, total, bytes / 1e6 / total, (unsigned long long)tokens,
         (unsigned long long)checksum);
  return 0;
}
