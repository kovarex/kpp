#pragma once
// A module as codegen assembles it (docs/compile-speed.md, "Codegen"): its head (the target, the types, the
// declarations, the shared definitions), its debug metadata, its definitions and its tail (the aliases), in that order.
// A definition is the text codegen keeps of it (KeptText), which the pieces hold and never copy. With --debug-info a
// definition's metadata ids are its own, from 0 (`!` and ten digits: Emitter::debugId), the module's being its base plus
// those; with variables it names debug types and globals by placeholder (`!T` or `!G` and a key's 16 hex digits), whose
// ids are in the module's tables. ModulePieces::text() is the module's text, as LLVM's reader and clang read it, its
// definitions' ids and placeholders written in by the rules here; kir's reader reads the pieces themselves by the same
// rules (Kir/KirReader.cpp), so that its module of them is its module of that text.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "NameHash.hpp"

namespace pieces
{
  // A metadata id as the text writes it: ten digits, zeros before (`%010u`), at to[0..9].
  inline void writeId(char* to, uint32_t id)
  {
    for (int k = 9; k >= 0; --k)
    {
      to[k] = char('0' + id % 10);
      id /= 10;
    }
  }

  inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

  // Whether the '!' at `at` (in a definition's text from `begin` to `end`) begins one of the definition's own ids: ten
  // digits after it and no more, a blank or a line's start (or the text's) before it. local: the id.
  inline bool ownIdAt(const char* at, const char* begin, const char* end, uint32_t& local)
  {
    if (at + 11 > end || (at > begin && at[-1] != ' ' && at[-1] != '\n') || (at + 11 < end && isDigit(at[11])))
      return false;
    uint32_t value = 0;
    for (int k = 1; k <= 10; ++k)
    {
      if (!isDigit(at[k]))
        return false;
      value = value * 10 + uint32_t(at[k] - '0');
    }
    local = value;
    return true;
  }

  // The key of the placeholder at text[at] (`!` and its letter, `T` a debug type's, `G` a global's, and 16 lowercase hex
  // digits, after a blank, before a delimiter or the text's end: Emitter::debugTypePlaceholder, debugGlobal), or nothing.
  inline std::optional<uint64_t> placeholderAt(const char* begin, size_t size, size_t at, char letter)
  {
    if (at == 0 || begin[at - 1] != ' ' || at + 18 > size || begin[at] != '!' || begin[at + 1] != letter ||
        (at + 18 < size && !strchr(",)} \n", begin[at + 18])))
      return std::nullopt;
    uint64_t key = 0;
    for (size_t i = at + 2; i < at + 18; ++i)
    {
      char c = begin[i];
      if (c >= '0' && c <= '9')
        key = key * 16 + uint64_t(c - '0');
      else if (c >= 'a' && c <= 'f')
        key = key * 16 + uint64_t(c - 'a' + 10);
      else
        return std::nullopt;
    }
    return key;
  }
  inline std::optional<uint64_t> placeholderAt(std::string_view text, size_t at, char letter)
  {
    return placeholderAt(text.data(), text.size(), at, letter);
  }

  // A definition's own ids (ownIdAt) become base + its own, in place. Returns how many it has (the highest + 1). With
  // marks, the place (offset + its place in text) of every `!T` and `!G` it passes is added to marks, in order.
  inline uint32_t renumber(char* text, size_t size, uint32_t base, std::vector<uint32_t>* marks = nullptr, size_t offset = 0)
  {
    uint32_t used = 0;
    const char* end = text + size;
    for (char* at = (char*)memchr(text, '!', size); at; at = (char*)memchr(at + 1, '!', size_t(end - at - 1)))
    {
      if (marks && at + 1 < end && (at[1] == 'T' || at[1] == 'G'))
        marks->push_back(uint32_t(offset + size_t(at - text)));
      uint32_t local = 0;
      if (!ownIdAt(at, text, end, local))
        continue;
      writeId(at + 1, base + local);
      used = std::max(used, local + 1);
    }
    return used;
  }

  // Where a definition's body ends (after its `\n}\n`), its own metadata following: 0 for a text without a body.
  inline size_t bodyEnd(std::string_view definition)
  {
    size_t end = definition.rfind("\n}\n");
    return end == std::string_view::npos ? 0 : end + 3;
  }

  // A definition as a module's text has it: its metadata first. To LLVM's parser a `!N` it has not read yet is a temporary
  // node and later a replaceAllUsesWith, and every `!dbg` in a function body was one, each function's metadata following
  // its body: 3 to 4% of a module's compile. The order of the text does not change the object.
  inline void appendMetadataFirst(std::string& out, std::string_view definition)
  {
    size_t end = bodyEnd(definition);
    out += definition.substr(end);
    out += definition.substr(0, end);
  }

  // A placeholder's id in a module's table (sorted by key), 0 for none (a module's ids start past its tail's).
  inline uint32_t idIn(const std::vector<std::pair<uint64_t, uint32_t>>& table, uint64_t key)
  {
    auto it = std::lower_bound(table.begin(), table.end(), std::pair<uint64_t, uint32_t>(key, 0));
    return it != table.end() && it->first == key ? it->second : 0;
  }

  // The placeholders at places in text (renumber's marks) written as their ids (padded with blanks to the placeholder's
  // width), the globals first: a debug type none was made of becomes `null`, and a global's `, !dbg ` attachment none
  // describes is blanked out; any other placeholder stays as it is.
  inline void resolve(char* text, size_t size, const std::vector<uint32_t>& places, const std::vector<std::pair<uint64_t, uint32_t>>& types,
                      const std::vector<std::pair<uint64_t, uint32_t>>& globals)
  {
    for (uint32_t at : places)
      if (text[at + 1] == 'G')
        if (std::optional<uint64_t> key = placeholderAt(text, size, at, 'G'))
        {
          if (uint32_t id = idIn(globals, *key))
          {
            writeId(text + at + 1, id);
            memset(text + at + 11, ' ', 7);
          }
          else if (at >= 7 && memcmp(text + at - 7, ", !dbg ", 7) == 0)
            memset(text + at - 7, ' ', 25);
        }
    for (uint32_t at : places)
      if (text[at + 1] == 'T')
        if (std::optional<uint64_t> key = placeholderAt(text, size, at, 'T'))
        {
          if (uint32_t id = idIn(types, *key))
          {
            text[at] = '!';
            writeId(text + at + 1, id);
            memset(text + at + 11, ' ', 7);
          }
          else
            memcpy(text + at, "null              ", 18);
        }
  }
}

// A definition's text as codegen keeps it (Shared::Definition): made once, on the thread that emits it, and never changed
// after. Codegen and the module pieces that hold it share it, so that replacing or freeing a definition in codegen (a compile
// server's next build, the end freeing what it assembled) leaves a piece's text as it was until the back end is done with
// it. What module assembly needs of it is found when it is made: how many metadata ids of its own it has, the keys of the
// placeholders it names and its hash (a module's identity: ModulePieces::identity).
class KeptText
{
public:
  KeptText() = default;
  explicit KeptText(std::string text)
  {
    auto made = std::make_shared<Data>();
    made->text = std::move(text);
    made->scan();
    kept = std::move(made);
  }

  const std::string& str() const { return kept ? kept->text : none(); }
  operator const std::string&() const { return str(); }
  operator std::string_view() const { return str(); }
  size_t size() const { return str().size(); }
  bool empty() const { return str().empty(); }
  const char* data() const { return str().data(); }
  const char* c_str() const { return str().c_str(); }
  char operator[](size_t i) const { return str()[i]; }
  std::string::const_iterator begin() const { return str().begin(); }
  std::string::const_iterator end() const { return str().end(); }
  size_t find(std::string_view s, size_t from = 0) const { return std::string_view(str()).find(s, from); }
  size_t find(char c, size_t from = 0) const { return str().find(c, from); }
  size_t rfind(std::string_view s, size_t from = std::string::npos) const { return std::string_view(str()).rfind(s, from); }
  size_t rfind(char c, size_t from = std::string::npos) const { return str().rfind(c, from); }
  std::string substr(size_t from, size_t count = std::string::npos) const { return str().substr(from, count); }
  bool starts_with(std::string_view s) const { return std::string_view(str()).starts_with(s); }
  bool ends_with(std::string_view s) const { return std::string_view(str()).ends_with(s); }
  int compare(std::string_view s) const { return std::string_view(str()).compare(s); }
  int compare(size_t at, size_t count, std::string_view s) const { return std::string_view(str()).substr(at, count).compare(s); }
  friend bool operator==(const KeptText& a, const KeptText& b) { return a.str() == b.str(); }
  friend bool operator==(const KeptText& a, std::string_view b) { return std::string_view(a.str()) == b; }
  friend bool operator<(const KeptText& a, const KeptText& b) { return a.str() < b.str(); }
  friend bool operator<(const KeptText& a, std::string_view b) { return std::string_view(a.str()) < b; }
  friend bool operator<(std::string_view a, const KeptText& b) { return a < std::string_view(b.str()); }

  // Its own metadata ids: how many (the highest + 1), which the next definition's base is past.
  uint32_t debugIds() const { return kept ? kept->debugIds : 0; }
  // Its text's hash (NameHash).
  uint64_t hash() const { return kept ? kept->hash : NameHash::hash("", 0); }
  // The keys of the `!T` it names, sorted, each once; of the `!G`, in the order of its text with its metadata first.
  const uint64_t* typeKeys() const { return kept ? kept->keys.data() : nullptr; }
  size_t typeKeyCount() const { return kept ? kept->typeCount : 0; }
  const uint64_t* globalKeys() const { return kept ? kept->keys.data() + kept->typeCount : nullptr; }
  size_t globalKeyCount() const { return kept ? kept->keys.size() - kept->typeCount : 0; }

private:
  struct Data
  {
    std::string text;
    uint64_t hash = 0;
    uint32_t debugIds = 0;
    uint32_t typeCount = 0;
    std::vector<uint64_t> keys; // the types', then the globals'

    void scan()
    {
      hash = NameHash::hash(text.data(), text.size());
      const char* begin = text.data();
      const char* end = begin + text.size();
      size_t metadataAt = pieces::bodyEnd(text);
      std::vector<uint64_t> types;
      std::vector<std::pair<size_t, uint64_t>> globals;
      for (const char* at = (const char*)memchr(begin, '!', text.size()); at; at = (const char*)memchr(at + 1, '!', size_t(end - at - 1)))
      {
        uint32_t local = 0;
        if (pieces::ownIdAt(at, begin, end, local))
          debugIds = std::max(debugIds, local + 1);
        else if (at + 1 < end && (at[1] == 'T' || at[1] == 'G'))
          if (std::optional<uint64_t> key = pieces::placeholderAt(begin, text.size(), size_t(at - begin), at[1]))
          {
            if (at[1] == 'T')
              types.push_back(*key);
            else
              globals.push_back({size_t(at - begin), *key});
          }
      }
      if (types.empty() && globals.empty())
        return;
      std::sort(types.begin(), types.end());
      types.erase(std::unique(types.begin(), types.end()), types.end());
      keys = std::move(types);
      typeCount = uint32_t(keys.size());
      // (its metadata first, as the module's text has it)
      for (const auto& [at, key] : globals)
        if (at >= metadataAt)
          keys.push_back(key);
      for (const auto& [at, key] : globals)
        if (at < metadataAt)
          keys.push_back(key);
    }
  };

  static const std::string& none()
  {
    static const std::string empty;
    return empty;
  }

  std::shared_ptr<const Data> kept;
};

struct ModulePieces
{
  // How the module has a definition (a release build's whose copies kpp makes; else as its text says).
  enum class Linkage : uint8_t
  {
    AsWritten,
    Internal, // named in no other module
    Copy      // of another module's, to be inlined
  };
  // A name in a definition's body that the module has as another: an instance that folding left out, called as the one kept
  // (a release build's whose copies kpp makes: a copy has the kept one's name).
  struct Renamed
  {
    uint32_t at, length; // in the definition's text
    uint32_t name;       // in names
  };
  struct Definition
  {
    KeptText text;
    uint32_t base = 0; // its own metadata ids' first in the module (numbered)
    Linkage linkage = Linkage::AsWritten;
    uint32_t firstRenamed = 0, renamedCount = 0; // (its part of renamed)
  };

  std::string head;     // the target, the types, the declarations, the shared definitions
  std::string metadata; // --debug-info: the debug globals and types the definitions name, their lists and the module's tail
  std::vector<Definition> definitions;
  std::vector<Renamed> renamed;
  std::vector<std::string> names; // (each once)
  std::string tail;               // the aliases
  bool local = false;        // the definitions are dso_local: no other object replaces them (a release build's for ELF whose copies kpp makes)
  bool numbered = false;     // --debug-info: the definitions' metadata ids are their own, from their bases
  bool placeholders = false; // with variables: the definitions name debug types and globals by placeholder (types, globals)
  std::vector<std::pair<uint64_t, uint32_t>> types, globals; // a placeholder's key -> its node's id, sorted by key

  size_t size() const
  {
    size_t size = head.size() + metadata.size() + tail.size();
    for (const Definition& d : definitions)
      size += d.text.size();
    return size;
  }

  // What the module is, as its text's hash would say (the driver's hash file, codegen's check that the end's piece is the
  // one handed over at the barrier), without reading its definitions again: their hashes (KeptText::hash, taken when
  // each was made) and bases with the hashes of the head, the metadata and the tail, the tables and the flags. Whatever
  // changes the text changes one of those.
  uint64_t identity() const
  {
    std::vector<uint64_t> parts;
    parts.reserve(8 + 3 * definitions.size() + 2 * (types.size() + globals.size()));
    parts.push_back(0x6b70707069656365ull); // ("kpppiece")
    parts.push_back((numbered ? 1 : 0) | (placeholders ? 2 : 0) | (local ? 4 : 0));
    parts.push_back(NameHash::hash(head.data(), head.size()));
    parts.push_back(NameHash::hash(metadata.data(), metadata.size()));
    parts.push_back(NameHash::hash(tail.data(), tail.size()));
    parts.push_back(definitions.size());
    for (const Definition& d : definitions)
    {
      parts.push_back(d.text.hash());
      parts.push_back(d.text.size());
      parts.push_back(d.base + (uint64_t(d.linkage) << 32));
    }
    std::vector<uint64_t> hashes;
    for (const std::string& name : names)
      hashes.push_back(NameHash::hash(name.data(), name.size()));
    for (const Renamed& r : renamed)
      parts.push_back(hashes[r.name]); // (which of a definition's names are others follows from them all)
    for (const auto* table : {&types, &globals})
    {
      parts.push_back(table->size());
      for (const auto& [key, id] : *table)
      {
        parts.push_back(key);
        parts.push_back(id);
      }
    }
    return NameHash::hash(reinterpret_cast<const char*>(parts.data()), parts.size() * sizeof(uint64_t));
  }

  // Definition d as the module's text has it, appended to out: its metadata first, its own ids from its base, its
  // placeholders resolved.
  void appendDefinition(std::string& out, const Definition& d) const
  {
    if (local || d.linkage != Linkage::AsWritten || d.renamedCount != 0)
    {
      size_t at = out.size();
      std::string_view text = d.text;
      size_t end = pieces::bodyEnd(text);
      out += text.substr(end);
      appendLinked(out, text.substr(0, end), d);
      if (numbered)
        pieces::renumber(out.data() + at, out.size() - at, d.base);
      return;
    }
    if (!numbered)
    {
      out += d.text.str();
      return;
    }
    size_t at = out.size();
    pieces::appendMetadataFirst(out, d.text);
    if (!placeholders)
    {
      pieces::renumber(out.data() + at, d.text.size(), d.base);
      return;
    }
    std::vector<uint32_t> places;
    pieces::renumber(out.data() + at, d.text.size(), d.base, &places);
    pieces::resolve(out.data() + at, d.text.size(), places, types, globals);
  }

  // The module's text.
  std::string text() const&
  {
    std::string out;
    out.reserve(size());
    out += head;
    return rest(std::move(out));
  }
  std::string text() &&
  {
    size_t whole = size();
    std::string out = std::move(head); // (assembled for its text, head reserved room for all of it)
    out.reserve(whole);
    return rest(std::move(out));
  }

private:
  // A definition's body with the linkage its module gives it, and the names it has there.
  void appendLinked(std::string& out, std::string_view body, const Definition& d) const
  {
    size_t from = local || d.linkage != Linkage::AsWritten ? appendHeader(out, body, d.linkage) : 0;
    for (uint32_t i = d.firstRenamed; i < d.firstRenamed + d.renamedCount; ++i)
    {
      out += body.substr(from, renamed[i].at - from);
      out += names[renamed[i].name];
      from = renamed[i].at + renamed[i].length;
    }
    out += body.substr(from);
  }

  // Its first line with that linkage, and what precedes it; returns where the rest begins.
  size_t appendHeader(std::string& out, std::string_view body, Linkage linkage) const
  {
    size_t define = body.starts_with("define ") ? 0 : body.find("\ndefine ");
    if (define == std::string_view::npos)
      return 0;
    define += define ? 1 : 0;
    size_t end = body.find('\n', define);
    std::string_view head = body.substr(define + 7, end - define - 7);
    if (linkage == Linkage::AsWritten && (head.starts_with("internal ") || head.starts_with("private ")))
      return 0;
    std::string_view words = head;
    for (std::string_view word : {"linkonce_odr ", "weak_odr ", "dso_local "})
      if (words.starts_with(word))
        words.remove_prefix(word.size());
    if (linkage == Linkage::AsWritten)
    {
      out += body.substr(0, define);
      out += "define ";
      out += head.substr(0, head.size() - words.size());
      out += "dso_local ";
      out += words;
    }
    else
    {
      // (its comdat is its own object's: neither its line nor its mark)
      out += linkage == Linkage::Internal ? "define internal " : local ? "define available_externally dso_local " : "define available_externally ";
      size_t name = words.find('@');
      size_t at = name + 1 < words.size() && words[name + 1] == '"' ? words.find('"', name + 2) : name;
      at = words.find('(', at);
      for (int depth = 0; at < words.size(); ++at)
        if (words[at] == '(')
          ++depth;
        else if (words[at] == ')' && --depth == 0)
          break;
      size_t comdat = words.find(" comdat", at);
      out += words.substr(0, comdat);
      if (comdat != std::string_view::npos)
      {
        size_t after = comdat + 7;
        if (after < words.size() && words[after] == '(')
          after = words.find(')', after) + 1;
        out += words.substr(after);
      }
    }
    return end;
  }

  std::string rest(std::string out) const
  {
    out += metadata;
    for (const Definition& d : definitions)
      appendDefinition(out, d);
    out += tail;
    return out;
  }
};
