// open-vcdiff's differential harness (docs/path-to-factorio.md, "open-vcdiff converts"): built once with the C++
// library and once converted with it, it must print the same bytes, and the library's messages on stderr the same
// text. The game decodes the updater's patches with VCDiffDecoder::Decode (Updater::processDiff) and links no
// encoder, so the harness writes its deltas itself (RFC 3284, with open-vcdiff's SDCH extensions) and decodes each
// as the game does and through the streaming decoder in chunks:
// - every opcode of the default code table and sizes written after it, each address mode (SELF, HERE, the NEAR
//   and SAME caches), copies from the source segment and from the target (overlapping ones too), runs, and
//   instructions of size 0;
// - windows whose source segment is the dictionary's, the target's (VCD_TARGET) or none, one or many windows;
// - the standard format and SDCH's ('S': interleaved sections, Adler-32 checksums);
// - custom code tables (VCD_CODETABLE: the caches' sizes and the table written as a delta of the default one),
//   valid ones and ones the decoder rejects;
// - headers and windows wrong in each way the decoder checks, deltas cut at every length, and random damage to
//   valid ones;
// - the decoder's limits and calls in the wrong order;
// - deltas between the files the list names, written by a greedy encoder of its own, as the updater's are.
// Each case prints whether the decoding succeeded, the size and a hash of what it decoded, and whether that is the
// target the delta was written for.
//
//   open-vcdiff LISTFILE > output.txt (harness.cmd open-vcdiff builds and compares both)
#include <open-vcdiff/google/vcdecoder.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// The instruction types (RFC 3284 5.4) and the indicators' bits (4.1, 4.2; VCD_CHECKSUM is open-vcdiff's).
static const unsigned char kNoop = 0;
static const unsigned char kAdd = 1;
static const unsigned char kRun = 2;
static const unsigned char kCopy = 3;
static const unsigned char kDecompress = 0x01;
static const unsigned char kCodeTable = 0x02;
static const unsigned char kSource = 0x01;
static const unsigned char kTarget = 0x02;
static const unsigned char kChecksum = 0x04;

static uint64_t state = 0x9E3779B97F4A7C15ull;

static uint32_t nextRandom()
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (uint32_t)(state >> 32);
}

// A number below n (0 when n is 0).
static uint32_t below(uint32_t n)
{
  return n == 0 ? 0 : nextRandom() % n;
}

static bool chance(uint32_t percent)
{
  return below(100) < percent;
}

static uint64_t hashOf(const std::string& bytes)
{
  uint64_t hash = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < bytes.size(); ++i)
  {
    hash ^= (unsigned char)bytes[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

// open-vcdiff's checksum: zlib's adler32 started at 0 (checksum.h's kNoPartialChecksum), not at Adler-32's 1.
static uint32_t checksumOf(const std::string& bytes, size_t start, size_t length)
{
  uint32_t a = 0;
  uint32_t b = 0;
  for (size_t i = start; i < start + length; ++i)
  {
    a = (a + (unsigned char)bytes[i]) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

// A variable-length integer (RFC 3284 2): base 128, the most significant digit first, each but the last with its
// top bit set; padding more digits of 0 before it, which the decoder accepts.
static void putVarint(std::string& out, uint64_t value, int padding)
{
  unsigned char digits[10];
  int count = 0;
  digits[count++] = (unsigned char)(value & 0x7F);
  value >>= 7;
  while (value != 0)
  {
    digits[count++] = (unsigned char)((value & 0x7F) | 0x80);
    value >>= 7;
  }
  for (int i = 0; i < padding; ++i)
    out += (char)0x80;
  while (count > 0)
    out += (char)digits[--count];
}

static void putVarint(std::string& out, uint64_t value)
{
  putVarint(out, value, chance(3) ? 1 + (int)below(3) : 0);
}

static void randomBytes(std::string& out, size_t count)
{
  for (size_t i = 0; i < count; ++i)
    out += (char)below(256);
}

// A code table (RFC 3284 5.5): the instructions each opcode stands for, in VCDiffCodeTableData's order, the
// order a custom one is written in.
struct CodeTable
{
  unsigned char inst1[256];
  unsigned char inst2[256];
  unsigned char size1[256];
  unsigned char size2[256];
  unsigned char mode1[256];
  unsigned char mode2[256];
};

static void setOpcode(CodeTable& table, int opcode, unsigned char inst1, unsigned char size1, unsigned char mode1,
                      unsigned char inst2, unsigned char size2, unsigned char mode2)
{
  table.inst1[opcode] = inst1;
  table.size1[opcode] = size1;
  table.mode1[opcode] = mode1;
  table.inst2[opcode] = inst2;
  table.size2[opcode] = size2;
  table.mode2[opcode] = mode2;
}

// RFC 3284 5.6's default code table, as the RFC lays it out.
static void defaultTable(CodeTable& table)
{
  int opcode = 0;
  setOpcode(table, opcode++, kRun, 0, 0, kNoop, 0, 0);
  setOpcode(table, opcode++, kAdd, 0, 0, kNoop, 0, 0);
  for (int size = 1; size <= 17; ++size)
    setOpcode(table, opcode++, kAdd, (unsigned char)size, 0, kNoop, 0, 0);
  for (int mode = 0; mode <= 8; ++mode)
  {
    setOpcode(table, opcode++, kCopy, 0, (unsigned char)mode, kNoop, 0, 0);
    for (int size = 4; size <= 18; ++size)
      setOpcode(table, opcode++, kCopy, (unsigned char)size, (unsigned char)mode, kNoop, 0, 0);
  }
  for (int mode = 0; mode <= 5; ++mode)
    for (int addSize = 1; addSize <= 4; ++addSize)
      for (int copySize = 4; copySize <= 6; ++copySize)
        setOpcode(table, opcode++, kAdd, (unsigned char)addSize, 0, kCopy, (unsigned char)copySize, (unsigned char)mode);
  for (int mode = 6; mode <= 8; ++mode)
    for (int addSize = 1; addSize <= 4; ++addSize)
      setOpcode(table, opcode++, kAdd, (unsigned char)addSize, 0, kCopy, 4, (unsigned char)mode);
  for (int mode = 0; mode <= 8; ++mode)
    setOpcode(table, opcode++, kCopy, 4, (unsigned char)mode, kAdd, 1, 0);
}

static std::string tableBytes(const CodeTable& table)
{
  std::string bytes;
  const unsigned char* parts[6] = {table.inst1, table.inst2, table.size1, table.size2, table.mode1, table.mode2};
  for (int part = 0; part < 6; ++part)
    for (int opcode = 0; opcode < 256; ++opcode)
      bytes += (char)parts[part][opcode];
  return bytes;
}

static bool opcodeValid(unsigned char inst, unsigned char size, unsigned char mode, int lastMode)
{
  return inst <= kCopy && mode <= lastMode && !(inst == kNoop && size != 0) && !(inst != kCopy && mode != 0);
}

// Whether the decoder takes the table (VCDiffCodeTableData::Validate): where it does not, it says why and
// decodes the windows with the default table.
static bool tableValid(const CodeTable& table, int lastMode)
{
  // (caches the decoder refuses, over 254 modes, fail the decoding before the table is checked)
  if (lastMode > 255)
    return false;
  bool valid = true;
  bool hasSizeZero[3 + 256];
  int typesAndModes = kCopy + lastMode + 1;
  for (int i = 0; i < typesAndModes; ++i)
    hasSizeZero[i] = false;
  for (int opcode = 0; opcode < 256; ++opcode)
  {
    if (!opcodeValid(table.inst1[opcode], table.size1[opcode], table.mode1[opcode], lastMode) ||
        !opcodeValid(table.inst2[opcode], table.size2[opcode], table.mode2[opcode], lastMode))
      valid = false;
    if (table.size1[opcode] == 0 && table.inst2[opcode] == kNoop && table.inst1[opcode] + table.mode1[opcode] < typesAndModes)
      hasSizeZero[table.inst1[opcode] + table.mode1[opcode]] = true;
  }
  for (int i = 1; i < typesAndModes; ++i)
    if (!hasSizeZero[i])
      valid = false;
  return valid;
}

// One instruction of a window, as decoded: a COPY's address and mode, the bytes an ADD adds, a RUN's byte.
struct Instruction
{
  unsigned char type = kNoop;
  uint32_t size = 0;
  unsigned char mode = 0;
  uint32_t address = 0;
  uint64_t encodedAddress = 0;
  std::string bytes;
};

// The address caches (RFC 3284 5.3), as the decoder keeps them.
struct AddressCache
{
  int nearSize = 4;
  int sameSize = 3;
  std::vector<int32_t> nearAddresses;
  std::vector<int32_t> sameAddresses;
  int nextSlot = 0;

  void init(int nearCacheSize, int sameCacheSize)
  {
    this->nearSize = nearCacheSize;
    this->sameSize = sameCacheSize;
    this->nearAddresses.assign(nearCacheSize > 0 ? nearCacheSize : 0, 0);
    this->sameAddresses.assign(sameCacheSize > 0 ? sameCacheSize * 256 : 0, 0);
    this->nextSlot = 0;
  }

  void update(int32_t address)
  {
    if (this->nearSize > 0)
    {
      this->nearAddresses[this->nextSlot] = address;
      this->nextSlot = (this->nextSlot + 1) % this->nearSize;
    }
    if (this->sameSize > 0)
      this->sameAddresses[address % (this->sameSize * 256)] = address;
  }

  int lastMode() const { return 1 + this->nearSize + this->sameSize; }
  bool isSame(int mode) const { return mode >= 2 + this->nearSize; }

  // Picks a mode that addresses `address` from `here` and what it writes for it; `best` picks the shortest.
  unsigned char choose(int32_t address, int32_t here, bool best, uint64_t* encoded)
  {
    unsigned char modes[260];
    uint64_t values[260];
    int count = 0;
    modes[count] = 0;
    values[count++] = (uint64_t)address;
    modes[count] = 1;
    values[count++] = (uint64_t)(here - address);
    for (int i = 0; i < this->nearSize; ++i)
      if (address >= this->nearAddresses[i])
      {
        modes[count] = (unsigned char)(2 + i);
        values[count++] = (uint64_t)(address - this->nearAddresses[i]);
      }
    if (this->sameSize > 0)
    {
      int slot = address % (this->sameSize * 256);
      if (this->sameAddresses[slot] == address)
      {
        modes[count] = (unsigned char)(2 + this->nearSize + slot / 256);
        values[count++] = (uint64_t)(slot % 256);
      }
    }
    int pick = (int)below((uint32_t)count);
    if (best)
      for (int i = 0; i < count; ++i)
        if (this->isSame(modes[i]) || values[i] < values[pick])
          pick = i;
    *encoded = values[pick];
    return modes[pick];
  }
};

// What a window's writer may be told to get wrong, each the way one of the decoder's checks finds.
struct Faults
{
  unsigned char indicatorBits = 0;  // set in the window indicator
  int64_t sourceLength = 0;         // added to the source segment's length
  int64_t sourcePosition = 0;       // added to its position
  int64_t deltaLength = 0;          // added to the delta encoding's length
  int64_t targetLength = 0;         // added to the target window's length
  unsigned char deltaIndicator = 0;
  int64_t dataLength = 0;
  int64_t instructionsLength = 0;
  int64_t addressesLength = 0;
  uint32_t checksumXor = 0;
  uint64_t checksumValue = 0;       // written instead of the checksum, when not 0
  std::string extraData;            // appended to the sections
  std::string extraInstructions;
  std::string extraAddresses;
};

// The opcodes of a table that write an instruction (alone, or as the first of two) or two.
struct Opcodes
{
  const CodeTable* table = nullptr;

  bool matches(unsigned char inst, unsigned char size, unsigned char mode, const Instruction& instruction) const
  {
    return inst == instruction.type && mode == (instruction.type == kCopy ? instruction.mode : 0) &&
           (size == 0 || size == instruction.size);
  }

  // An opcode for the instruction alone, -1 for none: the table's first instruction with its second a NOOP, or a
  // NOOP and then it.
  int single(const Instruction& instruction) const
  {
    int found[256];
    int count = 0;
    for (int opcode = 0; opcode < 256; ++opcode)
    {
      const CodeTable& t = *this->table;
      if ((t.inst2[opcode] == kNoop && this->matches(t.inst1[opcode], t.size1[opcode], t.mode1[opcode], instruction)) ||
          (t.inst1[opcode] == kNoop && this->matches(t.inst2[opcode], t.size2[opcode], t.mode2[opcode], instruction)))
        found[count++] = opcode;
    }
    return count == 0 ? -1 : found[below((uint32_t)count)];
  }

  // An opcode for the two in a row, -1 for none.
  int pair(const Instruction& first, const Instruction& second) const
  {
    int found[256];
    int count = 0;
    for (int opcode = 0; opcode < 256; ++opcode)
    {
      const CodeTable& t = *this->table;
      if (t.inst1[opcode] != kNoop && t.inst2[opcode] != kNoop &&
          this->matches(t.inst1[opcode], t.size1[opcode], t.mode1[opcode], first) &&
          this->matches(t.inst2[opcode], t.size2[opcode], t.mode2[opcode], second))
        found[count++] = opcode;
    }
    return count == 0 ? -1 : found[below((uint32_t)count)];
  }

  // An opcode that is two NOOPs, -1 for none (a custom table's: the decoder reads on past it).
  int noop() const
  {
    for (int opcode = 0; opcode < 256; ++opcode)
      if (this->table->inst1[opcode] == kNoop && this->table->inst2[opcode] == kNoop)
        return opcode;
    return -1;
  }
};

// A delta file being written: its header, then its windows, each decoding to the next part of the target.
struct DeltaWriter
{
  std::string delta;
  std::string target;            // what the windows decode to, one after another
  bool sdch = false;             // version 'S': interleaved windows and checksums
  CodeTable table;               // the windows' code table (the default, or a custom one the decoder takes)
  AddressCache cache;
  int nearSize = 4;
  int sameSize = 3;
  int windows = 0;
  size_t largestWindow = 0;      // the longest window's target, in bytes

  void header(bool sdchFormat, unsigned char indicator)
  {
    this->sdch = sdchFormat;
    this->delta += (char)0xD6;
    this->delta += (char)0xC3;
    this->delta += (char)0xC4;
    this->delta += (char)(sdchFormat ? 'S' : 0);
    this->delta += (char)indicator;
    defaultTable(this->table);
  }

  // The header with a custom code table: its caches' sizes, then the table as a delta of the default one
  // (`custom`, written by its own writer). The windows use it where the decoder takes it.
  void customHeader(bool sdchFormat, int nearCacheSize, int sameCacheSize, const CodeTable& custom, const std::string& tableDelta)
  {
    this->header(sdchFormat, kCodeTable);
    putVarint(this->delta, (uint64_t)nearCacheSize);
    putVarint(this->delta, (uint64_t)sameCacheSize);
    this->delta += tableDelta;
    this->nearSize = nearCacheSize;
    this->sameSize = sameCacheSize;
    if (tableValid(custom, 1 + nearCacheSize + sameCacheSize))
      this->table = custom;
  }

  // A window decoding to `instructions` against the source segment; `interleaved` in an SDCH delta writes its
  // sections as one.
  void window(unsigned char sourceKind, uint32_t sourceLength, uint32_t sourcePosition,
              const std::vector<Instruction>& instructions, bool interleaved, bool checksum, const Faults& faults)
  {
    std::string windowTarget;
    for (size_t i = 0; i < instructions.size(); ++i)
      windowTarget += instructions[i].bytes;
    this->encodeWindow(sourceKind, sourceLength, sourcePosition, instructions, windowTarget, interleaved, checksum, faults);
  }

  void encodeWindow(unsigned char sourceKind, uint32_t sourceLength, uint32_t sourcePosition,
                    const std::vector<Instruction>& instructions, const std::string& windowTarget, bool interleaved,
                    bool checksum, const Faults& faults)
  {
    Opcodes opcodes;
    opcodes.table = &this->table;
    std::string data;
    std::string codes;
    std::string addresses;
    bool asOne = this->sdch && interleaved;
    int noop = opcodes.noop();
    for (size_t i = 0; i < instructions.size(); ++i)
    {
      if (noop >= 0 && chance(5))
        codes += (char)noop;
      const Instruction& first = instructions[i];
      int opcode = -1;
      if (i + 1 < instructions.size() && chance(70))
        opcode = opcodes.pair(first, instructions[i + 1]);
      int count = 2;
      if (opcode < 0)
      {
        opcode = opcodes.single(first);
        count = 1;
      }
      if (opcode < 0)
      {
        fprintf(stderr, "harness: no opcode for instruction type %d size %u mode %d\n", first.type, first.size, first.mode);
        exit(3);
      }
      codes += (char)opcode;
      for (int k = 0; k < count; ++k)
      {
        const Instruction& instruction = instructions[i + k];
        bool second = k == 1 || (count == 1 && this->table.inst1[opcode] == kNoop);
        unsigned char size = second ? this->table.size2[opcode] : this->table.size1[opcode];
        if (size == 0)
          putVarint(codes, instruction.size);
        std::string payload;
        if (instruction.type == kAdd)
          payload = instruction.bytes;
        else if (instruction.type == kRun)
          payload = instruction.size == 0 ? std::string(1, (char)below(256)) : instruction.bytes.substr(0, 1);
        if (instruction.type == kCopy)
        {
          std::string address;
          if (this->cacheIsSame(instruction.mode))
            address += (char)instruction.encodedAddress;
          else
            putVarint(address, instruction.encodedAddress);
          if (asOne)
            codes += address;
          else
            addresses += address;
        }
        else if (asOne)
          codes += payload;
        else
          data += payload;
      }
      i += (size_t)(count - 1);
    }
    data += faults.extraData;
    codes += faults.extraInstructions;
    addresses += faults.extraAddresses;
    unsigned char indicator = (unsigned char)(sourceKind | faults.indicatorBits);
    if (this->sdch && checksum)
      indicator |= kChecksum;
    std::string encoding;
    putVarint(encoding, (uint64_t)((int64_t)windowTarget.size() + faults.targetLength));
    encoding += (char)faults.deltaIndicator;
    putVarint(encoding, (uint64_t)((int64_t)data.size() + faults.dataLength));
    putVarint(encoding, (uint64_t)((int64_t)codes.size() + faults.instructionsLength));
    putVarint(encoding, (uint64_t)((int64_t)addresses.size() + faults.addressesLength));
    if ((indicator & kChecksum) && this->sdch)
    {
      uint32_t sum = checksumOf(windowTarget, 0, windowTarget.size()) ^ faults.checksumXor;
      putVarint(encoding, faults.checksumValue != 0 ? faults.checksumValue : sum);
    }
    encoding += data;
    encoding += codes;
    encoding += addresses;
    this->delta += (char)indicator;
    if (sourceKind != 0)
    {
      putVarint(this->delta, (uint64_t)((int64_t)sourceLength + faults.sourceLength));
      putVarint(this->delta, (uint64_t)((int64_t)sourcePosition + faults.sourcePosition));
    }
    putVarint(this->delta, (uint64_t)((int64_t)encoding.size() + faults.deltaLength));
    this->delta += encoding;
    this->target += windowTarget;
    ++this->windows;
    if (windowTarget.size() > this->largestWindow)
      this->largestWindow = windowTarget.size();
  }

  bool cacheIsSame(unsigned char mode) const { return mode >= 2 + this->nearSize && mode <= 1 + this->nearSize + this->sameSize; }
};

// The instructions of a window of `length` bytes against `source` (its source segment's bytes): random ones, in
// the kinds and sizes `style` favors (0 small ones, which the table's pairs write; 1 any; 2 long copies). Each
// COPY's mode is chosen as the decoder's caches stand when it reaches it.
static std::vector<Instruction> randomInstructions(const std::string& source, uint32_t length, int style, AddressCache& cache,
                                                   bool best)
{
  std::vector<Instruction> instructions;
  std::string window;
  while (window.size() < length)
  {
    uint32_t remaining = length - (uint32_t)window.size();
    Instruction instruction;
    uint32_t kind = below(100);
    instruction.type = kind < 30 ? kAdd : kind < 42 ? kRun : kCopy;
    uint32_t sizeKind = below(100);
    uint32_t size = style == 0 ? 1 + below(6) : sizeKind < 50 ? 1 + below(6) : sizeKind < 80 ? 7 + below(34) : 41 + below(600);
    if (style == 2 && instruction.type == kCopy)
      size = 20 + below(2000);
    if (chance(3))
      size = 0;
    if (size > remaining)
      size = remaining;
    instruction.size = size;
    int32_t here = (int32_t)(source.size() + window.size());
    if (instruction.type == kCopy && here == 0)
      instruction.type = kAdd;
    if (instruction.type == kAdd)
    {
      if (!window.empty() && chance(30))
        for (uint32_t i = 0; i < size; ++i)
          instruction.bytes += window[below((uint32_t)window.size())];
      else
        randomBytes(instruction.bytes, size);
    }
    else if (instruction.type == kRun)
      instruction.bytes = std::string(size, (char)(chance(50) ? 0 : below(256)));
    else
    {
      int32_t address = 0;
      if (!source.empty() && (window.empty() || chance(60)))
        address = (int32_t)below((uint32_t)source.size());
      else
        address = (int32_t)(source.size() + below((uint32_t)window.size()));
      if (chance(10))
        address = here - 1 - (int32_t)below(here < 8 ? (uint32_t)here : 8u);
      instruction.address = (uint32_t)address;
      instruction.mode = cache.choose(address, here, best, &instruction.encodedAddress);
      cache.update(address);
      // (byte by byte: a copy may read what it writes, as the decoder's does)
      std::string copied = window;
      for (uint32_t i = 0; i < size; ++i)
      {
        size_t at = (size_t)address + i;
        copied += at < source.size() ? source[at] : copied[at - source.size()];
      }
      instruction.bytes = copied.substr(window.size());
    }
    window += instruction.bytes;
    instructions.push_back(instruction);
  }
  return instructions;
}

static std::string randomDictionary(uint32_t size)
{
  std::string dictionary;
  uint32_t style = below(4);
  static const char* const words[] = {"entity", "recipe", "item", "fluid", "technology", "=", "\n", " ", "[", "]", "{", "}",
                                      "0", "1"};
  while (dictionary.size() < size)
  {
    if (style == 0)
      dictionary += (char)below(256);
    else if (style == 1)
      dictionary += words[below(14)];
    else if (style == 2)
      dictionary += chance(90) ? (char)0 : (char)below(256);
    else
      dictionary += (char)('a' + below(4));
  }
  return dictionary.substr(0, size);
}

static int caseCount = 0;
static int decodedCount = 0;
static int matchedCount = 0;

// The game's way (VCDiffDecoder::Decode, a decoder of its own each time), then the streaming decoder in chunks of
// `chunk` bytes (0: one chunk; -1: random sizes up to 64), with the given limits.
struct Limits
{
  size_t maximumFileSize = 0;  // 0: the decoder's default
  size_t maximumWindowSize = 0;
  int allowTarget = -1;        // -1: the default (allowed)
};

static void decodeStreaming(const std::string& dictionary, const std::string& delta, int chunk, const Limits& limits,
                            open_vcdiff::VCDiffStreamingDecoder& decoder, bool* ok, std::string* output, size_t* failedAt)
{
  if (limits.maximumFileSize != 0)
    decoder.SetMaximumTargetFileSize(limits.maximumFileSize);
  if (limits.maximumWindowSize != 0)
    decoder.SetMaximumTargetWindowSize(limits.maximumWindowSize);
  if (limits.allowTarget >= 0)
    decoder.SetAllowVcdTarget(limits.allowTarget == 1);
  decoder.StartDecoding(dictionary.data(), dictionary.size());
  size_t at = 0;
  *ok = true;
  *failedAt = 0;
  while (at < delta.size() || (at == 0 && delta.empty()))
  {
    size_t length = chunk == 0 ? delta.size() : chunk < 0 ? 1 + below(64) : (size_t)chunk;
    if (length > delta.size() - at)
      length = delta.size() - at;
    if (!decoder.DecodeChunk(delta.data() + at, length, output))
    {
      *ok = false;
      *failedAt = at + length;
      return;
    }
    at += length;
    if (delta.empty())
      break;
  }
  *ok = decoder.FinishDecoding();
  if (!*ok)
    *failedAt = delta.size() + 1;
}

static void decodeCase(const char* label, const std::string& dictionary, const std::string& delta, const std::string* expected,
                       int chunks, const Limits& limits)
{
  ++caseCount;
  // (the library's messages on stderr follow the number of their case)
  fprintf(stderr, "case %d\n", caseCount);
  std::string output = "left from before";
  bool ok = false;
  if (limits.maximumFileSize == 0 && limits.maximumWindowSize == 0 && limits.allowTarget < 0)
  {
    open_vcdiff::VCDiffDecoder decoder;
    ok = decoder.Decode(dictionary.data(), dictionary.size(), delta, &output);
  }
  else
  {
    open_vcdiff::VCDiffStreamingDecoder decoder;
    size_t failedAt = 0;
    output.clear();
    decodeStreaming(dictionary, delta, 0, limits, decoder, &ok, &output, &failedAt);
  }
  decodedCount += ok ? 1 : 0;
  bool matched = ok && expected && output == *expected;
  matchedCount += matched ? 1 : 0;
  printf("%d %s: %s %u bytes %016llx%s", caseCount, label, ok ? "decoded" : "failed", (unsigned)output.size(),
         (unsigned long long)hashOf(output), expected ? (matched ? ", the target" : ", not the target") : "");
  static const int sizes[] = {1, 2, 3, 7, 16, 61, 255, -1};
  for (int c = 0; c < chunks && c < 8; ++c)
  {
    open_vcdiff::VCDiffStreamingDecoder decoder;
    std::string streamed;
    bool streamedOk = false;
    size_t failedAt = 0;
    decodeStreaming(dictionary, delta, sizes[c], limits, decoder, &streamedOk, &streamed, &failedAt);
    if (streamedOk != ok || streamed != output)
      printf("; in chunks of %d: %s at %u, %u bytes %016llx", sizes[c], streamedOk ? "decoded" : "failed", (unsigned)failedAt,
             (unsigned)streamed.size(), (unsigned long long)hashOf(streamed));
  }
  printf("\n");
}

static void decodeCase(const char* label, const std::string& dictionary, const DeltaWriter& writer, int chunks)
{
  Limits limits;
  decodeCase(label, dictionary, writer.delta, &writer.target, chunks, limits);
}

// A delta of `windowCount` random windows against the dictionary.
static DeltaWriter randomDelta(const std::string& dictionary, bool sdch, int windowCount, int style)
{
  DeltaWriter writer;
  writer.header(sdch, 0);
  writer.cache.init(writer.nearSize, writer.sameSize);
  for (int w = 0; w < windowCount; ++w)
  {
    writer.cache.init(writer.nearSize, writer.sameSize);
    uint32_t kind = below(10);
    unsigned char sourceKind = 0;
    uint32_t sourceLength = 0;
    uint32_t sourcePosition = 0;
    std::string source;
    if (kind < 6 && !dictionary.empty())
    {
      sourceKind = kSource;
      sourceLength = below((uint32_t)dictionary.size() + 1);
      sourcePosition = below((uint32_t)dictionary.size() - sourceLength + 1);
      if (sourceLength == 0)
        sourcePosition = 0;
      source = dictionary.substr(sourcePosition, sourceLength);
    }
    else if (kind < 8 && !writer.target.empty())
    {
      sourceKind = kTarget;
      sourceLength = below((uint32_t)writer.target.size() + 1);
      sourcePosition = below((uint32_t)writer.target.size() - sourceLength + 1);
      if (sourceLength == 0)
        sourcePosition = 0;
      source = writer.target.substr(sourcePosition, sourceLength);
    }
    uint32_t length = chance(5) ? 0 : 1 + below(chance(20) ? 20000 : 1500);
    std::vector<Instruction> instructions = randomInstructions(source, length, style, writer.cache, false);
    Faults none;
    writer.window(sourceKind, sourceLength, sourcePosition, instructions, chance(70), chance(60), none);
  }
  return writer;
}

static void randomDeltas()
{
  for (int i = 0; i < 700; ++i)
  {
    std::string dictionary = randomDictionary(chance(10) ? 0 : below(chance(30) ? 30000 : 3000));
    bool sdch = chance(50);
    int windowCount = chance(40) ? 1 : chance(10) ? 0 : 2 + (int)below(6);
    DeltaWriter writer = randomDelta(dictionary, sdch, windowCount, (int)below(3));
    char label[96];
    snprintf(label, sizeof(label), "random %s, %d windows, %u-byte dictionary", sdch ? "sdch" : "standard", windowCount,
             (unsigned)dictionary.size());
    decodeCase(label, dictionary, writer, i < 120 ? 8 : 2);
  }
}

// Each opcode of the default table, alone in a window and among others.
static void everyOpcode()
{
  CodeTable table;
  defaultTable(table);
  std::string dictionary = randomDictionary(600);
  for (int opcode = 0; opcode < 256; ++opcode)
    for (int sdch = 0; sdch < 2; ++sdch)
    {
      DeltaWriter writer;
      writer.header(sdch == 1, 0);
      writer.cache.init(4, 3);
      // a target written by instructions of the opcode's kinds and sizes, so that the writer's pairing finds it
      std::vector<Instruction> instructions;
      std::string window;
      std::string source = dictionary;
      for (int k = 0; k < 2; ++k)
      {
        unsigned char inst = k == 0 ? table.inst1[opcode] : table.inst2[opcode];
        if (inst == kNoop)
          continue;
        Instruction instruction;
        instruction.type = inst;
        instruction.size = (k == 0 ? table.size1[opcode] : table.size2[opcode]);
        if (instruction.size == 0)
          instruction.size = 1 + below(40);
        int32_t here = (int32_t)(source.size() + window.size());
        if (inst == kAdd)
          randomBytes(instruction.bytes, instruction.size);
        else if (inst == kRun)
          instruction.bytes = std::string(instruction.size, (char)below(256));
        else
        {
          unsigned char wanted = k == 0 ? table.mode1[opcode] : table.mode2[opcode];
          // an address the wanted mode can write: for a NEAR mode, past its cached address (0 at the start); for a
          // SAME mode, one its cache holds (0 at the start, in slot 0 of its first block)
          int32_t address = (int32_t)below((uint32_t)here);
          if (wanted >= 6)
            address = 0;
          instruction.address = (uint32_t)address;
          instruction.mode = wanted;
          if (wanted == 0)
            instruction.encodedAddress = (uint64_t)address;
          else if (wanted == 1)
            instruction.encodedAddress = (uint64_t)(here - address);
          else if (wanted < 6)
            instruction.encodedAddress = (uint64_t)(address - writer.cache.nearAddresses[wanted - 2]);
          else
            instruction.encodedAddress = (uint64_t)(address % 256);
          if (wanted >= 6 && writer.cache.sameAddresses[(wanted - 6) * 256] != 0)
            continue;
          if (wanted >= 6 && wanted != 6)
          {
            // (blocks 1 and 2 of the SAME cache hold 0 at slots 256 and 512 only once an address there was used)
            instruction.mode = 6;
          }
          writer.cache.update(address);
          std::string copied = window;
          for (uint32_t i = 0; i < instruction.size; ++i)
          {
            size_t at = (size_t)address + i;
            copied += at < source.size() ? source[at] : copied[at - source.size()];
          }
          instruction.bytes = copied.substr(window.size());
        }
        window += instruction.bytes;
        instructions.push_back(instruction);
      }
      // and random ones after it
      std::vector<Instruction> more = randomInstructions(source + window, 200, 0, writer.cache, false);
      std::string moreBytes;
      for (size_t m = 0; m < more.size(); ++m)
        moreBytes += more[m].bytes;
      // (the random ones address the source and this window's start as one segment: written against the
      // window's own start, they are the same addresses)
      for (size_t m = 0; m < more.size(); ++m)
        instructions.push_back(more[m]);
      Faults none;
      writer.window(kSource, (uint32_t)source.size(), 0, instructions, sdch == 1, sdch == 1, none);
      char label[64];
      snprintf(label, sizeof(label), "opcode %d %s", opcode, sdch ? "sdch" : "standard");
      decodeCase(label, dictionary, writer, opcode < 8 ? 8 : 1);
    }
}

// Each address mode at many addresses, with the caches full of earlier ones.
static void addressModes()
{
  for (int round = 0; round < 60; ++round)
  {
    std::string dictionary = randomDictionary(1 + below(5000));
    DeltaWriter writer;
    writer.header(round % 2 == 1, 0);
    writer.cache.init(4, 3);
    std::vector<Instruction> instructions = randomInstructions(dictionary, 4000 + below(4000), 1, writer.cache, round % 3 == 0);
    Faults none;
    writer.window(kSource, (uint32_t)dictionary.size(), 0, instructions, round % 4 < 2, true, none);
    char label[64];
    snprintf(label, sizeof(label), "address modes %d", round);
    decodeCase(label, dictionary, writer, 2);
  }
}

// The faults of a window header and its sections, one at a time, in both formats.
static void windowFaults()
{
  const char* names[] = {"indicator source and target", "source length past the dictionary", "source position past it",
                         "source end past it", "delta length too long", "delta length too short", "target length too long",
                         "target length too short", "delta indicator data compression",
                         "delta indicator instructions compression", "delta indicator addresses compression",
                         "data length too long", "data length too short", "instructions length too long",
                         "instructions length too short", "addresses length too long", "addresses length too short",
                         "wrong checksum", "checksum past 32 bits", "data left over", "instructions left over",
                         "addresses left over", "an instruction past the window", "indicator's other bits",
                         "source length past 31 bits", "target length past 31 bits", "address past here", "here before 0",
                         "size not a varint", "size past 31 bits", "source position past 31 bits", "checksum not a varint",
                         "the largest checksum"};
  int faultCount = (int)(sizeof(names) / sizeof(names[0]));
  for (int fault = 0; fault < faultCount; ++fault)
    for (int variant = 0; variant < 4; ++variant)
    {
      std::string dictionary = randomDictionary(200 + below(800));
      DeltaWriter writer;
      bool sdch = variant >= 2;
      writer.header(sdch, 0);
      writer.cache.init(4, 3);
      // a good window first, then the faulty one
      std::vector<Instruction> good = randomInstructions(dictionary, 300, 1, writer.cache, false);
      Faults none;
      writer.window(kSource, (uint32_t)dictionary.size(), 0, good, variant % 2 == 1, true, none);
      writer.cache.init(4, 3);
      std::vector<Instruction> instructions = randomInstructions(dictionary, 1 + below(500), 1, writer.cache, false);
      Faults f;
      uint32_t sourceLength = (uint32_t)dictionary.size();
      uint32_t sourcePosition = 0;
      switch (fault)
      {
        case 0: f.indicatorBits = kTarget; break;
        case 1: f.sourceLength = 1; break;
        case 2: f.sourcePosition = (int64_t)dictionary.size() + (int64_t)below(3); sourceLength = 1; break;
        case 3: f.sourcePosition = 1 + (int64_t)below(5); break;
        case 4: f.deltaLength = 1 + (int64_t)below(3); break;
        case 5: f.deltaLength = -1 - (int64_t)below(3); break;
        case 6: f.targetLength = 1 + (int64_t)below(3); break;
        case 7: f.targetLength = -1; break;
        case 8: f.deltaIndicator = 0x01; break;
        case 9: f.deltaIndicator = 0x02; break;
        case 10: f.deltaIndicator = 0x04 | (unsigned char)(below(2) << 4); break;
        case 11: f.dataLength = 1; break;
        case 12: f.dataLength = -1; break;
        case 13: f.instructionsLength = 1; break;
        case 14: f.instructionsLength = -1; break;
        case 15: f.addressesLength = 1; break;
        case 16: f.addressesLength = -1; break;
        case 17: f.checksumXor = 1u << below(32); break;
        case 18: f.checksumValue = 0x100000000ull + below(1000); break;
        case 19: f.extraData = "x"; break;
        case 20: f.extraInstructions = std::string(1, (char)1); break;
        case 21: f.extraAddresses = std::string(1, (char)5); break;
        case 22: f.targetLength = -(int64_t)instructions.back().bytes.size() / 2 - 1; break;
        case 23: f.indicatorBits = (unsigned char)(0x08 << below(5)); break;
        case 24: f.sourceLength = 0x80000000ll - (int64_t)sourceLength; break;
        case 25: f.targetLength = 0x80000000ll; break;
        case 26:
        {
          Instruction copy;
          copy.type = kCopy;
          copy.size = 4;
          copy.mode = 0;
          copy.encodedAddress = (uint64_t)sourceLength + 1000000;
          copy.bytes = "past";  // (counted in the window's length, so that the decoder reaches it)
          instructions.push_back(copy);
          break;
        }
        case 27:
        {
          Instruction copy;
          copy.type = kCopy;
          copy.size = 4;
          copy.mode = 1;
          copy.encodedAddress = (uint64_t)sourceLength + 5000000;
          copy.bytes = "past";
          instructions.push_back(copy);
          break;
        }
        case 28:
        {
          // an ADD whose size is six digits of a varint, past what an int32 takes (after the window's other
          // instructions, which leave a byte of its length to decode)
          f.extraInstructions = std::string(1, (char)1) + std::string(5, (char)0xFF) + std::string(1, (char)0x7F);
          f.targetLength = 1;
          break;
        }
        case 29:
        {
          f.extraInstructions = std::string(1, (char)1);
          putVarint(f.extraInstructions, 0x80000000ull);
          f.targetLength = 1;
          break;
        }
        case 30: f.sourcePosition = 0x80000000ll; break;
        case 31: f.checksumValue = 0xFFFFFFFFFFFFFFFFull; break;
        case 32: f.checksumValue = 0xFFFFFFFFull; break;  // (32 bits, so wrong only as a checksum: no Adler-32 is it)
      }
      writer.window(kSource, sourceLength, sourcePosition, instructions, variant % 2 == 1, true, f);
      char label[96];
      snprintf(label, sizeof(label), "fault %s, %s%s", names[fault], sdch ? "sdch" : "standard",
               variant % 2 == 1 && sdch ? " interleaved" : "");
      Limits limits;
      decodeCase(label, dictionary, writer.delta, &writer.target, 3, limits);
    }
}

// The delta file's header: magic, version and indicator, each wrong, and the header cut short.
static void headerFaults()
{
  std::string dictionary = randomDictionary(500);
  DeltaWriter good = randomDelta(dictionary, false, 2, 1);
  Limits limits;
  for (int byte = 0; byte < 5; ++byte)
    for (int value = 0; value < 256; ++value)
    {
      if (byte < 3 && value % 17 != 0 && value != 0xD6 - 1 && value != 0xC3 + 1)
        continue;
      std::string delta = good.delta;
      delta[byte] = (char)value;
      char label[64];
      snprintf(label, sizeof(label), "header byte %d %d", byte, value);
      decodeCase(label, dictionary, delta, &good.target, byte == 4 ? 1 : 0, limits);
    }
  for (size_t length = 0; length <= 12 && length <= good.delta.size(); ++length)
  {
    char label[64];
    snprintf(label, sizeof(label), "header cut at %u", (unsigned)length);
    decodeCase(label, dictionary, good.delta.substr(0, length), &good.target, 8, limits);
  }
}

// Every length of a few deltas: cut there, each a delta the decoder cannot finish (or an empty one).
static void truncations()
{
  for (int round = 0; round < 6; ++round)
  {
    std::string dictionary = randomDictionary(300);
    DeltaWriter writer = randomDelta(dictionary, round % 2 == 1, 1 + round / 2, 0);
    Limits limits;
    for (size_t length = 0; length < writer.delta.size(); length += (writer.delta.size() > 400 ? 1 + below(7) : 1))
    {
      char label[64];
      snprintf(label, sizeof(label), "cut %d at %u of %u", round, (unsigned)length, (unsigned)writer.delta.size());
      decodeCase(label, dictionary, writer.delta.substr(0, length), &writer.target, length % 5 == 0 ? 2 : 0, limits);
    }
  }
}

// Random damage to valid deltas: bytes changed, inserted, removed, and parts repeated.
static void damage()
{
  for (int round = 0; round < 250; ++round)
  {
    std::string dictionary = randomDictionary(below(2000));
    DeltaWriter writer = randomDelta(dictionary, chance(50), 1 + (int)below(4), (int)below(3));
    for (int k = 0; k < 12; ++k)
    {
      std::string delta = writer.delta;
      int edits = 1 + (int)below(3);
      for (int e = 0; e < edits && !delta.empty(); ++e)
      {
        size_t at = below((uint32_t)delta.size());
        uint32_t how = below(6);
        if (how == 0)
          delta[at] = (char)(delta[at] ^ (char)(1 << below(8)));
        else if (how == 1)
          delta[at] = (char)below(256);
        else if (how == 2)
          delta.insert(at, 1, (char)below(256));
        else if (how == 3)
          delta.erase(at, 1 + below(4));
        else if (how == 4)
          delta.insert(at, delta.substr(at, 1 + below(20)));
        else
          delta[at] = (char)(at < 8 ? 0 : 0x80);
      }
      char label[64];
      snprintf(label, sizeof(label), "damaged %d.%d", round, k);
      Limits limits;
      decodeCase(label, dictionary, delta, &writer.target, k < 3 ? 2 : 0, limits);
    }
  }
}

// The streaming decoder's limits and its calls in the wrong order.
static void limitsAndCalls()
{
  std::string dictionary = randomDictionary(4000);
  DeltaWriter writer = randomDelta(dictionary, true, 5, 2);
  // (the target's length, which the file limits are set around)
  size_t largest = writer.target.size();
  size_t fileLimits[] = {0, 1, largest / 2, largest - 1, largest, largest + 1, 268435456};
  for (int i = 0; i < 7; ++i)
    for (int allow = -1; allow <= 1; ++allow)
    {
      Limits limits;
      limits.maximumFileSize = fileLimits[i];
      limits.allowTarget = allow;
      char label[64];
      snprintf(label, sizeof(label), "file limit %u, VCD_TARGET %d", (unsigned)fileLimits[i], allow);
      decodeCase(label, dictionary, writer.delta, &writer.target, 3, limits);
    }
  // (and the window limits around its longest window: that one is the largest refused, this the smallest taken)
  size_t windowLimits[] = {1, 100, 1000, 20000, writer.largestWindow - 1, writer.largestWindow, 2147483647, 2147483648ull,
                           1ull << 40};
  for (int i = 0; i < 9; ++i)
  {
    Limits limits;
    limits.maximumWindowSize = windowLimits[i];
    char label[64];
    snprintf(label, sizeof(label), "window limit %llu", (unsigned long long)windowLimits[i]);
    decodeCase(label, dictionary, writer.delta, &writer.target, 3, limits);
  }
  // VCD_TARGET windows when they are not allowed (the target flushed after each window), and when they are
  for (int round = 0; round < 30; ++round)
  {
    DeltaWriter targets = randomDelta(dictionary, round % 2 == 0, 4, 1);
    for (int allow = 0; allow <= 1; ++allow)
    {
      Limits limits;
      limits.allowTarget = allow;
      char label[64];
      snprintf(label, sizeof(label), "VCD_TARGET allowed %d, round %d", allow, round);
      decodeCase(label, dictionary, targets.delta, &targets.target, 3, limits);
    }
  }
  // the calls out of order: each says so (on stderr) and returns as the library does
  open_vcdiff::VCDiffStreamingDecoder decoder;
  std::string output;
  printf("decode before start: %d\n", decoder.DecodeChunk(writer.delta.data(), writer.delta.size(), &output) ? 1 : 0);
  printf("finish before start: %d\n", decoder.FinishDecoding() ? 1 : 0);
  decoder.StartDecoding(dictionary.data(), dictionary.size());
  decoder.SetAllowVcdTarget(false);
  decoder.StartDecoding(dictionary.data(), dictionary.size());
  printf("decode after starting twice: %d\n", decoder.DecodeChunk(writer.delta.data(), writer.delta.size(), &output) ? 1 : 0);
  printf("finish: %d, %u bytes %016llx\n", decoder.FinishDecoding() ? 1 : 0, (unsigned)output.size(),
         (unsigned long long)hashOf(output));
  printf("finish again: %d\n", decoder.FinishDecoding() ? 1 : 0);
  output.clear();
  decoder.StartDecoding(dictionary.data(), dictionary.size());
  printf("decode half: %d\n", decoder.DecodeChunk(writer.delta.data(), writer.delta.size() / 2, &output) ? 1 : 0);
  printf("finish half: %d, %u bytes\n", decoder.FinishDecoding() ? 1 : 0, (unsigned)output.size());
  output.clear();
  decoder.StartDecoding(dictionary.data(), dictionary.size());
  std::string bad = writer.delta;
  bad[0] = 'x';
  printf("decode bad: %d\n", decoder.DecodeChunk(bad.data(), bad.size(), &output) ? 1 : 0);
  printf("decode after bad: %d\n", decoder.DecodeChunk(writer.delta.data(), writer.delta.size(), &output) ? 1 : 0);
  printf("finish after bad: %d\n", decoder.FinishDecoding() ? 1 : 0);
  // one decoder for many deltas, one after another
  open_vcdiff::VCDiffDecoder reused;
  for (int round = 0; round < 20; ++round)
  {
    DeltaWriter next = randomDelta(dictionary, round % 2 == 1, 1 + round % 3, round % 3);
    std::string target = "old";
    bool ok = reused.Decode(dictionary.data(), dictionary.size(), next.delta, &target);
    printf("reused decoder %d: %d %u bytes %s\n", round, ok ? 1 : 0, (unsigned)target.size(),
           target == next.target ? "the target" : "not the target");
  }
  // a window of 0 bytes with a checksum, the checksum of nothing (0) and 1
  for (uint64_t sum = 0; sum < 3; ++sum)
  {
    DeltaWriter empty;
    empty.header(true, 0);
    empty.cache.init(4, 3);
    std::vector<Instruction> nothing;
    Faults f;
    f.checksumValue = sum;
    empty.window(0, 0, 0, nothing, true, true, f);
    Limits none;
    char label[64];
    snprintf(label, sizeof(label), "empty window, checksum %u", (unsigned)sum);
    decodeCase(label, dictionary, empty.delta, &empty.target, 2, none);
  }
}

// A custom code table: a permutation of the default one's opcodes, cache sizes other than 4 and 3 (the COPY modes
// past the default's added in place of pairs), two-NOOP opcodes, and tables the decoder rejects.
static void customTables()
{
  for (int round = 0; round < 80; ++round)
  {
    CodeTable defaults;
    defaultTable(defaults);
    CodeTable custom = defaults;
    int nearSize = 4;
    int sameSize = 3;
    uint32_t kind = (uint32_t)round % 8;
    if (kind == 1 || kind == 2 || kind == 5)
    {
      nearSize = (int)below(12);
      sameSize = (int)below(6);
    }
    int lastMode = 1 + nearSize + sameSize;
    // the default's COPY modes past the last one moved to modes the caches have
    for (int opcode = 0; opcode < 256; ++opcode)
    {
      if (custom.mode1[opcode] > lastMode)
        custom.mode1[opcode] = (unsigned char)(custom.mode1[opcode] % (lastMode + 1));
      if (custom.mode2[opcode] > lastMode)
        custom.mode2[opcode] = (unsigned char)(custom.mode2[opcode] % (lastMode + 1));
    }
    // and COPY of size 0 for the modes past the default's, in place of pairs (opcodes 163 on)
    for (int mode = 9; mode <= lastMode; ++mode)
      setOpcode(custom, 163 + (mode - 9), kCopy, 0, (unsigned char)mode, kNoop, 0, 0);
    if (kind == 2 || kind == 3)
    {
      // a permutation of the opcodes
      for (int opcode = 255; opcode > 0; --opcode)
      {
        int other = (int)below((uint32_t)opcode + 1);
        CodeTable swapped = custom;
        setOpcode(custom, opcode, swapped.inst1[other], swapped.size1[other], swapped.mode1[other], swapped.inst2[other],
                  swapped.size2[other], swapped.mode2[other]);
        setOpcode(custom, other, swapped.inst1[opcode], swapped.size1[opcode], swapped.mode1[opcode], swapped.inst2[opcode],
                  swapped.size2[opcode], swapped.mode2[opcode]);
      }
    }
    if (kind == 4)
      for (int k = 0; k < 5; ++k)
        setOpcode(custom, 200 + k * 7, kNoop, 0, 0, kNoop, 0, 0);
    if (kind == 6)
    {
      // a table the decoder rejects, in one of its ways
      int opcode = 19 + (int)below(200);
      uint32_t how = below(5);
      if (how == 0)
        custom.inst1[opcode] = 4;
      else if (how == 1)
        custom.mode1[opcode] = (unsigned char)(lastMode + 1);
      else if (how == 2)
        setOpcode(custom, opcode, kNoop, 3, 0, kNoop, 0, 0);
      else if (how == 3)
        setOpcode(custom, opcode, kAdd, 2, 1, kNoop, 0, 0);
      else
        setOpcode(custom, 1, kAdd, 5, 0, kNoop, 0, 0);
    }
    if (kind == 7)
    {
      // sizes of pairs changed (other pairs, still valid)
      for (int opcode = 163; opcode < 256; ++opcode)
      {
        custom.size1[opcode] = (unsigned char)(custom.size1[opcode] == 0 ? 0 : 1 + below(9));
        custom.size2[opcode] = (unsigned char)(custom.size2[opcode] == 0 ? 0 : 1 + below(9));
      }
    }
    // the table as a delta of the default one: copies of its parts and additions of the rest
    std::string defaultBytes = tableBytes(defaults);
    std::string customBytes = tableBytes(custom);
    DeltaWriter tableWriter;
    tableWriter.header(round % 3 == 1, 0);
    tableWriter.cache.init(4, 3);
    std::vector<Instruction> tableInstructions;
    size_t at = 0;
    while (at < customBytes.size())
    {
      Instruction instruction;
      size_t same = 0;
      while (at + same < customBytes.size() && customBytes[at + same] == defaultBytes[at + same])
        ++same;
      if (same >= 4)
      {
        instruction.type = kCopy;
        instruction.size = (uint32_t)(same > 300 ? 1 + below(300) : same);
        instruction.address = (uint32_t)at;
        instruction.mode =
          tableWriter.cache.choose((int32_t)at, (int32_t)(defaultBytes.size() + at), false, &instruction.encodedAddress);
        tableWriter.cache.update((int32_t)at);
      }
      else
      {
        instruction.type = kAdd;
        instruction.size = 1 + below(8);
        if (at + instruction.size > customBytes.size())
          instruction.size = (uint32_t)(customBytes.size() - at);
      }
      instruction.bytes = customBytes.substr(at, instruction.size);
      at += instruction.size;
      tableInstructions.push_back(instruction);
    }
    Faults none;
    Faults tableFaults;
    int cut = 0;
    if (round % 10 == 9)
      tableFaults.targetLength = 1;
    if (round % 10 == 8)
      cut = 1;
    tableWriter.window(kSource, (uint32_t)defaultBytes.size(), 0, tableInstructions, true, true, tableFaults);
    std::string tableDelta = tableWriter.delta;
    if (cut)
      tableDelta = tableDelta.substr(0, tableDelta.size() - 1 - below(20));
    std::string dictionary = randomDictionary(below(3000));
    DeltaWriter writer;
    writer.customHeader(round % 2 == 1, nearSize, sameSize, custom, tableDelta);
    size_t tableEnd = writer.delta.size();
    int windowCount = 1 + (int)below(3);
    for (int w = 0; w < windowCount; ++w)
    {
      writer.cache.init(nearSize, sameSize);
      std::vector<Instruction> instructions = randomInstructions(dictionary, below(2000), (int)below(3), writer.cache, false);
      writer.window(dictionary.empty() ? 0 : kSource, (uint32_t)dictionary.size(), 0, instructions, chance(60), true, none);
    }
    char label[96];
    snprintf(label, sizeof(label), "custom table %d (kind %u, caches %d and %d, %s)", round, kind, nearSize, sameSize,
             tableValid(custom, lastMode) ? "valid" : "rejected");
    decodeCase(label, dictionary, writer, 3);
    // and the delta cut in its table and just past it
    if (round < 4)
      for (size_t length = 5; length < tableEnd + 12 && length < writer.delta.size(); length += 1 + below(round < 2 ? 3 : 40))
      {
        Limits limits;
        snprintf(label, sizeof(label), "custom table %d cut at %u of %u", round, (unsigned)length, (unsigned)tableEnd);
        decodeCase(label, dictionary, writer.delta.substr(0, length), &writer.target, length % 4 == 0 ? 2 : 0, limits);
      }
  }
  // cache sizes the decoder refuses, each of its limits by one (254 NEAR addresses are not too many, but with a
  // SAME cache they are; 128 and 127 are one more than 254 together), and the largest it takes (not 254 NEAR
  // addresses and no SAME ones, which it takes and then reads through a null pointer: its first SAME mode, 2 + 254
  // as an unsigned char, is 0, so every mode is a SAME mode, of a cache it has none of)
  int sizes[][2] = {{255, 0}, {0, 255}, {200, 60}, {254, 1}, {128, 127}, {253, 1}, {0, 254}, {127, 127}, {300, 3}};
  for (int i = 0; i < 9; ++i)
  {
    CodeTable defaults;
    defaultTable(defaults);
    DeltaWriter tableWriter;
    tableWriter.header(false, 0);
    tableWriter.cache.init(4, 3);
    std::vector<Instruction> copyAll;
    Instruction all;
    all.type = kCopy;
    all.size = 1536;
    all.mode = 0;
    all.bytes = tableBytes(defaults);
    copyAll.push_back(all);
    Faults none;
    tableWriter.window(kSource, 1536, 0, copyAll, false, false, none);
    DeltaWriter writer;
    writer.customHeader(false, sizes[i][0], sizes[i][1], defaults, tableWriter.delta);
    std::string dictionary = randomDictionary(100);
    writer.cache.init(4, 3);
    std::vector<Instruction> instructions = randomInstructions(dictionary, 100, 1, writer.cache, false);
    writer.window(kSource, 100, 0, instructions, false, false, none);
    char label[64];
    snprintf(label, sizeof(label), "cache sizes %d and %d", sizes[i][0], sizes[i][1]);
    decodeCase(label, dictionary, writer, 2);
  }
  // a table with a NOOP of size 1 (the smallest size it refuses one with), as an opcode's first instruction and
  // as its second
  for (int second = 0; second < 2; ++second)
  {
    CodeTable defaults;
    defaultTable(defaults);
    CodeTable custom = defaults;
    if (second == 1)
      custom.size2[2] = 1;
    else
      setOpcode(custom, 2, kNoop, 1, 0, kNoop, 0, 0);
    DeltaWriter tableWriter;
    tableWriter.header(false, 0);
    tableWriter.cache.init(4, 3);
    std::vector<Instruction> addAll;
    Instruction all;
    all.type = kAdd;
    all.size = 1536;
    all.bytes = tableBytes(custom);
    addAll.push_back(all);
    Faults none;
    tableWriter.window(kSource, 1536, 0, addAll, false, false, none);
    DeltaWriter writer;
    writer.customHeader(false, 4, 3, custom, tableWriter.delta);
    std::string dictionary = randomDictionary(100);
    writer.cache.init(4, 3);
    std::vector<Instruction> instructions = randomInstructions(dictionary, 100, 0, writer.cache, false);
    writer.window(kSource, 100, 0, instructions, false, false, none);
    char label[64];
    snprintf(label, sizeof(label), "a NOOP of size 1, the %s instruction", second == 1 ? "second" : "first");
    decodeCase(label, dictionary, writer, 2);
  }
  // the header's cache sizes, not varints of an int32
  for (int i = 0; i < 3; ++i)
  {
    DeltaWriter writer;
    writer.header(false, kCodeTable);
    if (i == 0)
      writer.delta += std::string(6, (char)0xFF);
    else if (i == 1)
      putVarint(writer.delta, 0x80000000ull);
    else
    {
      putVarint(writer.delta, 4);
      writer.delta += std::string(5, (char)0x8F);
    }
    std::string dictionary = randomDictionary(10);
    Limits limits;
    char label[64];
    snprintf(label, sizeof(label), "cache size not a varint %d", i);
    decodeCase(label, dictionary, writer.delta, nullptr, 2, limits);
  }
  // secondary compression, which the decoder refuses
  DeltaWriter compressed;
  compressed.header(false, kDecompress);
  compressed.delta += (char)1;
  Limits limits;
  decodeCase("secondary compressor", "", compressed.delta, nullptr, 1, limits);
}

// A delta from `source` to `target` as an encoder writes one (open-vcdiff's own does, for the updater's): windows
// of up to `windowSize` bytes, each with the whole source as its segment, COPYs of what a hash of four bytes finds
// in the source or the window so far, RUNs, and ADDs between.
static DeltaWriter encodeGreedy(const std::string& source, const std::string& target, size_t windowSize, bool sdch,
                                bool interleaved)
{
  DeltaWriter writer;
  writer.header(sdch, 0);
  std::vector<int32_t> sourceIndex(1 << 16, -1);
  for (size_t i = 0; i + 4 <= source.size(); ++i)
  {
    uint32_t key = ((unsigned char)source[i] | ((unsigned char)source[i + 1] << 8) | ((unsigned char)source[i + 2] << 16) |
                    ((uint32_t)(unsigned char)source[i + 3] << 24)) * 2654435761u >> 16;
    sourceIndex[key] = (int32_t)i;
  }
  size_t start = 0;
  do
  {
    writer.cache.init(4, 3);
    size_t end = start + windowSize < target.size() ? start + windowSize : target.size();
    std::string window = target.substr(start, end - start);
    std::vector<int32_t> windowIndex(1 << 16, -1);
    std::vector<Instruction> instructions;
    std::string literal;
    size_t at = 0;
    while (at < window.size())
    {
      size_t run = 1;
      while (at + run < window.size() && window[at + run] == window[at])
        ++run;
      size_t matchLength = 0;
      int32_t matchAddress = 0;
      if (at + 4 <= window.size())
      {
        uint32_t key = ((unsigned char)window[at] | ((unsigned char)window[at + 1] << 8) | ((unsigned char)window[at + 2] << 16) |
                        ((uint32_t)(unsigned char)window[at + 3] << 24)) * 2654435761u >> 16;
        int32_t candidate = sourceIndex[key];
        if (candidate >= 0)
        {
          size_t length = 0;
          while (at + length < window.size() && (size_t)candidate + length < source.size() &&
                 window[at + length] == source[(size_t)candidate + length])
            ++length;
          if (length > matchLength)
          {
            matchLength = length;
            matchAddress = candidate;
          }
        }
        candidate = windowIndex[key];
        if (candidate >= 0)
        {
          size_t length = 0;
          while (at + length < window.size() && window[at + length] == window[(size_t)candidate + length])
            ++length;
          if (length > matchLength)
          {
            matchLength = length;
            matchAddress = (int32_t)source.size() + candidate;
          }
        }
        windowIndex[key] = (int32_t)at;
      }
      if (run < 4 && matchLength < 4)
      {
        literal += window[at];
        ++at;
        continue;
      }
      if (!literal.empty())
      {
        Instruction add;
        add.type = kAdd;
        add.size = (uint32_t)literal.size();
        add.bytes = literal;
        instructions.push_back(add);
        literal.clear();
      }
      Instruction instruction;
      if (run >= matchLength)
      {
        instruction.type = kRun;
        instruction.size = (uint32_t)run;
        instruction.bytes = window.substr(at, run);
      }
      else
      {
        instruction.type = kCopy;
        instruction.size = (uint32_t)matchLength;
        instruction.address = (uint32_t)matchAddress;
        instruction.mode = writer.cache.choose(matchAddress, (int32_t)(source.size() + at), true, &instruction.encodedAddress);
        writer.cache.update(matchAddress);
        instruction.bytes = window.substr(at, matchLength);
      }
      at += instruction.size;
      instructions.push_back(instruction);
    }
    if (!literal.empty())
    {
      Instruction add;
      add.type = kAdd;
      add.size = (uint32_t)literal.size();
      add.bytes = literal;
      instructions.push_back(add);
    }
    Faults none;
    writer.window(source.empty() ? 0 : kSource, (uint32_t)source.size(), 0, instructions, interleaved, sdch, none);
    start = end;
  } while (start < target.size());
  return writer;
}

static bool readFile(const char* path, std::string& contents)
{
  FILE* file = fopen(path, "rb");
  if (!file)
    return false;
  char buffer[65536];
  size_t read = 0;
  while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0)
    contents.append(buffer, read);
  fclose(file);
  return true;
}

// Edits of a file, as a new version of it has: parts removed, inserted, moved and changed.
static std::string edited(const std::string& original)
{
  std::string result = original;
  int edits = 1 + (int)below(30);
  for (int e = 0; e < edits && !result.empty(); ++e)
  {
    size_t at = below((uint32_t)result.size());
    size_t length = 1 + below(200);
    if (at + length > result.size())
      length = result.size() - at;
    uint32_t how = below(4);
    if (how == 0)
      result.erase(at, length);
    else if (how == 1)
      result.insert(at, randomDictionary((uint32_t)length));
    else if (how == 2)
      result.insert(below((uint32_t)result.size()), result.substr(at, length));
    else
      for (size_t i = at; i < at + length; ++i)
        result[i] = (char)(result[i] + 1);
  }
  return result;
}

static void files(const char* listPath)
{
  std::string list;
  if (!readFile(listPath, list))
  {
    printf("cannot read %s\n", listPath);
    return;
  }
  std::vector<std::string> paths;
  size_t at = 0;
  while (at < list.size())
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string path = list.substr(at, end - at);
    while (!path.empty() && (path[path.size() - 1] == '\r' || path[path.size() - 1] == ' '))
      path.erase(path.size() - 1);
    if (!path.empty())
      paths.push_back(path);
    at = end + 1;
  }
  printf("%u files\n", (unsigned)paths.size());
  std::string previous;
  for (size_t i = 0; i < paths.size() && i < 400; ++i)
  {
    std::string contents;
    if (!readFile(paths[i].c_str(), contents))
    {
      printf("file %u: cannot read it\n", (unsigned)i);
      continue;
    }
    if (contents.size() > 2000000)
      contents.resize(2000000);
    std::string newer = edited(contents);
    size_t windowSize = i % 3 == 0 ? 1 << 20 : i % 3 == 1 ? 65536 : 4096;
    bool sdch = i % 2 == 1;
    DeltaWriter toEdited = encodeGreedy(contents, newer, windowSize, sdch, i % 4 == 1);
    char label[96];
    snprintf(label, sizeof(label), "file %u (%u bytes) to its edit, %u-byte delta", (unsigned)i, (unsigned)contents.size(),
             (unsigned)toEdited.delta.size());
    decodeCase(label, contents, toEdited, i < 40 ? 2 : 0);
    if (!previous.empty())
    {
      DeltaWriter fromPrevious = encodeGreedy(previous, contents, windowSize, sdch, i % 4 == 3);
      snprintf(label, sizeof(label), "file %u from the one before, %u-byte delta", (unsigned)i,
               (unsigned)fromPrevious.delta.size());
      decodeCase(label, previous, fromPrevious, 0);
    }
    if (i < 20)
    {
      DeltaWriter fromNothing = encodeGreedy("", contents, windowSize, sdch, true);
      snprintf(label, sizeof(label), "file %u from nothing, %u-byte delta", (unsigned)i, (unsigned)fromNothing.delta.size());
      decodeCase(label, "", fromNothing, 1);
    }
    previous = contents;
  }
}

int main(int argc, char** argv)
{
  everyOpcode();
  addressModes();
  randomDeltas();
  windowFaults();
  headerFaults();
  truncations();
  damage();
  limitsAndCalls();
  customTables();
  if (argc > 1)
    files(argv[1]);
  printf("%d cases, %d decoded, %d to their target\n", caseCount, decodedCount, matchedCount);
  return 0;
}
