// The CodeView of two COFF objects of one module made one (coffmergecv.hpp).
#include "coffmergecv.hpp"

#include <llvm/DebugInfo/CodeView/CVTypeVisitor.h>
#include <llvm/DebugInfo/CodeView/CodeView.h>
#include <llvm/DebugInfo/CodeView/TypeIndexDiscovery.h>
#include <llvm/DebugInfo/CodeView/TypeVisitorCallbacks.h>
#include <llvm/Support/Error.h>

#include <algorithm>
#include <cstring>

namespace
{
  namespace cv = llvm::codeview;

  constexpr uint32_t SIGNATURE = 4; // (CV_SIGNATURE_C13: a .debug$S's and a .debug$T's first word)
  constexpr uint32_t FIRST_TYPE = 0x1000;

  uint16_t read16(std::string_view b, size_t at)
  {
    uint16_t v;
    memcpy(&v, b.data() + at, 2);
    return v;
  }

  uint32_t read32(std::string_view b, size_t at)
  {
    uint32_t v;
    memcpy(&v, b.data() + at, 4);
    return v;
  }

  void write32(std::string& b, size_t at, uint32_t v) { memcpy(b.data() + at, &v, 4); }
  void append32(std::string& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
  void pad4(std::string& out) { out.resize((out.size() + 3) & ~size_t(3), '\0'); }
  llvm::ArrayRef<uint8_t> bytesOf(std::string_view b) { return {reinterpret_cast<const uint8_t*>(b.data()), b.size()}; }

  // A .debug$S's subsection: its kind, where its contents are and their size (its padding after them).
  struct Subsection
  {
    uint32_t kind = 0;
    uint32_t start = 0; // (its header's)
    uint32_t at = 0;
    uint32_t size = 0;
    uint32_t end = 0; // (past its padding)
  };

  bool subsectionsOf(std::string_view data, std::vector<Subsection>& subsections, std::string& error)
  {
    if (data.size() < 4 || read32(data, 0) != SIGNATURE)
      return error = "has a .debug$S section not of CodeView C13 (its signature is not 4)", false;
    for (size_t at = 4; at < data.size();)
    {
      if (data.size() - at < 8)
        return error = "has a .debug$S section that ends inside a subsection's header", false;
      Subsection subsection;
      subsection.kind = read32(data, at);
      subsection.size = read32(data, at + 4);
      subsection.start = uint32_t(at);
      subsection.at = uint32_t(at + 8);
      if (subsection.size > data.size() - subsection.at)
        return error = "has a .debug$S subsection that ends past its section", false;
      subsection.end = uint32_t(std::min(data.size(), (size_t(subsection.at) + subsection.size + 3) & ~size_t(3)));
      subsections.push_back(subsection);
      at = subsection.end;
    }
    return true;
  }

  // A section's bytes written anew: pieces of its old bytes kept (where each went, for its relocations), and new bytes.
  struct Rewrite
  {
    struct Piece
    {
      uint32_t from = 0, to = 0, at = 0;
    };
    std::string out;
    std::vector<Piece> pieces;

    void keep(std::string_view data, uint32_t from, uint32_t to)
    {
      if (from == to)
        return;
      if (!this->pieces.empty() && this->pieces.back().to == from && this->pieces.back().at + (from - this->pieces.back().from) == this->out.size())
        this->pieces.back().to = to;
      else
        this->pieces.push_back({from, to, uint32_t(this->out.size())});
      this->out.append(data.substr(from, to - from));
    }

    // Each relocation's address in the new bytes; false where one is in bytes left out.
    bool move(std::vector<uint32_t>& relocations) const
    {
      for (uint32_t& address : relocations)
      {
        auto after = std::upper_bound(this->pieces.begin(), this->pieces.end(), address, [](uint32_t a, const Piece& p) { return a < p.from; });
        if (after == this->pieces.begin() || address >= (after - 1)->to)
          return false;
        address = (after - 1)->at + (address - (after - 1)->from);
      }
      return true;
    }
  };

  // CodeView's compressed unsigned number of a binary annotation (S_INLINESITE's), as LLVM writes it.
  bool readCompressed(std::string_view b, size_t& at, size_t end, uint32_t& value)
  {
    if (at >= end)
      return false;
    uint8_t first = uint8_t(b[at]);
    if (!(first & 0x80))
    {
      value = first;
      at += 1;
      return true;
    }
    if ((first & 0xc0) == 0x80)
    {
      if (end - at < 2)
        return false;
      value = (uint32_t(first & 0x3f) << 8) | uint8_t(b[at + 1]);
      at += 2;
      return true;
    }
    if ((first & 0xe0) == 0xc0)
    {
      if (end - at < 4)
        return false;
      value = (uint32_t(first & 0x1f) << 24) | (uint32_t(uint8_t(b[at + 1])) << 16) | (uint32_t(uint8_t(b[at + 2])) << 8) | uint8_t(b[at + 3]);
      at += 4;
      return true;
    }
    return false;
  }

  bool appendCompressed(std::string& out, uint32_t value)
  {
    if (value < 0x80)
      out.push_back(char(value));
    else if (value < 0x4000)
    {
      out.push_back(char((value >> 8) | 0x80));
      out.push_back(char(value & 0xff));
    }
    else if (value < 0x20000000)
    {
      out.push_back(char((value >> 24) | 0xc0));
      out.push_back(char((value >> 16) & 0xff));
      out.push_back(char((value >> 8) & 0xff));
      out.push_back(char(value & 0xff));
    }
    else
      return false;
    return true;
  }

  // The field list's members, each of a kind TypeIndexDiscovery knows (it stops at another without a word), read whole.
  class KnownMembers : public cv::TypeVisitorCallbacks
  {
  public:
    llvm::Error visitMemberBegin(cv::CVMemberRecord& record) override
    {
      switch (record.Kind)
      {
        case cv::LF_BCLASS:
        case cv::LF_ENUMERATE:
        case cv::LF_MEMBER:
        case cv::LF_METHOD:
        case cv::LF_ONEMETHOD:
        case cv::LF_NESTTYPE:
        case cv::LF_STMEMBER:
        case cv::LF_VBCLASS:
        case cv::LF_IVBCLASS:
        case cv::LF_VFUNCTAB:
        case cv::LF_INDEX:
          return llvm::Error::success();
        default:
          return llvm::createStringError(llvm::inconvertibleErrorCode(), "a field list member of kind 0x%x", unsigned(record.Kind));
      }
    }

    llvm::Error visitUnknownMember(cv::CVMemberRecord& record) override
    {
      return llvm::createStringError(llvm::inconvertibleErrorCode(), "a field list member of kind 0x%x", unsigned(record.Kind));
    }
  };

  // The type record kinds whose type indices TypeIndexDiscovery finds.
  bool knownType(uint16_t kind)
  {
    switch (kind)
    {
      case cv::LF_FUNC_ID:
      case cv::LF_MFUNC_ID:
      case cv::LF_STRING_ID:
      case cv::LF_SUBSTR_LIST:
      case cv::LF_BUILDINFO:
      case cv::LF_UDT_SRC_LINE:
      case cv::LF_UDT_MOD_SRC_LINE:
      case cv::LF_MODIFIER:
      case cv::LF_PROCEDURE:
      case cv::LF_MFUNCTION:
      case cv::LF_ARGLIST:
      case cv::LF_ARRAY:
      case cv::LF_CLASS:
      case cv::LF_STRUCTURE:
      case cv::LF_INTERFACE:
      case cv::LF_UNION:
      case cv::LF_ENUM:
      case cv::LF_BITFIELD:
      case cv::LF_VFTABLE:
      case cv::LF_VTSHAPE:
      case cv::LF_METHODLIST:
      case cv::LF_FIELDLIST:
      case cv::LF_POINTER:
        return true;
      default:
        return false;
    }
  }

  // The number of records of a type stream (.debug$T), each of a whole length.
  bool countTypes(std::string_view types, uint32_t& count, std::string& error)
  {
    if (types.size() < 4 || read32(types, 0) != SIGNATURE)
      return error = "has a .debug$T section not of CodeView C13 (its signature is not 4)", false;
    count = 0;
    for (size_t at = 4; at < types.size(); ++count)
    {
      if (types.size() - at < 4 || read16(types, at) < 2 || size_t(read16(types, at)) + 2 > types.size() - at)
        return error = "has a .debug$T record that ends past its section", false;
      at += size_t(read16(types, at)) + 2;
    }
    return true;
  }

  // The second half's records rewritten into the merged object: its type indices raised past the first's, its file
  // checksums' offsets past the first's.
  struct Shift
  {
    uint32_t types = 0;      // the first's type records
    uint32_t secondTypes = 0; // (the second's: an index past them names none of its own)
    uint32_t checksums = 0;  // the first's FILECHKSMS bytes
    uint32_t strings = 0;    // the first's STRINGTABLE bytes

    // Raises each type index refs name in record (its prefix included) that is not a simple type's.
    bool raise(char* record, size_t size, llvm::ArrayRef<cv::TiReference> refs, std::string& error) const
    {
      for (const cv::TiReference& ref : refs)
        for (uint32_t k = 0; k < ref.Count; ++k)
        {
          size_t at = 4 + size_t(ref.Offset) + 4 * size_t(k);
          if (at + 4 > size)
            return error = "has a record whose type index lies past it", false;
          uint32_t index;
          memcpy(&index, record + at, 4);
          if (index < FIRST_TYPE)
            continue;
          if (index - FIRST_TYPE >= this->secondTypes)
            return error = "names type index " + std::to_string(index) + ", past its type records", false;
          index += this->types;
          memcpy(record + at, &index, 4);
        }
      return true;
    }
  };

  bool raiseFile(std::string& out, size_t at, const Shift& shift)
  {
    uint32_t file = read32(out, at);
    if (uint64_t(file) + shift.checksums > 0xffffffffu)
      return false;
    write32(out, at, file + shift.checksums);
    return true;
  }

  // The second's SYMBOLS subsection: its records but S_OBJNAME, S_COMPILE* and S_BUILDINFO, type indices raised.
  bool rewriteSymbols(std::string_view data, const Subsection& subsection, const Shift& shift, Rewrite& rewrite, std::string& error)
  {
    const size_t header = rewrite.out.size();
    append32(rewrite.out, subsection.kind);
    append32(rewrite.out, 0);
    llvm::SmallVector<cv::TiReference, 8> refs;
    for (uint32_t at = subsection.at, end = subsection.at + subsection.size; at < end;)
    {
      if (end - at < 4 || uint32_t(read16(data, at)) + 2 > end - at || read16(data, at) < 2)
        return error = "has a symbol record that ends past its subsection", false;
      const uint32_t size = uint32_t(read16(data, at)) + 2;
      const uint16_t kind = read16(data, at + 2);
      std::string_view record = data.substr(at, size);
      const uint32_t next = at + size;
      switch (kind)
      {
        case uint16_t(cv::SymbolKind::S_OBJNAME):
        case uint16_t(cv::SymbolKind::S_COMPILE):
        case uint16_t(cv::SymbolKind::S_COMPILE2):
        case uint16_t(cv::SymbolKind::S_COMPILE3):
        case uint16_t(cv::SymbolKind::S_BUILDINFO):
          at = next; // (the object's: the first's)
          continue;
        case uint16_t(cv::SymbolKind::S_FILESTATIC):
        case uint16_t(cv::SymbolKind::S_DEFRANGE_SUBFIELD):
          return error = "has symbol record kind " + std::to_string(kind) + ", which names the string table, which the merge does not rewrite", false;
        default:
          break;
      }
      refs.clear();
      if (!cv::discoverTypeIndicesInSymbol(bytesOf(record), refs))
        return error = "has symbol record kind " + std::to_string(kind) + ", which the merge does not know", false;
      const size_t start = rewrite.out.size();
      bool inlineSite = kind == uint16_t(cv::SymbolKind::S_INLINESITE) && shift.checksums != 0;
      if (!inlineSite)
        rewrite.keep(data, at, next);
      else
      {
        // Parent, End, Inlinee, then the annotations: a ChangeFile's operand is a file checksum's offset. (No relocation.)
        if (size < 16)
          return error = "has an S_INLINESITE record too short", false;
        rewrite.out.append(record.substr(0, 16));
        size_t p = 16;
        while (p < size)
        {
          uint32_t op = 0;
          if (!readCompressed(record, p, size, op))
            return error = "has an S_INLINESITE annotation broken", false;
          using Op = cv::BinaryAnnotationsOpCode;
          if (Op(op) == Op::Invalid) // (the padding)
            break;
          if (op > uint32_t(Op::ChangeColumnEnd))
            return error = "has an S_INLINESITE annotation of opcode " + std::to_string(op) + ", which the merge does not know", false;
          appendCompressed(rewrite.out, op);
          uint32_t operands = Op(op) == Op::ChangeCodeLengthAndCodeOffset ? 2 : 1;
          for (uint32_t k = 0; k < operands; ++k)
          {
            uint32_t value = 0;
            if (!readCompressed(record, p, size, value))
              return error = "has an S_INLINESITE annotation broken", false;
            if (Op(op) == Op::ChangeFile && uint64_t(value) + shift.checksums > 0xffffffffu)
              return error = "has an S_INLINESITE file offset too large", false;
            if (!appendCompressed(rewrite.out, Op(op) == Op::ChangeFile ? value + shift.checksums : value))
              return error = "has an S_INLINESITE annotation's number too large", false;
          }
        }
        pad4(rewrite.out);
        size_t length = rewrite.out.size() - start - 2;
        if (length > 0xffff)
          return error = "has an S_INLINESITE record that grows past a record's size", false;
        uint16_t written = uint16_t(length);
        memcpy(rewrite.out.data() + start, &written, 2);
      }
      if (!shift.raise(rewrite.out.data() + start, rewrite.out.size() - start, refs, error))
        return false;
      at = next;
    }
    if (rewrite.out.size() == header + 8)
    {
      rewrite.out.resize(header); // (nothing left of it)
      return true;
    }
    write32(rewrite.out, header + 4, uint32_t(rewrite.out.size() - header - 8));
    pad4(rewrite.out);
    return true;
  }

  // The second's LINES subsection, its file blocks naming the checksums at their new offsets.
  bool rewriteLines(std::string_view data, const Subsection& subsection, const Shift& shift, Rewrite& rewrite, std::string& error)
  {
    const size_t start = rewrite.out.size() + 8;
    rewrite.keep(data, subsection.start, subsection.end);
    if (subsection.size < 12)
      return error = "has a LINES subsection too short", false;
    const bool columns = read16(data, subsection.at + 6) & 1;
    for (size_t at = 12; at < subsection.size;)
    {
      if (subsection.size - at < 12)
        return error = "has a LINES block that ends past its subsection", false;
      uint64_t lines = read32(data, subsection.at + at + 4), blockSize = read32(data, subsection.at + at + 8);
      if (blockSize != 12 + lines * (columns ? 12 : 8) || blockSize > subsection.size - at)
        return error = "has a LINES block of a size the merge does not know", false;
      if (!raiseFile(rewrite.out, start + at, shift))
        return error = "has a LINES file offset too large", false;
      at += size_t(blockSize);
    }
    return true;
  }

  // The second's INLINEELINES subsection: its inlinees' type indices and their files' offsets raised.
  bool rewriteInlinees(std::string_view data, const Subsection& subsection, const Shift& shift, Rewrite& rewrite, std::string& error)
  {
    const size_t start = rewrite.out.size() + 8;
    rewrite.keep(data, subsection.start, subsection.end);
    if (subsection.size < 4 || read32(data, subsection.at) > 1)
      return error = "has an INLINEELINES subsection of a signature the merge does not know", false;
    const bool extraFiles = read32(data, subsection.at) == 1;
    for (size_t at = 4; at < subsection.size;)
    {
      if (subsection.size - at < (extraFiles ? 16u : 12u))
        return error = "has an INLINEELINES entry that ends past its subsection", false;
      cv::TiReference inlinee{cv::TiRefKind::IndexRef, uint32_t(at - 4), 1}; // (raise counts from a record's prefix)
      if (!shift.raise(rewrite.out.data() + start, subsection.size, llvm::ArrayRef<cv::TiReference>(inlinee), error))
        return false;
      size_t files = 1 + (extraFiles ? read32(data, subsection.at + at + 12) : 0);
      if (!raiseFile(rewrite.out, start + at + 4, shift))
        return error = "has an INLINEELINES file offset too large", false;
      size_t next = at + 12 + (extraFiles ? 4 + 4 * (files - 1) : 0);
      if (next > subsection.size)
        return error = "has an INLINEELINES entry that ends past its subsection", false;
      for (size_t k = 1; k < files; ++k)
        if (!raiseFile(rewrite.out, start + at + 16 + 4 * (k - 1), shift))
          return error = "has an INLINEELINES file offset too large", false;
      at = next;
    }
    return true;
  }

  // The subsection of kind in half's sections (outside COMDATs), where it has one: its section and the subsection.
  struct Found
  {
    int section = -1;
    Subsection subsection;
  };

  bool findShared(const CodeViewHalf& half, Found& checksums, Found& strings, std::string& error)
  {
    for (size_t i = 0; i < half.symbols.size(); ++i)
    {
      std::vector<Subsection> subsections;
      if (!subsectionsOf(half.symbols[i].data, subsections, error))
        return false;
      for (const Subsection& subsection : subsections)
      {
        Found* found = subsection.kind == uint32_t(cv::DebugSubsectionKind::FileChecksums) ? &checksums
                       : subsection.kind == uint32_t(cv::DebugSubsectionKind::StringTable) ? &strings
                                                                                            : nullptr;
        if (!found)
          continue;
        if (found->section >= 0)
          return error = "has two " + std::string(found == &checksums ? "FILECHKSMS" : "STRINGTABLE") + " subsections", false;
        if (half.symbols[i].comdat)
          return error = "has its " + std::string(found == &checksums ? "FILECHKSMS" : "STRINGTABLE") + " subsection in a COMDAT's .debug$S", false;
        found->section = int(i);
        found->subsection = subsection;
      }
    }
    return true;
  }

  void appendSubsection(std::string& out, uint32_t kind, std::string_view contents)
  {
    append32(out, kind);
    append32(out, uint32_t(contents.size()));
    out.append(contents);
    pad4(out);
  }
}

bool mergeCodeView(CodeViewHalf& first, CodeViewHalf& second, std::string& types, std::string& error)
{
  auto fail = [&](const char* which, const std::string& what)
  {
    error = std::string(which) + " object's CodeView " + what;
    return false;
  };
  Shift shift;
  if (first.hasTypes && !countTypes(first.types, shift.types, error))
    return fail("the first", error);
  if (second.hasTypes && !countTypes(second.types, shift.secondTypes, error))
    return fail("the second", error);
  if (uint64_t(FIRST_TYPE) + shift.types + shift.secondTypes > 0xffffffffu)
    return fail("the merged", "has more type records than a type index names");
  if (!first.hasTypes)
    shift.types = 0; // (the second's .debug$T stays the object's as it is)
  Found checksums[2], strings[2];
  if (!findShared(first, checksums[0], strings[0], error))
    return fail("the first", error);
  if (!findShared(second, checksums[1], strings[1], error))
    return fail("the second", error);
  // The first's checksums (their bytes to a whole word: the second's follow) and strings; where the first has neither, a
  // section of its own outside COMDATs gets them.
  std::string_view checksumBytes[2], stringBytes[2];
  for (int x = 0; x < 2; ++x)
  {
    const CodeViewHalf& half = x ? second : first;
    if (checksums[x].section >= 0)
      checksumBytes[x] = half.symbols[size_t(checksums[x].section)].data.substr(checksums[x].subsection.at, checksums[x].subsection.size);
    if (strings[x].section >= 0)
      stringBytes[x] = half.symbols[size_t(strings[x].section)].data.substr(strings[x].subsection.at, strings[x].subsection.size);
  }
  shift.checksums = uint32_t((checksumBytes[0].size() + 3) & ~size_t(3));
  shift.strings = uint32_t(stringBytes[0].size());

  // The types: the second's records appended to the first's.
  if (first.hasTypes && second.hasTypes)
  {
    types.reserve(first.types.size() + second.types.size());
    types.assign(first.types);
    llvm::SmallVector<cv::TiReference, 16> refs;
    KnownMembers known;
    for (size_t at = 4; at < second.types.size();)
    {
      const size_t size = size_t(read16(second.types, at)) + 2;
      const uint16_t kind = read16(second.types, at + 2);
      std::string_view record = second.types.substr(at, size);
      if (!knownType(kind))
        return fail("the second", "has type record kind " + std::to_string(kind) + ", which the merge does not know");
      if (kind == cv::LF_FIELDLIST)
        if (llvm::Error failed = cv::visitMemberRecordStream(bytesOf(record.substr(4)), known))
          return fail("the second", "has a field list the merge does not read: " + llvm::toString(std::move(failed)));
      refs.clear();
      cv::discoverTypeIndices(bytesOf(record), refs);
      const size_t start = types.size();
      types.append(record);
      if (!shift.raise(types.data() + start, size, refs, error))
        return fail("the second", "has a type record that " + error);
      at += size;
    }
  }

  // The second's .debug$S sections, its checksums' and strings' subsections left out (they join the first's).
  for (size_t i = 0; i < second.symbols.size(); ++i)
  {
    CodeViewSection& section = second.symbols[i];
    std::vector<Subsection> subsections;
    if (!subsectionsOf(section.data, subsections, error))
      return fail("the second", error);
    Rewrite rewrite;
    rewrite.keep(section.data, 0, 4);
    for (const Subsection& subsection : subsections)
    {
      bool done = true;
      switch (cv::DebugSubsectionKind(subsection.kind))
      {
        case cv::DebugSubsectionKind::Symbols:
          done = rewriteSymbols(section.data, subsection, shift, rewrite, error);
          break;
        case cv::DebugSubsectionKind::Lines:
          done = rewriteLines(section.data, subsection, shift, rewrite, error);
          break;
        case cv::DebugSubsectionKind::InlineeLines:
          done = rewriteInlinees(section.data, subsection, shift, rewrite, error);
          break;
        case cv::DebugSubsectionKind::FileChecksums:
        case cv::DebugSubsectionKind::StringTable:
          break;
        default:
          return fail("the second", "has subsection kind " + std::to_string(subsection.kind) + ", which the merge does not know");
      }
      if (!done)
        return fail("the second", error);
    }
    if (!rewrite.move(section.relocations))
      return fail("the second", "has a relocation in a record the merge leaves out");
    section.rewritten = true;
    section.bytes = std::move(rewrite.out);
  }

  // The second's checksums and strings appended to the first's, in the first's section that has them.
  if (checksumBytes[1].empty() && stringBytes[1].empty())
    return true;
  std::string checksumsMerged(checksumBytes[0]), stringsMerged(stringBytes[0]);
  pad4(checksumsMerged);
  // (its entries as they are, each from a whole word as LLVM's reader reads them: LINES name them by their offsets)
  const size_t secondChecksums = checksumsMerged.size();
  checksumsMerged.append(checksumBytes[1]);
  for (size_t at = 0; at < checksumBytes[1].size();)
  {
    std::string_view entries = checksumBytes[1];
    if (entries.size() - at < 6 || size_t(uint8_t(entries[at + 4])) > entries.size() - at - 6)
      return fail("the second", "has a file checksum that ends past its subsection");
    uint32_t name = read32(entries, at);
    if (uint64_t(name) + shift.strings > 0xffffffffu)
      return fail("the merged", "has a string table too large");
    write32(checksumsMerged, secondChecksums + at, name + shift.strings);
    at = (at + 6 + uint8_t(entries[at + 4]) + 3) & ~size_t(3);
  }
  stringsMerged.append(stringBytes[1]);
  int home = checksums[0].section >= 0 ? checksums[0].section : strings[0].section;
  for (size_t i = 0; home < 0 && i < first.symbols.size(); ++i)
    if (!first.symbols[i].comdat)
      home = int(i);
  if (home < 0)
    return fail("the first", "has no .debug$S section outside a COMDAT, where the second's file checksums would go");
  if (strings[0].section >= 0 && strings[0].section != home)
    return fail("the first", "has its FILECHKSMS and STRINGTABLE subsections in two sections");
  CodeViewSection& section = first.symbols[size_t(home)];
  std::vector<Subsection> subsections;
  if (!subsectionsOf(section.data, subsections, error))
    return fail("the first", error);
  Rewrite rewrite;
  rewrite.keep(section.data, 0, 4);
  bool checksumsWritten = false, stringsWritten = false;
  for (const Subsection& subsection : subsections)
    if (subsection.kind == uint32_t(cv::DebugSubsectionKind::FileChecksums))
    {
      appendSubsection(rewrite.out, subsection.kind, checksumsMerged);
      checksumsWritten = true;
    }
    else if (subsection.kind == uint32_t(cv::DebugSubsectionKind::StringTable))
    {
      appendSubsection(rewrite.out, subsection.kind, stringsMerged);
      stringsWritten = true;
    }
    else
      rewrite.keep(section.data, subsection.start, subsection.end);
  if (!checksumsWritten && !checksumsMerged.empty())
    appendSubsection(rewrite.out, uint32_t(cv::DebugSubsectionKind::FileChecksums), checksumsMerged);
  if (!stringsWritten && !stringsMerged.empty())
    appendSubsection(rewrite.out, uint32_t(cv::DebugSubsectionKind::StringTable), stringsMerged);
  if (!rewrite.move(section.relocations))
    return fail("the first", "has a relocation in its file checksums or string table");
  section.rewritten = true;
  section.bytes = std::move(rewrite.out);
  return true;
}
