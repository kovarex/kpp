// The driver: a release build's ThinLTO link, in the parts that kpp runs itself (docs/compile-speed.md, "Release builds").
//
// ThinLTO's link has a short part of its own, which reads a summary of each module and decides what each one imports, and a
// back end for each module, which optimizes the module with the functions it imports and writes its native object: nearly all of
// a release build's time. lld runs all of it in one process, and its cache runs a module's back end again as soon as any module
// that it imports anything from is another: after an edit of one function that was 25 of a 4,600 file program's 64 on average, 51
// where the edit moved the lines below it, though hardly one other module imports the edited function itself.
//
// So `kpp --thin-link` makes two links of it: lld decides what each module imports and writes that down (--thinlto-index-only), kpp
// starts a clang for each module's back end (-fthinlto-index), and lld links their objects. An object of an earlier link is taken
// where the module, its index (what lld decided for it) and what it imports are the same. What an imported function is, is
// compared in the two texts of its module (clang -S -emit-llvm of the bitcode that the object was made with and of today's): the
// function and all that its text names, the metadata with its locations, its attributes, its types, the declarations of what it
// calls. Where a part of it fails, lld makes the whole link by itself, as it did for every release build until DATE.
#include "BackEnds.hpp"
#include "../NameHash.hpp"
#include "../Parallel.hpp"
#include "../host.hpp"
#include "../source.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace driver
{
namespace
{
  constexpr uint32_t none = ~uint32_t(0);

  std::string hexOf(uint64_t number)
  {
    char text[17];
    snprintf(text, sizeof text, "%016llx", (unsigned long long)number);
    return text;
  }

  uint64_t hashOf(std::string_view bytes)
  {
    return NameHash::hash(bytes.data(), bytes.size());
  }

  // What LLVM's summaries know a definition by (its GUID): the first eight bytes of its name's MD5 (RFC 1321).
  uint64_t guidOf(std::string_view name)
  {
    static constexpr std::array<uint32_t, 64> sines = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };
    static constexpr std::array<uint8_t, 16> turns = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    std::string padded(name);
    padded += char(0x80);
    while (padded.size() % 64 != 56)
      padded += '\0';
    for (int k = 0; k < 8; ++k)
      padded += char(uint64_t(name.size()) * 8 >> (8 * k));
    std::array<uint32_t, 4> state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t at = 0; at < padded.size(); at += 64)
    {
      std::array<uint32_t, 16> words;
      for (size_t w = 0; w < 16; ++w)
        words[w] = uint32_t(uint8_t(padded[at + 4 * w])) | uint32_t(uint8_t(padded[at + 4 * w + 1])) << 8 | uint32_t(uint8_t(padded[at + 4 * w + 2])) << 16 |
                   uint32_t(uint8_t(padded[at + 4 * w + 3])) << 24;
      auto [a, b, c, d] = state;
      for (uint32_t i = 0; i < 64; ++i)
      {
        uint32_t mixed = 0, word = 0;
        switch (i / 16)
        {
        case 0: mixed = (b & c) | (~b & d), word = i; break;
        case 1: mixed = (d & b) | (~d & c), word = (5 * i + 1) % 16; break;
        case 2: mixed = b ^ c ^ d, word = (3 * i + 5) % 16; break;
        default: mixed = c ^ (b | ~d), word = 7 * i % 16; break;
        }
        mixed += a + sines[i] + words[word];
        a = d, d = c, c = b;
        const uint32_t turn = turns[i / 16 * 4 + i % 4];
        b += mixed << turn | mixed >> (32 - turn);
      }
      state[0] += a, state[1] += b, state[2] += c, state[3] += d;
    }
    return state[0] | uint64_t(state[1]) << 32;
  }

  // LLVM's bitstream (https://llvm.org/docs/BitCodeFormat.html): blocks of records, each a code and numbers (and a blob), written
  // with abbreviations that the stream itself defines.
  class BitReader
  {
  public:
    explicit BitReader(std::string_view bytes) : bytes_(bytes) {}

    // visit(block, code, numbers, blob) for each record of the blocks that enters(block) says true of; false for bytes that are no
    // such stream.
    template<typename Enters, typename Visit>
    bool read(Enters&& enters, Visit&& visit)
    {
      if (bits(32) != 0xdec04342) // ("BC", 0xC0DE)
        return false;
      while (!bad_ && at_ + 32 <= bytes_.size() * 8)
        if (bits(2) != 1 || !block(0, enters, visit))
          return false;
      return !bad_;
    }

  private:
    struct Field
    {
      enum Kind : uint8_t { Literal = 0, Fixed = 1, Vbr = 2, Array = 3, Char6 = 4, Blob = 5 } kind;
      uint64_t value;
    };
    using Abbreviation = std::vector<Field>;

    uint64_t bits(uint64_t count) // (up to 57)
    {
      if (count > 57 || at_ + count > bytes_.size() * 8)
      {
        bad_ = true;
        return 0;
      }
      uint64_t word = 0;
      memcpy(&word, bytes_.data() + at_ / 8, std::min<size_t>(8, bytes_.size() - at_ / 8));
      word = word >> at_ % 8 & ((uint64_t(1) << count) - 1);
      at_ += count;
      return word;
    }
    uint64_t vbr(uint64_t width)
    {
      uint64_t number = 0;
      for (uint64_t shift = 0; shift < 64 && width > 1; shift += width - 1)
      {
        const uint64_t piece = bits(width), more = uint64_t(1) << (width - 1);
        number |= (piece & (more - 1)) << shift;
        if (!(piece & more))
          return number;
      }
      bad_ = true;
      return 0;
    }
    void align() { at_ = (at_ + 31) / 32 * 32; }

    uint64_t field(const Field& f)
    {
      switch (f.kind)
      {
      case Field::Literal: return f.value;
      case Field::Fixed: return f.value > 32 ? (bad_ = true, 0) : bits(f.value);
      case Field::Vbr: return f.value ? vbr(f.value) : 0;
      case Field::Char6: return uint8_t("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._"[bits(6)]);
      default: bad_ = true; return 0;
      }
    }

    // A block whose ENTER_SUBBLOCK's number is read.
    template<typename Enters, typename Visit>
    bool block(int depth, Enters& enters, Visit& visit)
    {
      const uint64_t id = vbr(8), width = vbr(4);
      align();
      const uint64_t words = bits(32);
      if (bad_ || width < 2 || width > 32 || depth > 16)
        return false;
      if (id != 0 && !enters(id))
      {
        at_ += words * 32;
        return at_ <= bytes_.size() * 8;
      }
      std::vector<Abbreviation> abbreviations;
      for (const auto& [of, abbreviation] : given_)
        if (of == id)
          abbreviations.push_back(abbreviation);
      uint64_t givenTo = 0; // (BLOCKINFO, block 0, defines the abbreviations of others)
      std::vector<uint64_t> numbers;
      while (!bad_)
      {
        const uint64_t what = bits(width);
        if (what == 0)
        {
          align();
          return !bad_;
        }
        if (what == 1)
        {
          if (!block(depth + 1, enters, visit))
            return false;
          continue;
        }
        if (what == 2)
        {
          Abbreviation abbreviation;
          for (uint64_t left = vbr(5); left && !bad_; --left)
            if (bits(1))
              abbreviation.push_back({Field::Literal, vbr(8)});
            else
            {
              const uint64_t kind = bits(3);
              if (kind < 1 || kind > 5)
                return false;
              abbreviation.push_back({typename Field::Kind(kind), kind <= 2 ? vbr(5) : 0});
            }
          if (id == 0)
            given_.emplace_back(givenTo, std::move(abbreviation));
          else
            abbreviations.push_back(std::move(abbreviation));
          continue;
        }
        numbers.clear();
        std::string_view blob;
        if (what == 3)
        {
          numbers.push_back(vbr(6));
          for (uint64_t left = vbr(6); left && !bad_; --left)
            numbers.push_back(vbr(6));
        }
        else
        {
          if (what - 4 >= abbreviations.size())
            return false;
          const Abbreviation& abbreviation = abbreviations[what - 4];
          for (size_t f = 0; f < abbreviation.size() && !bad_; ++f)
            if (abbreviation[f].kind == Field::Array)
            {
              if (++f >= abbreviation.size())
                return false;
              for (uint64_t left = vbr(6); left && !bad_; --left)
                numbers.push_back(field(abbreviation[f]));
            }
            else if (abbreviation[f].kind == Field::Blob)
            {
              const uint64_t size = vbr(6);
              align();
              if (bad_ || size > bytes_.size() || at_ / 8 + size > bytes_.size())
                return false;
              blob = bytes_.substr(at_ / 8, size);
              at_ += size * 8;
              align();
            }
            else
              numbers.push_back(field(abbreviation[f]));
        }
        if (bad_ || numbers.empty())
          return false;
        const uint64_t code = numbers.front();
        numbers.erase(numbers.begin());
        if (id != 0)
          visit(id, code, numbers, blob);
        else if (code == 1 && !numbers.empty()) // (SETBID)
          givenTo = numbers[0];
      }
      return false;
    }

    std::string_view bytes_;
    uint64_t at_ = 0; // (in bits)
    bool bad_ = false;
    std::vector<std::pair<uint64_t, Abbreviation>> given_;
  };

  // What lld decided for a module: the module's index.
  struct Index
  {
    uint64_t said = 0; // (the hash of all it says, but for the hashes of the modules it imports from)
    // The definitions that the module imports, by their GUIDs, from each other module (its path).
    std::vector<std::pair<std::string, std::vector<uint64_t>>> imports;
    bool understood = false; // (one that is not, a later LLVM's: whatever another module changes can be what this one imports)
  };

  Index readIndex(const std::string& bytes, const std::string& ownPath)
  {
    Index index;
    std::vector<uint64_t> said, summaries;                               // (what it says; the numbers of its summaries' records)
    std::vector<std::pair<uint64_t, size_t>> records;                    // (of a summary's record: its code, its end in summaries)
    std::vector<std::pair<uint64_t, std::string>> paths;                 // (by the module's number)
    std::vector<std::pair<uint64_t, uint64_t>> guids, definitions;       // (a value's number and its GUID; a module's number and a value's)
    uint64_t version = 0;
    const auto all = [](uint64_t) { return true; };
    const bool read = BitReader(bytes).read(all, [&](uint64_t block, uint64_t code, const std::vector<uint64_t>& numbers, std::string_view blob)
    {
      constexpr uint64_t modulePaths = 19, summaryBlock = 20;
      if (block == modulePaths && code == 2) // (a module's hash)
        return;
      if (block == modulePaths && code == 1 && !numbers.empty())
        paths.emplace_back(numbers[0], std::string(numbers.begin() + 1, numbers.end()));
      if (block != summaryBlock)
      {
        said.insert(said.end(), {block, code, numbers.size(), hashOf(blob)});
        said.insert(said.end(), numbers.begin(), numbers.end());
        return;
      }
      summaries.insert(summaries.end(), numbers.begin(), numbers.end());
      records.emplace_back(code, summaries.size());
      switch (code)
      {
      case 4: case 5: case 6: case 8: // (a function, one with a profile, a variable, an alias: the value's number, the module's, …)
        if (numbers.size() >= 2)
          definitions.emplace_back(numbers[1], numbers[0]);
        break;
      case 10:
        version = numbers.empty() ? 0 : numbers[0];
        break;
      case 16: // (a value's number and its GUID, whole or in two halves)
        if (numbers.size() == 2)
          guids.emplace_back(numbers[0], numbers[1]);
        else if (numbers.size() == 3)
          guids.emplace_back(numbers[0], numbers[1] << 32 | numbers[2]);
        break;
      }
    });
    std::sort(guids.begin(), guids.end());
    // The numbers that stand for the values here, and the order of the records, are those of a hash table of lld's: an edit that
    // changes nothing for this module can change them. So the records are compared by the GUIDs of what they name, in no order.
    bool known = true;
    const auto guidOfValue = [&](uint64_t number)
    {
      const auto found = std::lower_bound(guids.begin(), guids.end(), std::pair(number, uint64_t(0)));
      known = known && found != guids.end() && found->first == number;
      return known ? found->second : 0;
    };
    const auto hashOfNumbers = [](const uint64_t* numbers, size_t count)
    { return hashOf(std::string_view(reinterpret_cast<const char*>(numbers), count * sizeof *numbers)); };
    std::vector<uint64_t> hashes;
    std::vector<uint64_t> record;
    for (size_t k = 0, at = 0; k < records.size() && known; at = records[k++].second)
    {
      const auto [code, end] = records[k];
      record.assign(summaries.begin() + at, summaries.begin() + end);
      const auto name = [&](size_t from, size_t to, size_t step = 1)
      {
        known = known && to <= record.size();
        for (size_t i = from; i < to && known; i += step)
          record[i] = guidOfValue(record[i]);
      };
      name(0, code == 5 || code == 6 || code == 8);
      if (code == 5) // (a function: 6 its references' number, from 9 on these, then what it calls, each with its flags)
      {
        known = known && record.size() >= 9 && record[6] <= record.size() - 9;
        const size_t calls = known ? size_t(9 + record[6]) : 0;
        name(9, calls);
        name(calls, record.size(), 2);
      }
      else if (code == 6) // (a variable: from 4 on its references)
        name(4, record.size());
      else if (code == 8) // (an alias: 3 what it stands for)
        name(3, 4);
      else if (code == 16 && !record.empty()) // (a value's number and its GUID)
        record[0] = 0;
      else if (code != 10 && code != 20) // (the version, the flags of all)
        known = false;
      record.push_back(code);
      hashes.push_back(hashOfNumbers(record.data(), record.size()));
    }
    if (known)
      std::sort(hashes.begin(), hashes.end());
    else // (one with others, that may belong to the record before or after them)
    {
      hashes = std::move(summaries);
      for (const auto& [code, end] : records)
        hashes.insert(hashes.end(), {code, end});
    }
    said.insert(said.end(), hashes.begin(), hashes.end());
    index.said = hashOfNumbers(said.data(), said.size());
    std::sort(definitions.begin(), definitions.end());
    index.understood = read && version >= 10 && version <= 14; // (LLVM 19 to 23)
    for (const auto& [number, path] : paths)
    {
      if (path == ownPath)
        continue;
      auto& [from, what] = index.imports.emplace_back(path, std::vector<uint64_t>{});
      auto it = std::lower_bound(definitions.begin(), definitions.end(), std::pair(number, uint64_t(0)));
      for (; it != definitions.end() && it->first == number; ++it)
        what.push_back(guidOfValue(it->second));
      index.understood = index.understood && known && !what.empty();
      std::sort(what.begin(), what.end());
    }
    std::sort(index.imports.begin(), index.imports.end());
    return index;
  }

  // The major version of the LLVM that wrote bitcode ("LLVM23.1.5"), 0 for another's.
  int llvmOf(const std::string& bitcode)
  {
    constexpr uint64_t identification = 13;
    std::string producer;
    const auto enters = [](uint64_t block) { return block == identification; };
    BitReader(bitcode).read(enters, [&](uint64_t, uint64_t code, const std::vector<uint64_t>& numbers, std::string_view)
    {
      if (code == 1)
        producer.assign(numbers.begin(), numbers.end());
    });
    return producer.starts_with("LLVM") ? atoi(producer.c_str() + 4) : 0;
  }

  // The names of a module's global variables, defined in it or declared, by their hashes, sorted. (Bitcode that is not understood has
  // whatever name is asked for.)
  struct Variables
  {
    std::vector<uint64_t> names;
    bool understood = false;

    bool has(uint64_t name) const { return !understood || std::binary_search(names.begin(), names.end(), name); }
  };

  Variables readVariables(const std::string& bitcode)
  {
    constexpr uint64_t module = 8, names = 23;
    std::vector<std::pair<uint64_t, uint64_t>> places; // (in the table of the names)
    std::string_view table;
    const auto enters = [](uint64_t block) { return block == module || block == names; };
    Variables variables;
    variables.understood = BitReader(bitcode).read(enters, [&](uint64_t block, uint64_t code, const std::vector<uint64_t>& numbers, std::string_view blob)
    {
      if (block == names)
        table = blob;
      else if (block == module && code == 7 && numbers.size() >= 2) // (a global variable: its name's place and length first)
        places.emplace_back(numbers[0], numbers[1]);
    });
    for (const auto& [at, size] : places)
      if (at <= table.size() && size <= table.size() - at)
        variables.names.push_back(hashOf(table.substr(at, size)));
      else
        variables.understood = false;
    std::sort(variables.names.begin(), variables.names.end());
    return variables;
  }

  // The place after a quoted text that begins at `at` (LLVM writes a quote in one as \22).
  size_t pastQuote(std::string_view text, size_t at)
  {
    const size_t end = text.find('"', at + 1);
    return end == std::string_view::npos ? text.size() : end + 1;
  }

  // The names in a text of LLVM's: @function, %"a type", $comdat, #12 (a group of attributes), !34 (a node of metadata).
  struct Names
  {
    std::string_view text;
    size_t at = 0;

    // The next name and the text between it and the one before; false at the end, with what is left.
    bool next(std::string_view& between, std::string_view& name)
    {
      static constexpr auto kinds = []
      {
        std::array<uint8_t, 256> kinds{}; // (1: a name's first character, 2: one of its others, 4: a quote)
        for (char c : std::string_view("@%$#!"))
          kinds[uint8_t(c)] |= 1;
        for (char c : std::string_view("-$._0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"))
          kinds[uint8_t(c)] |= 2;
        kinds[uint8_t('"')] |= 4;
        return kinds;
      }();
      const size_t start = at;
      for (size_t i = at; i < text.size();)
      {
        const uint8_t kind = kinds[uint8_t(text[i])];
        if (!(kind & 5))
        {
          ++i;
          continue;
        }
        if (kind & 4)
        {
          i = pastQuote(text, i);
          continue;
        }
        size_t end = i + 1;
        if (end < text.size() && text[end] == '"')
        {
          end = pastQuote(text, end);
          if (text[i] == '!') // (a string of metadata)
          {
            i = end;
            continue;
          }
        }
        else
          while (end < text.size() && kinds[uint8_t(text[end])] & 2)
            ++end;
        if (end == i + 1)
        {
          ++i;
          continue;
        }
        between = text.substr(start, i - start);
        name = text.substr(i, end - i);
        at = end;
        return true;
      }
      between = text.substr(start);
      at = text.size();
      return false;
    }
  };

  // A module's text, cut into what it defines.
  class ModuleText
  {
  public:
    enum class Kind : uint8_t { Function, Declaration, Variable, Alias, Type, Comdat, Attributes, Metadata, NamedMetadata };
    struct Entry
    {
      std::string_view text;     // (without its name where that is a number)
      std::string_view declared; // what a module that refers to it, and does not import it, takes of it
      Kind kind;
      bool local = false;    // (internal: a static variable of a function's)
      bool distinct = false; // (metadata that is itself, however equal another is)
    };

    explicit ModuleText(std::string text) : text_(std::move(text))
    {
      const std::string_view all = text_;
      for (size_t at = 0; at < all.size() && understood;)
      {
        size_t end = std::min(all.find('\n', at), all.size());
        const std::string_view line = all.substr(at, end - at);
        if (line.empty() || line[0] == ';')
          ;
        else if (line.starts_with("define "))
        {
          const size_t close = all.find("\n}\n", end);
          if (close == std::string_view::npos)
            understood = false;
          else
          {
            end = close + 2;
            add(Kind::Function, line, all.substr(at, end - at));
          }
        }
        else if (line.starts_with("declare "))
          add(Kind::Declaration, line, line);
        else if (line[0] == '@')
          add(Kind::Variable, line, line);
        else if (line[0] == '%')
          add(Kind::Type, line, line);
        else if (line[0] == '$')
          add(Kind::Comdat, line, line);
        else if (line.starts_with("attributes #"))
          add(Kind::Attributes, line, line);
        else if (line[0] == '!')
          add(line.size() > 1 && isdigit(uint8_t(line[1])) ? Kind::Metadata : Kind::NamedMetadata, line, line);
        else if (line.starts_with("source_filename ") || line.starts_with("target ") || line.starts_with("module asm "))
        {
          (head += line) += '\n';
          if (const size_t quote = line.find('"'); line[0] == 's' && quote != std::string_view::npos)
            source_ = spelled(line.substr(quote));
        }
        else
          understood = false;
        at = end + 1;
      }
      std::sort(guids_.begin(), guids_.end());
    }
    ModuleText(const ModuleText&) = delete;
    ModuleText& operator=(const ModuleText&) = delete;

    uint32_t find(std::string_view name) const
    {
      if (name.size() > 1 && (name[0] == '!' || name[0] == '#') && isdigit(uint8_t(name[1])))
      {
        const std::vector<uint32_t>& numbered = name[0] == '!' ? metadata_ : attributes_;
        const size_t number = strtoull(name.data() + 1, nullptr, 10);
        return number < numbered.size() ? numbered[number] : none;
      }
      const auto found = named_.find(name);
      return found == named_.end() ? none : found->second;
    }
    uint32_t defined(uint64_t guid) const
    {
      const auto found = std::lower_bound(guids_.begin(), guids_.end(), std::pair(guid, uint32_t(0)));
      return found != guids_.end() && found->first == guid ? found->second : none;
    }

    // An entry's line, its first, for a message.
    std::string line(const Entry& entry) const
    {
      const size_t at = size_t(entry.text.data() - text_.data()), start = text_.rfind('\n', at) + 1; // (npos + 1: the text's begin)
      return text_.substr(start, std::min<size_t>(text_.find('\n', at) - start, 200));
    }

    std::vector<Entry> entries;
    std::vector<std::pair<uint64_t, uint32_t>> variables; // (those that other modules can name, in their order: the names' hashes)
    std::vector<std::string_view> namedMetadata;
    std::string head;
    bool understood = true;

  private:
    // line: its first line, text: all of it.
    void add(Kind kind, std::string_view line, std::string_view text)
    {
      const uint32_t number = uint32_t(entries.size());
      const bool function = kind == Kind::Function || kind == Kind::Declaration;
      std::string_view between, name;
      Names names{line};
      while (names.next(between, name) && function && name[0] != '@')
        ;
      Entry entry{text, text, kind};
      if (!function)
      {
        constexpr std::string_view equals = " = ";
        if (line.substr(names.at, equals.size()) != equals)
        {
          understood = false;
          return;
        }
        entry.text = entry.declared = line.substr(names.at + equals.size());
        entry.distinct = entry.text.starts_with("distinct ");
        entry.local = isLocal(entry.text);
        if (kind == Kind::Variable && isAlias(entry.text))
          entry.kind = Kind::Alias;
      }
      else if (kind == Kind::Function)
      {
        entry.local = isLocal(line.substr(strlen("define ")));
        // (a declaration of it in another module has its attributes, not its metadata)
        for (std::string_view other; names.next(between, other);)
          if (other[0] == '!')
          {
            entry.declared = line.substr(0, size_t(other.data() - line.data()));
            break;
          }
      }
      // (a type without a name has a number, as a local value)
      if (name.size() < 2 || (function && name[0] != '@') || (kind == Kind::Type && isdigit(uint8_t(name[1]))))
      {
        understood = false;
        return;
      }
      if (kind == Kind::Metadata || kind == Kind::Attributes)
      {
        std::vector<uint32_t>& numbered = kind == Kind::Metadata ? metadata_ : attributes_;
        const size_t at = strtoull(name.data() + 1, nullptr, 10);
        if (at > text_.size())
        {
          understood = false;
          return;
        }
        if (numbered.size() <= at)
          numbered.resize(std::max(at + 1, numbered.size() * 2), none);
        numbered[at] = number;
      }
      else
        named_.emplace(name, number);
      if (kind == Kind::NamedMetadata)
        namedMetadata.push_back(name);
      if (entry.kind == Kind::Function || entry.kind == Kind::Variable || entry.kind == Kind::Alias)
      {
        std::string own = spelled(name.substr(1));
        if (own.starts_with('\1'))
          own.erase(0, 1);
        guids_.emplace_back(guidOf(entry.local ? source_ + ";" + own : own), number); // (GlobalValue::getGlobalIdentifier)
      }
      if (entry.kind == Kind::Variable && !name.starts_with("@llvm.")) // (LLVM's own lists keep their places)
        variables.emplace_back(hashOf(spelled(name.substr(1))), number);
      entries.push_back(entry);
    }

    // Whether a variable's text is an alias's: `linkonce_odr alias …`, one of its first words.
    static bool isAlias(std::string_view text)
    {
      for (size_t at = 0; at < text.size();)
      {
        const size_t end = std::min(text.find(' ', at), text.size());
        const std::string_view word = text.substr(at, end - at);
        if (word == "alias" || word == "ifunc")
          return true;
        if (word == "global" || word == "constant")
          return false;
        at = end + 1;
      }
      return false;
    }
    static bool isLocal(std::string_view text) { return text.starts_with("internal ") || text.starts_with("private "); }

    // A name as it is, of its text, which may be quoted.
    static std::string spelled(std::string_view text)
    {
      if (!text.starts_with('"'))
        return std::string(text);
      std::string name;
      for (size_t i = 1; i + 1 < text.size(); ++i)
        if (text[i] == '\\' && i + 3 < text.size() && isxdigit(uint8_t(text[i + 1])) && isxdigit(uint8_t(text[i + 2])))
        {
          name += char(strtoul(std::string(text.substr(i + 1, 2)).c_str(), nullptr, 16));
          i += 2;
        }
        else
          name += text[i];
      return name;
    }

    std::string text_, source_;
    NameViewKeyMap<uint32_t> named_;
    std::vector<uint32_t> metadata_, attributes_; // (by their numbers)
    std::vector<std::pair<uint64_t, uint32_t>> guids_;
  };

  // Two versions of a module, compared from what other modules import of it: what the texts of the definitions name, and what
  // that names in turn, each beside what the same place of the other version names.
  class Comparison
  {
  public:
    Comparison(const ModuleText& before, const ModuleText& after, const std::vector<uint64_t>& wanted) : before_(before), after_(after)
    {
      comparable_ = before.understood && after.understood && before.head == after.head && before.namedMetadata.size() == after.namedMetadata.size();
      if (!comparable_)
        return;
      for (std::string_view name : before.namedMetadata) // (another module takes all of it, with the compile unit and the module's flags)
        if (const uint32_t other = after.find(name); other != none)
          always_.push_back(pairOf(before.find(name), other, true));
        else
          comparable_ = false;
      for (uint64_t guid : wanted)
        if (const uint32_t mine = before.defined(guid), other = after.defined(guid); mine != none && other != none)
          definitions_.emplace_back(guid, pairOf(mine, other, true));
      std::sort(definitions_.begin(), definitions_.end());
      for (size_t k = 0; k < pairs_.size(); ++k) // (the comparison of one adds others)
        compare(k);
    }

    // What a module that imports these definitions gets otherwise from the two versions, in words; empty: nothing. has(NAME'S HASH):
    // whether it can have a variable of that name besides, of its own or by what it imports from the others.
    template<typename Has>
    std::string difference(const std::vector<uint64_t>& guids, Has&& has) const
    {
      if (!comparable_)
        return "what stands for the whole module";
      std::vector<uint32_t> reached = always_;
      std::vector<std::pair<uint32_t, uint32_t>> functions, aliases, variables, distinct; // (each one's place before and after)
      for (uint64_t guid : guids)
      {
        const auto found = std::lower_bound(definitions_.begin(), definitions_.end(), std::pair(guid, uint32_t(0)));
        if (found == definitions_.end() || found->first != guid)
          return "a definition that only one of the two has";
        reached.push_back(found->second);
        const Pair& pair = pairs_[found->second];
        if (const ModuleText::Kind kind = before_.entries[pair.before].kind; kind == ModuleText::Kind::Function || kind == ModuleText::Kind::Alias)
          (kind == ModuleText::Kind::Function ? functions : aliases).emplace_back(pair.before, pair.after);
      }
      std::vector<bool> seen(pairs_.size());
      for (uint32_t pair : reached)
        seen[pair] = true;
      for (size_t k = 0; k < reached.size(); ++k)
      {
        const Pair& pair = pairs_[reached[k]];
        const ModuleText::Entry& entry = before_.entries[pair.before];
        if (pair.differs)
          return before_.line(entry);
        if (entry.kind == ModuleText::Kind::Variable)
          variables.emplace_back(pair.before, pair.after);
        else if (entry.distinct)
          distinct.emplace_back(pair.before, pair.after);
        for (uint32_t i = 0; i < pair.count; ++i)
          if (const uint32_t named = named_[pair.first + i]; !seen[named])
          {
            seen[named] = true;
            reached.push_back(named);
          }
      }
      // The functions are linked in the order they have in their module, after them the ones that the aliases are in theirs.
      if (!inOrder(functions) || !inOrder(aliases))
        return "the order of its functions";
      if (!oneToOne(distinct))
        return "metadata that is one node or two";
      return sameOrder(variables, has) ? "" : "the order of its variables";
    }

  private:
    struct Pair
    {
      uint32_t before, after;
      bool whole;           // (not what a module takes of it that only refers to it)
      bool differs = false; // (its own text)
      uint32_t first = 0, count = 0; // (named_: the pairs that its text names)
    };

    // LLVM puts all variables that the importing module has and this module names into the order they have here, those too that no
    // imported definition names.
    template<typename Has>
    bool sameOrder(const std::vector<std::pair<uint32_t, uint32_t>>& imported, Has&& has) const
    {
      const auto &mine = before_.variables, &others = after_.variables;
      const auto alike = [](const auto& a, const auto& b) { return a.first == b.first; };
      auto [at, other] = std::mismatch(mine.begin(), mine.end(), others.begin(), others.end(), alike);
      if (at == mine.end() && other == others.end())
        return true;
      std::vector<uint32_t> placesBefore, placesAfter;
      for (const auto& [placeBefore, placeAfter] : imported)
      {
        placesBefore.push_back(placeBefore);
        placesAfter.push_back(placeAfter);
      }
      std::sort(placesBefore.begin(), placesBefore.end());
      std::sort(placesAfter.begin(), placesAfter.end());
      const auto next = [&](auto it, auto end, const std::vector<uint32_t>& places)
      {
        while (it != end && !std::binary_search(places.begin(), places.end(), it->second) && !has(it->first))
          ++it;
        return it;
      };
      for (;; ++at, ++other)
      {
        at = next(at, mine.end(), placesBefore);
        other = next(other, others.end(), placesAfter);
        if (at == mine.end() || other == others.end())
          return at == mine.end() && other == others.end();
        if (at->first != other->first)
          return false;
      }
    }
    static bool inOrder(std::vector<std::pair<uint32_t, uint32_t>>& places)
    {
      std::sort(places.begin(), places.end());
      return std::is_sorted(places.begin(), places.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    }
    static bool oneToOne(std::vector<std::pair<uint32_t, uint32_t>>& places)
    {
      std::sort(places.begin(), places.end());
      const auto alike = [](const auto& a, const auto& b) { return a.first == b.first; };
      if (std::adjacent_find(places.begin(), places.end(), alike) != places.end())
        return false;
      for (auto& [mine, other] : places)
        std::swap(mine, other);
      std::sort(places.begin(), places.end());
      return std::adjacent_find(places.begin(), places.end(), alike) == places.end();
    }

    uint32_t pairOf(uint32_t before, uint32_t after, bool whole)
    {
      const auto [found, added] = numbers_.try_emplace(uint64_t(before) << 32 | uint64_t(after) << 1 | uint64_t(whole), uint32_t(pairs_.size()));
      if (added)
        pairs_.push_back({before, after, whole});
      return found->second;
    }

    void compare(size_t k)
    {
      const ModuleText::Entry &mine = before_.entries[pairs_[k].before], &other = after_.entries[pairs_[k].after];
      const bool whole = pairs_[k].whole, alias = mine.kind == ModuleText::Kind::Alias;
      const uint32_t first = uint32_t(named_.size());
      bool same = mine.kind == other.kind && mine.distinct == other.distinct && mine.local == other.local;
      Names left{whole ? mine.text : mine.declared}, right{whole ? other.text : other.declared};
      for (std::string_view betweenLeft, betweenRight, nameLeft, nameRight; same;)
      {
        const bool more = left.next(betweenLeft, nameLeft);
        same = right.next(betweenRight, nameRight) == more && betweenLeft == betweenRight;
        if (!same || !more)
          break;
        const uint32_t a = before_.find(nameLeft), b = after_.find(nameRight);
        const bool numbered = a != none && b != none && (nameLeft[0] == '!' || nameLeft[0] == '#');
        same = nameLeft[0] == nameRight[0] && (a == none) == (b == none) && (numbered || nameLeft == nameRight);
        if (!same || a == none) // (no entry: a local value, a kind of metadata)
          continue;
        // What the value of a variable names is nothing to a module that only refers to the variable.
        if (nameLeft[0] == '@' && !whole && mine.kind == ModuleText::Kind::Variable)
          continue;
        // (An alias that a module imports is a function there, with all of the text of the one it stands for: FunctionImport.cpp.)
        named_.push_back(pairOf(a, b, nameLeft[0] != '@' || (whole && alias)));
      }
      Pair& pair = pairs_[k];
      pair.differs = !same;
      pair.first = first;
      pair.count = uint32_t(named_.size()) - first;
    }

    const ModuleText &before_, &after_;
    bool comparable_ = false;
    std::vector<Pair> pairs_;
    std::vector<uint32_t> named_, always_;
    FlatMap<uint64_t, uint32_t> numbers_;
    std::vector<std::pair<uint64_t, uint32_t>> definitions_; // (by their GUIDs)
  };

  // An object that a back end wrote for an earlier link: STATE/NUMBER.KEY.FROM.o (the module's number in the link), and beside it,
  // .from, the modules that it imports from: a line each, the hashes of the versions that this object is known to hold for, the
  // last link's first, and the path.
  struct Kept
  {
    std::string path; // (without the .o or .from)
    fs::file_time_type time;
    std::vector<std::pair<std::string, std::string>> from; // (a module's path, its hashes)
  };

  struct Job
  {
    std::string module; // (the bitcode)
    std::string key;    // (NUMBER.HASH: the module, what lld decided for it and the command)
    Index decided;
    std::vector<Kept> kept;
    const Kept* taken = nullptr;
    std::vector<size_t> asked; // (the questions whose answers its kept object waits for: one for each import that is another now)
    std::string object;        // (the native object, without the .o)
    std::string why;           // (it has none kept, EXE.backends/why)
    std::string failure;
  };

  // Whether another version of a module gives the modules that import from it the same.
  struct Question
  {
    std::string path, before, after; // (the module, the hashes of two versions of it)
    std::vector<uint64_t> wanted;
    std::unique_ptr<Comparison> answer;
  };

  std::vector<Kept> readKept(const std::vector<std::pair<std::string, fs::file_time_type>>& files, const std::string& state, const std::string& key)
  {
    std::vector<Kept> found;
    auto it = std::lower_bound(files.begin(), files.end(), std::pair(key + ".", fs::file_time_type::min()));
    for (; it != files.end() && it->first.starts_with(key + "."); ++it)
    {
      std::string text;
      if (!readFile(fs::path(state) / it->first, text))
        continue;
      Kept kept{state + "/" + it->first.substr(0, it->first.size() - strlen(".from")), it->second, {}};
      for (size_t at = 0; at < text.size();)
      {
        const size_t end = std::min(text.find('\n', at), text.size()), space = text.find(' ', at);
        if (space < end)
          kept.from.emplace_back(text.substr(space + 1, end - space - 1), text.substr(at, space - at));
        at = end + 1;
      }
      std::error_code ec;
      if (fs::exists(kept.path + ".o", ec))
        found.push_back(std::move(kept));
    }
    std::sort(found.begin(), found.end(), [](const Kept& a, const Kept& b) { return a.time > b.time; });
    return found;
  }

  // Written whole, under a name of its own first.
  bool writeWhole(const std::string& path, std::string_view text)
  {
    const std::string part = path + "." + std::to_string(host::processId()) + ".part";
    FILE* file = host::openFile(part, "wb");
    if (!file)
      return false;
    const bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
    std::error_code ec;
    if (fclose(file) == 0 && written)
      fs::rename(part, path, ec);
    else
      ec = std::make_error_code(std::errc::io_error);
    if (ec)
      fs::remove(part, ec);
    return !ec;
  }

  // Each module keeps its last objects, and the versions of the modules they were made with stay as long as a module's last object
  // names them first; files of links that died half way go.
  void trimKept(const std::string& state, unsigned threads)
  {
    constexpr size_t perModule = 4;
    struct Entry
    {
      std::string name, module; // (a .from file's, without the ending; NUMBER of NUMBER.KEY.FROM)
      fs::file_time_type time;
      std::string text;
    };
    std::vector<Entry> objects;
    std::vector<fs::path> others;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(state, ec))
    {
      const std::string name = entry.path().filename().string();
      const auto without = [&](std::string_view end) { return name.substr(0, name.size() - end.size()); };
      if (constexpr std::string_view numbers = ".0123456789abcdef.0123456789abcdef.from"; name.ends_with(".from") && name.size() > numbers.size())
        objects.push_back({without(".from"), without(numbers), entry.last_write_time(ec), {}});
      else if (name.ends_with(".o") || name.ends_with(".bc") || name.ends_with(".part") || name.ends_with(".ll"))
        others.push_back(entry.path());
    }
    std::sort(objects.begin(), objects.end(), [](const Entry& a, const Entry& b) { return a.module != b.module ? a.module < b.module : a.time > b.time; });
    std::vector<size_t> last; // (the last object of each module)
    size_t kept = 0;
    for (size_t k = 0, first = 0; k < objects.size(); ++k)
    {
      if (objects[k].module != objects[first].module)
        first = k;
      if (k == first)
        last.push_back(k);
      if (k - first >= perModule)
        fs::remove(state + "/" + objects[k].name + ".from", ec), objects[k].name.clear();
      else
        ++kept;
    }
    parallelFor(last.size(), threads, [&](size_t k) { readFile(fs::path(state) / (objects[last[k]].name + ".from"), objects[last[k]].text); });
    std::vector<std::string> names; // (of the files that stay)
    names.reserve(kept);
    for (const Entry& object : objects)
      if (!object.name.empty())
        names.push_back(object.name + ".o");
    for (size_t k : last)
      for (size_t at = 0; at + 16 < objects[k].text.size(); at = std::min(objects[k].text.find('\n', at), objects[k].text.size() - 1) + 1)
        names.push_back(objects[k].text.substr(at, 16) + ".bc");
    std::sort(names.begin(), names.end());
    for (const fs::path& other : others)
      if (!std::binary_search(names.begin(), names.end(), other.filename().string()))
        fs::remove(other, ec);
  }

  // The texts of modules' versions, each made once: clang -S -emit-llvm of its bitcode.
  class Texts
  {
  public:
    explicit Texts(const ThinLink& link) : link_(link) {}

    // The texts of versions, each a hash and the file that has it, that are not there yet.
    void make(std::vector<std::pair<std::string, std::string>> versions)
    {
      std::sort(versions.begin(), versions.end());
      versions.erase(std::unique(versions.begin(), versions.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), versions.end());
      std::erase_if(versions, [&](const auto& version) { return of(version.first) != nullptr; });
      std::vector<std::unique_ptr<ModuleText>> made(versions.size());
      parallelFor(versions.size(), link_.threads, [&](size_t k)
      {
        const std::string out = link_.state + "/" + versions[k].first + "." + std::to_string(host::processId()) + ".ll";
        std::vector<std::string> arguments = {"-S", "-emit-llvm", "-Xclang", "-disable-llvm-passes", "-Xclang", "-disable-llvm-verifier", "-w"};
        for (const std::string& argument : link_.backEnd)
          if (argument.starts_with("--target="))
            arguments.push_back(argument);
        arguments.insert(arguments.end(), {"-x", "ir", versions[k].second, "-o", out});
        std::string why, said;
        if (host::run(link_.clang, arguments, {}, why) == 0 && readFile(out, said))
          made[k] = std::make_unique<ModuleText>(std::move(said));
        std::error_code gone;
        fs::remove(out, gone);
      });
      for (size_t k = 0; k < versions.size(); ++k)
        if (made[k])
          texts_.emplace(versions[k].first, std::move(made[k]));
    }

    const ModuleText* of(const std::string& hash) const
    {
      const auto found = texts_.find(hash);
      return found == texts_.end() ? nullptr : found->second.get();
    }

  private:
    const ThinLink& link_;
    std::map<std::string, std::unique_ptr<ModuleText>> texts_;
  };

  // The lines of text, without the empty ones.
  std::vector<std::string> linesOf(const std::string& text)
  {
    std::vector<std::string> lines;
    for (size_t at = 0; at < text.size();)
    {
      const size_t end = std::min(text.find('\n', at), text.size());
      if (std::string line = text.substr(at, end - at - (end > at && text[end - 1] == '\r')); !line.empty())
        lines.push_back(std::move(line));
      at = end + 1;
    }
    return lines;
  }
}

// ThinLink as the file that `kpp --thin-link` reads: a line for each of its parts, its name first; the link's lines last.
std::string ThinLink::text() const
{
  std::string text = "clang " + clang + "\nstate " + state + "\nthreads " + std::to_string(threads) + "\nindex " + indexOption + "\nwhole " + whole +
                     "\ncache " + cache + "\n";
  for (const std::string& argument : backEnd)
    text += "argument " + argument + "\n";
  for (const std::string& module : modules)
    text += "module " + module + "\n";
  return text + "link\n" + lines;
}

bool ThinLink::read(const std::string& text)
{
  for (size_t at = 0; at < text.size();)
  {
    const size_t end = std::min(text.find('\n', at), text.size()), space = std::min(text.find(' ', at), end);
    const std::string_view what = std::string_view(text).substr(at, space - at);
    const std::string rest = text.substr(std::min(space + 1, end), end - std::min(space + 1, end));
    at = end + 1;
    if (what == "link")
    {
      lines = text.substr(std::min(at, text.size()));
      return !clang.empty() && !state.empty() && !indexOption.empty() && !whole.empty() && !modules.empty();
    }
    if (what == "clang")
      clang = rest;
    else if (what == "state")
      state = rest;
    else if (what == "threads")
      threads = unsigned(std::max(1, atoi(rest.c_str())));
    else if (what == "index")
      indexOption = rest;
    else if (what == "whole")
      whole = rest;
    else if (what == "cache")
      cache = rest;
    else if (what == "argument")
      backEnd.push_back(rest);
    else if (what == "module")
      modules.push_back(rest);
    else
      return false;
  }
  return false;
}

int runThinLink(const std::string& path)
{
  ThinLink link;
  if (std::string text; !readFile(path, text) || !link.read(text))
  {
    fprintf(stderr, "error: --thin-link takes the file that kpp writes for a release build's link (EXE.link.thin): %s is none\n", path.c_str());
    return 1;
  }
  using Clock = std::chrono::steady_clock;
  const bool tells = getenv("KPP_STEP_TIMES") != nullptr;
  auto since = Clock::now();
  std::string times;
  const auto step = [&](const std::string& what)
  {
    const auto now = Clock::now();
    char took[32];
    snprintf(took, sizeof took, " %.3f s", std::chrono::duration<double>(now - since).count());
    times += (times.empty() ? "" : ", ") + what + took;
    since = now;
  };
  const std::string& state = link.state;
  const size_t count = link.modules.size();
  std::error_code ec;
  fs::create_directories(state, ec);
  const auto runClang = [&](const std::string& response, const std::string& wordsTo)
  {
    host::Run how;
    how.appendTo = wordsTo;
    how.emptied = !wordsTo.empty();
    std::string why;
    const int code = host::run(link.clang, {"@" + response}, how, why);
    if (!why.empty())
      fprintf(stderr, "error: %s\n", why.c_str());
    return code;
  };
  const auto removeIndexes = [&]
  {
    for (const std::string& module : link.modules)
      fs::remove(module + ".thinlto.bc", ec);
  };
  // What kpp cannot do in parts is lld's alone, which says what is wrong with the link where that fails too.
  const auto wholeLink = [&](const std::string& why)
  {
    removeIndexes();
    writeWhole(state + "/ran", "lld alone: " + why);
    const int code = runClang(link.whole, "");
    step("lld alone (" + why + ")");
    if (tells)
      printf("kpp steps: the link: %s\n", times.c_str());
    return code;
  };
  // What there is of earlier links.
  std::vector<std::pair<std::string, fs::file_time_type>> files;
  for (const fs::directory_entry& entry : fs::directory_iterator(state, ec))
    if (entry.path().extension() == ".from")
      files.emplace_back(entry.path().filename().string(), entry.last_write_time(ec));
  std::sort(files.begin(), files.end());
  // The modules' hashes.
  std::vector<std::string> hashes(count);
  std::vector<Variables> variables(count);
  int llvm = 0;
  parallelFor(count, link.threads, [&](size_t k)
  {
    std::string bitcode;
    if (!readFile(link.modules[k], bitcode))
      return;
    hashes[k] = hexOf(hashOf(bitcode));
    if (k == 0)
      llvm = llvmOf(bitcode);
    if (!files.empty())
      variables[k] = readVariables(bitcode);
  });
  if (std::any_of(hashes.begin(), hashes.end(), [](const std::string& hash) { return hash.empty(); }))
    return wholeLink("a module cannot be read");
  // (two of -O2's passes that lld's own back ends run otherwise than clang's: they interchange loops since LLVM 23, clang where it is
  // told to; lld-link's join operations beside each other into vectors only since LLVM 22)
  if (llvm >= 23)
    link.backEnd.push_back("-floop-interchange");
  if (llvm < 22 && link.indexOption.starts_with("/"))
    link.backEnd.push_back("-fno-slp-vectorize");
  // A function's static variable that other modules name, as they import the function, has a name of its module's in all of them:
  // with the module's hash in it, as lld has it, each of them would be another after any edit of that module.
  link.backEnd.insert(link.backEnd.end(), {"-mllvm", "-use-source-filename-for-promoted-locals"});
  std::vector<std::pair<std::string_view, size_t>> numbers;
  for (size_t k = 0; k < count; ++k)
    numbers.emplace_back(link.modules[k], k);
  std::sort(numbers.begin(), numbers.end());
  const auto numberOf = [&](std::string_view module) // (count: none of them)
  {
    const auto found = std::lower_bound(numbers.begin(), numbers.end(), std::pair(module, size_t(0)));
    return found != numbers.end() && found->first == module ? found->second : count;
  };
  // Beside lld's part, the texts of the modules that are others than in the last link: what other modules import from them is
  // compared next. (Many at once: the ones that a question needs, then.)
  Texts texts(link);
  struct Joined
  {
    ~Joined() { wait(); }
    void wait()
    {
      if (thread.joinable())
        thread.join();
    }
    std::thread thread;
  } beside;
  std::vector<char> asBefore(count, 0); // (the modules that are what they were in the last link)
  if (std::string last; !files.empty() && readFile(state + "/last", last))
  {
    std::vector<std::pair<std::string, std::string>> versions;
    for (const std::string& line : linesOf(last))
      if (const size_t k = line.size() > 17 ? numberOf(std::string_view(line).substr(17)) : count; k == count)
        ;
      else if (line.compare(0, 16, hashes[k]) == 0)
        asBefore[k] = 1;
      else if (const std::string before = state + "/" + line.substr(0, 16) + ".bc"; fs::exists(before, ec))
      {
        versions.emplace_back(line.substr(0, 16), before);
        versions.emplace_back(hashes[k], link.modules[k]);
      }
    if (!versions.empty() && versions.size() <= 16)
      beside.thread = std::thread([&texts, versions = std::move(versions)] { texts.make(versions); });
  }
  step("modules read");
  // What each module imports: lld's part.
  std::string objects;
  for (const std::string& module : link.modules)
    objects += "\"" + module + "\"\n";
  fs::remove(state + "/modules", ec);
  if (!writeWhole(state + "/index.rsp", objects + link.lines + "-Xlinker\n\"" + link.indexOption + state + "/modules\"\n") ||
      runClang(state + "/index.rsp", state + "/index.txt") != 0)
    return wholeLink("no indexes: " + state + "/index.txt");
  {
    // (bitcode of others, a C library's that is built for ThinLTO: what lld decided holds for a link of all of them)
    std::string listed;
    readFile(state + "/modules", listed);
    std::vector<std::string> theirs = linesOf(listed);
    std::sort(theirs.begin(), theirs.end());
    if (!std::equal(theirs.begin(), theirs.end(), numbers.begin(), numbers.end(), [](const std::string& a, const auto& b) { return a == b.first; }))
      return wholeLink("other bitcode than the program's own takes part in it");
  }
  step("lld's indexes");
  std::string command = "kpp back end 2\n";
  for (const std::string& argument : link.backEnd)
    (command += argument) += '\n';
  if (fs::exists(link.clang, ec))
  {
    const auto time = fs::last_write_time(link.clang, ec).time_since_epoch().count();
    command += link.clang + " " + std::to_string(fs::file_size(link.clang, ec)) + " " + std::to_string(int64_t(time)) + "\n";
  }
  std::vector<Job> jobs(count);
  std::atomic<bool> known{true};
  parallelFor(count, link.threads, [&](size_t k)
  {
    Job& job = jobs[k];
    job.module = link.modules[k];
    std::string bytes;
    readFile(job.module + ".thinlto.bc", bytes);
    job.decided = readIndex(bytes, job.module);
    const auto& imports = job.decided.imports;
    if (bytes.empty() || std::any_of(imports.begin(), imports.end(), [&](const auto& i) { return numberOf(i.first) == count; }))
      known = false;
    job.key = std::to_string(k) + "." + hexOf(hashOf(command + hashes[k] + " " + hexOf(job.decided.said)));
    job.kept = readKept(files, state, job.key);
  });
  if (!known)
    return wholeLink("an index names a module that is none of the program's");
  const auto hashOfModule = [&](const std::string& module) -> const std::string& { return hashes[numberOf(module)]; };
  // An object made with these very versions of the modules it imports from stands; of the others the last one waits for the answers
  // to what the versions that it does not know give it.
  std::vector<Question> questions;
  for (Job& job : jobs)
  {
    const auto unknown = [&](const Kept& kept)
    {
      std::vector<std::pair<const std::string*, std::string>> others; // (the module, the hash of its version in the object's last link)
      for (const auto& [module, guids] : job.decided.imports)
      {
        const auto from = std::find_if(kept.from.begin(), kept.from.end(), [&](const auto& f) { return f.first == module; });
        if (from == kept.from.end())
          others.emplace_back(&module, "");
        else if (from->second.find(hashOfModule(module)) == std::string::npos)
          others.emplace_back(&module, from->second.substr(0, from->second.find(',')));
      }
      return others;
    };
    for (const Kept& kept : job.kept)
      if (!job.taken && unknown(kept).empty())
        job.taken = &kept;
    if (job.taken)
      continue;
    if (job.kept.empty() || !job.decided.understood)
    {
      const bool same = asBefore[size_t(&job - jobs.data())];
      job.why = !same ? "the module is another" : job.kept.empty() ? "what lld decided for it is other" : "its index is a later LLVM's";
      continue;
    }
    const auto others = unknown(job.kept[0]);
    if (std::any_of(others.begin(), others.end(), [&](const auto& other) { return !fs::exists(state + "/" + other.second + ".bc", ec); }))
    {
      job.why = "a module that it imports from is another, and not kept as it was";
      continue;
    }
    job.taken = &job.kept[0];
    const auto& imports = job.decided.imports;
    for (const auto& [module, before] : others)
    {
      const std::string& after = hashOfModule(*module);
      size_t q = 0;
      while (q < questions.size() && !(questions[q].path == *module && questions[q].before == before && questions[q].after == after))
        ++q;
      if (q == questions.size())
        questions.push_back({*module, before, after, {}, nullptr});
      const auto& imported = std::find_if(imports.begin(), imports.end(), [&](const auto& i) { return i.first == *module; })->second;
      questions[q].wanted.insert(questions[q].wanted.end(), imported.begin(), imported.end());
      job.asked.push_back(q);
    }
  }
  beside.wait();
  if (!questions.empty())
  {
    std::vector<std::pair<std::string, std::string>> versions;
    for (const Question& question : questions)
    {
      versions.emplace_back(question.before, state + "/" + question.before + ".bc");
      versions.emplace_back(question.after, question.path);
    }
    texts.make(std::move(versions));
    parallelFor(questions.size(), link.threads, [&](size_t q)
    {
      Question& question = questions[q];
      std::sort(question.wanted.begin(), question.wanted.end());
      question.wanted.erase(std::unique(question.wanted.begin(), question.wanted.end()), question.wanted.end());
      if (const ModuleText *before = texts.of(question.before), *after = texts.of(question.after); before && after)
        question.answer = std::make_unique<Comparison>(*before, *after, question.wanted);
    });
    parallelFor(count, link.threads, [&](size_t k)
    {
      Job& job = jobs[k];
      if (job.asked.empty())
        return;
      const auto& imports = job.decided.imports;
      std::vector<size_t> all = {k}; // (the modules whose variables it can have)
      for (const auto& [module, guids] : imports)
        all.push_back(numberOf(module));
      for (size_t q : job.asked)
      {
        const Question& question = questions[q];
        const auto imported = std::find_if(imports.begin(), imports.end(), [&](const auto& i) { return i.first == question.path; });
        const size_t own = numberOf(question.path);
        const auto has = [&](uint64_t name)
        { return std::any_of(all.begin(), all.end(), [&](size_t m) { return m != own && variables[m].has(name); }); };
        const std::string other = question.answer ? question.answer->difference(imported->second, has) : "a text that clang did not write";
        if (!other.empty())
        {
          job.taken = nullptr;
          job.why = "what it imports from " + fs::path(question.path).filename().string() + " is other: " + other;
        }
      }
    });
  }
  step("what is kept");
  // The back ends, the largest modules' first, so that no long one is left at the end.
  std::vector<std::pair<uintmax_t, size_t>> order;
  for (size_t k = 0; k < count; ++k)
    order.emplace_back(jobs[k].taken ? 0 : fs::file_size(jobs[k].module, ec) + 1, k);
  std::sort(order.begin(), order.end(), std::greater<>());
  const char* check = getenv("KPP_CHECK_BACK_ENDS"); // (every back end runs, and an object that is kept is compared with what it writes)
  const bool checks = check && *check && *check != '0';
  std::vector<std::string> made(count); // (what each object is made from or stands for: this link's versions first)
  std::atomic<bool> failed{false}, differs{false};
  parallelFor(count, link.threads, [&](size_t i)
  {
    Job& job = jobs[order[i].second];
    std::string& from = made[order[i].second];
    for (const auto& [module, guids] : job.decided.imports)
    {
      from += hashOfModule(module);
      if (job.taken)
      {
        const auto before = std::find_if(job.taken->from.begin(), job.taken->from.end(), [&](const auto& f) { return f.first == module; });
        size_t versions = 1;
        for (size_t at = 0; at < before->second.size() && versions < 8; at += 17, ++versions) // (sixteen digits and a comma)
          if (const std::string_view hash = std::string_view(before->second).substr(at, 16); hash != hashOfModule(module))
            (from += ',') += hash;
      }
      ((from += ' ') += module) += '\n';
    }
    job.object = job.taken ? job.taken->path : state + "/" + job.key + "." + hexOf(hashOf(from));
    if ((job.taken && !checks) || failed)
      return;
    const std::string part = job.object + "." + std::to_string(host::processId()) + ".part";
    std::vector<std::string> arguments = link.backEnd;
    arguments.insert(arguments.end(), {"-c", "-x", "ir", job.module, "-fthinlto-index=" + job.module + ".thinlto.bc", "-o", part});
    host::Run how;
    how.appendTo = part + ".txt";
    how.emptied = true;
    std::string why;
    std::error_code gone;
    const int code = host::run(link.clang, arguments, how, why);
    if (std::string words; code != 0)
    {
      readFile(how.appendTo, words);
      job.failure = "the back end of " + fs::path(job.module).filename().string() + " failed (exit " + std::to_string(code) + "): " +
                    (why.empty() ? words.substr(0, words.find('\n')) : why);
      failed = true;
    }
    else if (std::string object, before; job.taken && (!readFile(part, object) || !readFile(job.object + ".o", before) || object != before))
    {
      fprintf(stderr, "error: KPP_CHECK_BACK_ENDS: the object of %s, kept from an earlier link, is not what its back end writes\n", job.module.c_str());
      differs = true;
    }
    fs::remove(how.appendTo, gone);
    if (code == 0 && !job.taken)
      fs::rename(part, job.object + ".o", gone);
    else
      fs::remove(part, gone);
    if (gone && code == 0 && !job.taken)
    {
      job.failure = "kpp cannot write " + job.object + ".o";
      failed = true;
    }
  });
  if (differs)
    return 1;
  if (failed)
    return wholeLink(std::find_if(jobs.begin(), jobs.end(), [](const Job& job) { return !job.failure.empty(); })->failure);
  const size_t ran = size_t(std::count_if(jobs.begin(), jobs.end(), [](const Job& job) { return !job.taken; }));
  step(std::to_string(ran) + " of " + std::to_string(count) + " back ends");
  // Their objects, linked; beside it the versions that the next link may ask about are kept.
  beside.thread = std::thread([&]
  {
    std::string last;
    for (size_t k = 0; k < count; ++k)
      last += hashes[k] + " " + link.modules[k] + "\n";
    writeWhole(state + "/last", last);
    std::vector<char> imported(count, 0);
    for (const Job& job : jobs)
      for (const auto& [module, guids] : job.decided.imports)
        imported[numberOf(module)] = 1;
    parallelFor(count, link.threads, [&](size_t k)
    {
      writeWhole(jobs[k].object + ".from", made[k]);
      const std::string kept = state + "/" + hashes[k] + ".bc", part = kept + "." + std::to_string(host::processId()) + ".part";
      std::error_code without;
      if (!imported[k] || fs::exists(kept, without))
        return;
      fs::copy_file(link.modules[k], part, fs::copy_options::overwrite_existing, without);
      if (!without)
        fs::rename(part, kept, without);
    });
  });
  objects.clear();
  for (const Job& job : jobs)
    objects += "\"" + fs::path(job.object).generic_string() + ".o\"\n";
  const int code = writeWhole(state + "/native.rsp", objects + link.lines) ? runClang(state + "/native.rsp", "") : 1;
  beside.wait();
  step("their objects linked");
  writeWhole(state + "/ran", std::to_string(ran) + " of " + std::to_string(count));
  std::string whys;
  for (const Job& job : jobs)
    if (!job.taken)
      whys += fs::path(job.module).filename().string() + ": " + job.why + "\n";
  writeWhole(state + "/why", whys);
  removeIndexes();
  trimKept(state, link.threads);
  if (code == 0 && !link.cache.empty())
    fs::remove_all(link.cache, ec); // (an earlier link's, by lld alone)
  step("cleaned");
  if (tells)
    printf("kpp steps: the link: %s\n", times.c_str());
  return code;
}
}
