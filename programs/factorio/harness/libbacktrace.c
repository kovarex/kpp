/* libbacktrace's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C
   library and once converted with it, it must print the same bytes. libbacktrace is the game's stack trace reader on
   Linux and FreeBSD: StacktraceToStream creates a state for its own executable (backtrace_create_state), walks the
   stack (backtrace_full) and names a frame without DWARF by its symbol (backtrace_syminfo). The harness runs each line
   of the list file it is given:
   - `elf PATH FLAGS STRIDE`: backtrace_create_state(PATH, FLAGS) (1: threaded, 2: more data), then backtrace_pcinfo
     and backtrace_syminfo at every STRIDE-th byte of PATH's executable segments and backtrace_syminfo at every
     STRIDE-th byte of its other loaded ones (of its first 4 KB where it has none), printing each answer where it
     changes: the frames, inlined ones first, with their functions, files and lines (and their discriminators and the
     lines their functions are declared on, with more data), the symbol with its address and size, the errors.
     Addresses are relative to where libbacktrace takes PATH to be loaded: an executable at its addresses, a PIE at
     this program's own address (libbacktrace's dl_iterate_phdr callback places the executable it is given there);
   - `zdebug PATH`, `zstd PATH SIZE`, `lzma PATH`: the decompressors of compressed debug sections (.zdebug's zlib with
     its header, SHF_COMPRESSED's zlib and zstd) and of MiniDebugInfo's xz, through libbacktrace's entry points for
     them (internal.h), printing whether each succeeds, its errors, and the size and a hash of what it writes (zlib's
     .zdebug header and stream are what elf.c reads for each of the two zlib forms);
   - `print PATH FLAGS`: backtrace_print of this program's stack with a state for PATH, threaded or not (FLAGS' more
     data is left out: print.c's callbacks take their data for print.c's own, and with more data libbacktrace gives
     them its struct backtrace_moredata, a crash in the C library too), into a file, and with its errors, which
     print.c writes to stderr, read back from a file put in stderr's place: each distinct line, its numbers written
     X (the stack's addresses and depth are this build's own);
   - `self DEPTH FLAGS`: this program's own stack, DEPTH + 1 calls of harness_recurse deep, read as
     StacktraceToStream reads it (a state for the executable, backtrace_full, backtrace_syminfo for a frame without
     DWARF) with each skip from 0 to 3, through backtrace_simple and through backtrace_print (without more data, as
     for `print`): the number of harness_recurse frames each finds, whether main is reached, whether
     backtrace_print's lines are as print.c writes them and name the addresses backtrace_simple finds.
   The inputs it was checked with on Linux (gcc's, clang's and kpp's executables in each form of debug information
   libbacktrace reads, the decompressors' inputs, ELF files with bytes of their sections changed, the game's Linux
   test build): docs/path-to-factorio.md, "libbacktrace converts, checked on Linux".

     libbacktrace LISTFILE > output.txt */
#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include "backtrace.h"
#include "internal.h"

/* Text that grows. */
typedef struct Text
{
  char* bytes;
  size_t length;
  size_t capacity;
} Text;

static void textAppend(Text* text, const char* bytes, size_t length)
{
  if (text->length + length + 1 > text->capacity)
  {
    size_t capacity = text->capacity == 0 ? 256 : text->capacity * 2;
    while (capacity < text->length + length + 1)
      capacity *= 2;
    text->bytes = (char*)realloc(text->bytes, capacity);
    text->capacity = capacity;
  }
  memcpy(text->bytes + text->length, bytes, length);
  text->length += length;
  text->bytes[text->length] = 0;
}

static void textAdd(Text* text, const char* string) { textAppend(text, string, strlen(string)); }

static void textNumber(Text* text, const char* format, unsigned long long value)
{
  char buffer[64];
  int length = snprintf(buffer, sizeof(buffer), format, value);
  textAppend(text, buffer, (size_t)length);
}

static void textSigned(Text* text, long long value)
{
  char buffer[64];
  int length = snprintf(buffer, sizeof(buffer), "%lld", value);
  textAppend(text, buffer, (size_t)length);
}

static void textClear(Text* text)
{
  text->length = 0;
  if (text->bytes)
    text->bytes[0] = 0;
}

static unsigned long long hashBytes(const unsigned char* bytes, size_t length)
{
  unsigned long long hash = 0xcbf29ce484222325ull;
  size_t i;
  for (i = 0; i < length; ++i)
  {
    hash ^= bytes[i];
    hash *= 0x100000001b3ull;
  }
  return hash;
}

/* A file's bytes, or NULL. */
static unsigned char* readFile(const char* path, size_t* size)
{
  struct stat status;
  unsigned char* bytes;
  size_t done = 0;
  int descriptor = open(path, O_RDONLY);
  if (descriptor < 0)
    return NULL;
  if (fstat(descriptor, &status) != 0)
  {
    close(descriptor);
    return NULL;
  }
  bytes = (unsigned char*)malloc((size_t)status.st_size + 1);
  while (done < (size_t)status.st_size)
  {
    ssize_t got = read(descriptor, bytes + done, (size_t)status.st_size - done);
    if (got <= 0)
      break;
    done += (size_t)got;
  }
  close(descriptor);
  *size = done;
  return bytes;
}

static unsigned long long readLittle(const unsigned char* bytes, size_t size, size_t offset, int length)
{
  unsigned long long value = 0;
  int i;
  if (offset + (size_t)length > size)
    return 0;
  for (i = length - 1; i >= 0; --i)
    value = (value << 8) | bytes[offset + (size_t)i];
  return value;
}

/* The answers of one file's lookups. */
typedef struct Lookup
{
  Text answer;
  Text previous;
  int moreData;
  int versionsWrong;
} Lookup;

static Lookup* lookupOf(Lookup* lookup, void* data, unsigned int* discriminator, int* declarationLine)
{
  *discriminator = 0;
  *declarationLine = 0;
  if (!lookup->moreData)
    return (Lookup*)data;
  struct backtrace_moredata* more = (struct backtrace_moredata*)data;
  *discriminator = more->backtrace_discriminator;
  *declarationLine = more->backtrace_decl_lineno;
  if (more->backtrace_version != 4)
    ++((Lookup*)more->backtrace_data)->versionsWrong;
  return (Lookup*)more->backtrace_data;
}

/* The lookup the callbacks of the running test add to: libbacktrace gives the data it was given, or more data that
   holds it. */
static Lookup* current = NULL;

static void errorCallback(void* data, const char* message, int number)
{
  Lookup* lookup = (Lookup*)data;
  textAdd(&lookup->answer, " error(");
  textAdd(&lookup->answer, message ? message : "(null)");
  textAdd(&lookup->answer, ", ");
  textSigned(&lookup->answer, number);
  textAdd(&lookup->answer, ")");
}

static int frameCallback(void* data, uintptr_t pc, const char* file, int line, const char* function)
{
  unsigned int discriminator;
  int declarationLine;
  Lookup* lookup = lookupOf(current, data, &discriminator, &declarationLine);
  (void)pc;
  textAdd(&lookup->answer, " [");
  textAdd(&lookup->answer, function ? function : "?");
  textAdd(&lookup->answer, " ");
  textAdd(&lookup->answer, file ? file : "?");
  textAdd(&lookup->answer, ":");
  textSigned(&lookup->answer, line);
  if (lookup->moreData)
  {
    textNumber(&lookup->answer, " d%llu", discriminator);
    textAdd(&lookup->answer, " l");
    textSigned(&lookup->answer, declarationLine);
  }
  textAdd(&lookup->answer, "]");
  return 0;
}

static uintptr_t symbolBase = 0;

static void symbolCallback(void* data, uintptr_t pc, const char* name, uintptr_t value, uintptr_t size)
{
  unsigned int discriminator;
  int declarationLine;
  Lookup* lookup = lookupOf(current, data, &discriminator, &declarationLine);
  (void)pc;
  textAdd(&lookup->answer, " ");
  textAdd(&lookup->answer, name ? name : "?");
  textNumber(&lookup->answer, " +%llx", (unsigned long long)(value - (name ? symbolBase : 0)));
  textNumber(&lookup->answer, " %llu", (unsigned long long)size);
}

/* This program's own load address, where libbacktrace places a PIE it is given as the executable. */
static uintptr_t ownBase = 0;
static int ownBaseFound = 0;

static int baseCallback(struct dl_phdr_info* info, size_t size, void* data)
{
  (void)size;
  (void)data;
  ownBase = (uintptr_t)info->dlpi_addr;
  ownBaseFound = 1;
  return 1;
}

static void printAnswer(Lookup* lookup, const char* what, unsigned long long offset)
{
  if (lookup->previous.bytes && strcmp(lookup->previous.bytes, lookup->answer.bytes ? lookup->answer.bytes : "") == 0)
    return;
  printf("  %s %llx:%s\n", what, offset, lookup->answer.bytes ? lookup->answer.bytes : "");
  textClear(&lookup->previous);
  textAdd(&lookup->previous, lookup->answer.bytes ? lookup->answer.bytes : "");
}

static void scan(struct backtrace_state* state, Lookup* lookup, uintptr_t base, unsigned long long start,
                 unsigned long long end, unsigned long long stride, int code)
{
  unsigned long long offset;
  Lookup symbols;
  memset(&symbols, 0, sizeof(symbols));
  symbols.moreData = lookup->moreData;
  textClear(&lookup->previous);
  for (offset = start; offset < end; offset += stride)
  {
    uintptr_t pc = base + (uintptr_t)offset;
    if (code)
    {
      textClear(&lookup->answer);
      current = lookup;
      backtrace_pcinfo(state, pc, frameCallback, errorCallback, lookup);
      printAnswer(lookup, "pc", offset);
    }
    textClear(&symbols.answer);
    current = &symbols;
    backtrace_syminfo(state, pc, symbolCallback, errorCallback, &symbols);
    printAnswer(&symbols, "sym", offset);
  }
  lookup->versionsWrong += symbols.versionsWrong;
  free(symbols.answer.bytes);
  free(symbols.previous.bytes);
}

static void testElf(const char* path, int flags, unsigned long long stride)
{
  size_t size = 0;
  unsigned char* bytes = readFile(path, &size);
  Lookup lookup;
  struct backtrace_state* state;
  uintptr_t base = 0;
  int segments = 0;
  printf("elf %s flags %d stride %llu: %lu bytes\n", path, flags, stride, (unsigned long)size);
  if (!bytes)
  {
    printf("  unreadable\n");
    return;
  }
  memset(&lookup, 0, sizeof(lookup));
  lookup.moreData = (flags & 2) != 0;
  /* (the file name must outlive the state) */
  state = backtrace_create_state(strdup(path), flags, errorCallback, &lookup);
  if (lookup.answer.length)
  {
    printf("  create:%s\n", lookup.answer.bytes);
    textClear(&lookup.answer);
  }
  if (!state)
  {
    printf("  no state\n");
    free(bytes);
    return;
  }
  int elf64 = size >= 64 && bytes[0] == 0x7f && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F' && bytes[4] == 2 && bytes[5] == 1;
  if (elf64)
  {
    unsigned long long type = readLittle(bytes, size, 16, 2);
    unsigned long long programHeaders = readLittle(bytes, size, 32, 8);
    unsigned long long entrySize = readLittle(bytes, size, 54, 2);
    unsigned long long count = readLittle(bytes, size, 56, 2);
    unsigned long long i;
    base = type == 3 ? ownBase : 0;
    symbolBase = base;
    for (i = 0; i < count; ++i)
    {
      size_t at = (size_t)(programHeaders + i * entrySize);
      if (at + 56 > size || readLittle(bytes, size, at, 4) != 1)
        continue;
      unsigned long long segmentFlags = readLittle(bytes, size, at + 4, 4);
      unsigned long long address = readLittle(bytes, size, at + 16, 8);
      unsigned long long length = readLittle(bytes, size, at + 40, 8);
      printf(" segment %llx %llx%s\n", address, length, (segmentFlags & 1) ? " code" : "");
      scan(state, &lookup, base, address, address + length, stride, (int)(segmentFlags & 1));
      ++segments;
    }
  }
  if (segments == 0)
  {
    symbolBase = 0;
    printf(" first 4 KB\n");
    scan(state, &lookup, 0, 0, 4096, stride, 1);
  }
  if (lookup.versionsWrong)
    printf("  more data of another version: %d\n", lookup.versionsWrong);
  free(lookup.answer.bytes);
  free(lookup.previous.bytes);
  free(bytes);
}

/* The decompressors' entry points get a state of no file: they only allocate through it. */
static struct backtrace_state* plainState = NULL;

static void printErrors(Lookup* lookup)
{
  if (lookup->answer.length)
    printf("  errors:%s\n", lookup->answer.bytes);
  textClear(&lookup->answer);
}

static void testZdebug(const char* path)
{
  size_t size = 0;
  unsigned char* bytes = readFile(path, &size);
  unsigned char* out = NULL;
  size_t outSize = 0;
  Lookup lookup;
  memset(&lookup, 0, sizeof(lookup));
  printf("zdebug %s: %lu bytes\n", path, (unsigned long)size);
  if (!bytes)
    return;
  int ok = backtrace_uncompress_zdebug(plainState, bytes, size, errorCallback, &lookup, &out, &outSize);
  printErrors(&lookup);
  if (ok)
    printf("  ok %lu bytes %016llx\n", (unsigned long)outSize, hashBytes(out, outSize));
  else
    printf("  failed\n");
  if (ok && out)
    backtrace_free(plainState, out, outSize, errorCallback, &lookup);
  free(bytes);
}

static void testZstd(const char* path, unsigned long long expected)
{
  size_t size = 0;
  unsigned char* bytes = readFile(path, &size);
  Lookup lookup;
  memset(&lookup, 0, sizeof(lookup));
  printf("zstd %s %llu: %lu bytes\n", path, expected, (unsigned long)size);
  if (!bytes)
    return;
  /* (one more byte than asked for, which must stay as it was) */
  unsigned char* out = (unsigned char*)malloc((size_t)expected + 1);
  memset(out, 0xa5, (size_t)expected + 1);
  int ok = backtrace_uncompress_zstd(plainState, bytes, size, errorCallback, &lookup, out, (size_t)expected);
  printErrors(&lookup);
  if (ok)
    printf("  ok %016llx%s\n", hashBytes(out, (size_t)expected), out[expected] == 0xa5 ? "" : " wrote past its size");
  else
    printf("  failed\n");
  free(out);
  free(bytes);
}

static void testLzma(const char* path)
{
  size_t size = 0;
  unsigned char* bytes = readFile(path, &size);
  unsigned char* out = NULL;
  size_t outSize = 0;
  Lookup lookup;
  memset(&lookup, 0, sizeof(lookup));
  printf("lzma %s: %lu bytes\n", path, (unsigned long)size);
  if (!bytes)
    return;
  int ok = backtrace_uncompress_lzma(plainState, bytes, size, errorCallback, &lookup, &out, &outSize);
  printErrors(&lookup);
  if (ok)
    printf("  ok %lu bytes %016llx\n", (unsigned long)outSize, hashBytes(out, outSize));
  else
    printf("  failed\n");
  if (ok && out)
    backtrace_free(plainState, out, outSize, errorCallback, &lookup);
  free(bytes);
}

/* A file's text read back from the start. */
static void readBack(FILE* file, Text* text)
{
  char buffer[4096];
  size_t got;
  fflush(file);
  rewind(file);
  while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0)
    textAppend(text, buffer, got);
}

/* Each distinct line of the text, its digits and hex digits after 0x written X. */
static void printLines(const char* what, Text* text)
{
  Text seen;
  Text line;
  size_t i = 0;
  memset(&seen, 0, sizeof(seen));
  memset(&line, 0, sizeof(line));
  textAdd(&seen, "\n");
  while (text->bytes && i < text->length)
  {
    textClear(&line);
    textAdd(&line, "\n");
    while (i < text->length && text->bytes[i] != '\n')
    {
      char c = text->bytes[i];
      if (c == '0' && i + 1 < text->length && text->bytes[i + 1] == 'x')
      {
        textAdd(&line, "0xX");
        i += 2;
        while (i < text->length && strchr("0123456789abcdef", text->bytes[i]) && text->bytes[i])
          ++i;
        continue;
      }
      if (c >= '0' && c <= '9')
      {
        textAdd(&line, "X");
        while (i < text->length && text->bytes[i] >= '0' && text->bytes[i] <= '9')
          ++i;
        continue;
      }
      textAppend(&line, &c, 1);
      ++i;
    }
    ++i;
    textAdd(&line, "\n");
    if (!strstr(seen.bytes, line.bytes))
    {
      textAppend(&seen, line.bytes + 1, line.length - 1);
      printf("  %s: %.*s\n", what, (int)(line.length - 2), line.bytes + 1);
    }
  }
  free(seen.bytes);
  free(line.bytes);
}

/* backtrace_print's errors go to stderr: a file is put in its place while it runs. */
static void printInto(struct backtrace_state* state, int skip, FILE* out, Text* errors)
{
  FILE* errorFile = tmpfile();
  int saved = dup(2);
  fflush(stderr);
  dup2(fileno(errorFile), 2);
  backtrace_print(state, skip, out);
  fflush(stderr);
  dup2(saved, 2);
  close(saved);
  readBack(errorFile, errors);
  fclose(errorFile);
}

static void testPrint(const char* path, int flags)
{
  /* (more data is not for backtrace_print: see harness_capture) */
  flags &= 1;
  Lookup lookup;
  Text output;
  Text errors;
  memset(&lookup, 0, sizeof(lookup));
  memset(&output, 0, sizeof(output));
  memset(&errors, 0, sizeof(errors));
  printf("print %s flags %d\n", path, flags);
  struct backtrace_state* state = backtrace_create_state(strdup(path), flags, errorCallback, &lookup);
  printErrors(&lookup);
  if (!state)
    return;
  FILE* out = tmpfile();
  printInto(state, 0, out, &errors);
  readBack(out, &output);
  fclose(out);
  printLines("out", &output);
  printLines("err", &errors);
  free(output.bytes);
  free(errors.bytes);
}

/* The stack test: what each walk finds below harness_capture. */
typedef struct Walk
{
  int recurse;
  int mainSeen;
  int frames;
  int unnamed;
  uintptr_t pcs[256];
  int pcCount;
  Text errors;
} Walk;

static struct backtrace_state* ownState = NULL;
static int ownFlags = 0;

static void walkName(Walk* walk, uintptr_t pc, const char* name)
{
  ++walk->frames;
  if (!name)
  {
    ++walk->unnamed;
    return;
  }
  if (strcmp(name, "harness_recurse") == 0)
  {
    ++walk->recurse;
    if (walk->pcCount < 256)
      walk->pcs[walk->pcCount++] = pc;
  }
  if (strcmp(name, "main") == 0)
    walk->mainSeen = 1;
}

static void walkError(void* data, const char* message, int number)
{
  Walk* walk = (Walk*)data;
  char buffer[32];
  textAdd(&walk->errors, " error(");
  textAdd(&walk->errors, message ? message : "(null)");
  snprintf(buffer, sizeof(buffer), ", %d)", number);
  textAdd(&walk->errors, buffer);
}

static Walk* walkOf(void* data)
{
  if (!(ownFlags & 2))
    return (Walk*)data;
  return (Walk*)((struct backtrace_moredata*)data)->backtrace_data;
}

static void walkSymbol(void* data, uintptr_t pc, const char* name, uintptr_t value, uintptr_t size)
{
  (void)value;
  (void)size;
  walkName(walkOf(data), pc, name);
}

/* StacktraceToStream's frame callback: a frame without a function's name is named by its symbol. */
static int walkFrame(void* data, uintptr_t pc, const char* file, int line, const char* function)
{
  Walk* walk = walkOf(data);
  (void)file;
  (void)line;
  if (function)
  {
    walkName(walk, pc, function);
    return 0;
  }
  Walk symbol;
  memset(&symbol, 0, sizeof(symbol));
  backtrace_syminfo(ownState, pc, walkSymbol, walkError, &symbol);
  walkName(walk, pc, symbol.frames == 0 ? NULL : (symbol.recurse ? "harness_recurse" : symbol.mainSeen ? "main" : "other"));
  textAppend(&walk->errors, symbol.errors.bytes ? symbol.errors.bytes : "", symbol.errors.length);
  free(symbol.errors.bytes);
  return 0;
}

static int walkSimple(void* data, uintptr_t pc)
{
  Walk* walk = (Walk*)data;
  Walk symbol;
  memset(&symbol, 0, sizeof(symbol));
  backtrace_syminfo(ownState, pc, walkSymbol, walkError, &symbol);
  if (symbol.recurse)
  {
    ++walk->recurse;
    if (walk->pcCount < 256)
      walk->pcs[walk->pcCount++] = pc;
  }
  if (symbol.mainSeen)
    walk->mainSeen = 1;
  ++walk->frames;
  textAppend(&walk->errors, symbol.errors.bytes ? symbol.errors.bytes : "", symbol.errors.length);
  free(symbol.errors.bytes);
  return 0;
}

static void printWalk(const char* what, Walk* walk)
{
  printf("  %s: %d harness_recurse frames, main %s%s\n", what, walk->recurse, walk->mainSeen ? "reached" : "not reached",
         walk->errors.bytes ? walk->errors.bytes : "");
  free(walk->errors.bytes);
  walk->errors.bytes = NULL;
}

/* backtrace_print's lines of harness_recurse's frames, and whether each line is as print.c writes it. */
static void checkPrinted(Text* text, Walk* simple)
{
  int recurse = 0;
  int wellFormed = 1;
  int pcsMatch = 1;
  size_t i = 0;
  while (text->bytes && i < text->length)
  {
    size_t start = i;
    while (i < text->length && text->bytes[i] != '\n')
      ++i;
    size_t end = i;
    ++i;
    /* "0x<pc> <function>" and then "\t<file>:<line>" */
    if (end - start < 4 || text->bytes[start] != '0' || text->bytes[start + 1] != 'x')
    {
      wellFormed = 0;
      continue;
    }
    char* after = NULL;
    unsigned long long pc = strtoull(text->bytes + start + 2, &after, 16);
    if (!after || *after != ' ')
    {
      wellFormed = 0;
      continue;
    }
    size_t nameStart = (size_t)(after + 1 - text->bytes);
    size_t second = i;
    while (i < text->length && text->bytes[i] != '\n')
      ++i;
    if (second >= text->length || text->bytes[second] != '\t' || !memchr(text->bytes + second, ':', i - second))
      wellFormed = 0;
    ++i;
    /* (named by DWARF, by its symbol where the executable has none, or by its symbol on the second line where
       another module has DWARF: print_syminfo_callback's `???` and `\tharness_recurse+0x...:0`) */
    int named = end - nameStart == 15 && memcmp(text->bytes + nameStart, "harness_recurse", 15) == 0;
    int bySymbol = end - nameStart == 3 && memcmp(text->bytes + nameStart, "???", 3) == 0 && i - second > 17 &&
                   memcmp(text->bytes + second, "\tharness_recurse+", 17) == 0;
    if (named || bySymbol)
    {
      if (recurse >= simple->pcCount || simple->pcs[recurse] != (uintptr_t)pc)
        pcsMatch = 0;
      ++recurse;
    }
  }
  printf("  print: %d harness_recurse frames, lines %s, addresses %s backtrace_simple's\n", recurse,
         wellFormed ? "as print.c writes them" : "not as print.c writes them", pcsMatch ? "the same as" : "other than");
}

int __attribute__((noinline)) harness_capture(int depth)
{
  Walk walks[4];
  Walk simple;
  int skip;
  for (skip = 0; skip < 4; ++skip)
  {
    memset(&walks[skip], 0, sizeof(Walk));
    backtrace_full(ownState, skip, walkFrame, walkError, &walks[skip]);
  }
  memset(&simple, 0, sizeof(simple));
  backtrace_simple(ownState, 0, walkSimple, walkError, &simple);
  Text printed;
  Text errors;
  memset(&printed, 0, sizeof(printed));
  memset(&errors, 0, sizeof(errors));
  /* (not with more data: print.c's callbacks take the data they are given for its print_data, which more data is not,
     and read past it) */
  if (!(ownFlags & 2))
  {
    FILE* out = tmpfile();
    printInto(ownState, 0, out, &errors);
    readBack(out, &printed);
    fclose(out);
  }
  for (skip = 0; skip < 4; ++skip)
  {
    char what[32];
    snprintf(what, sizeof(what), "full, skip %d", skip);
    printWalk(what, &walks[skip]);
  }
  if (!(ownFlags & 2))
    checkPrinted(&printed, &simple);
  printWalk("simple", &simple);
  printLines("print errors", &errors);
  free(printed.bytes);
  free(errors.bytes);
  return depth;
}

/* (the volatile read after the call keeps each call a frame of its own: no tail call, no loop) */
int __attribute__((noinline)) harness_recurse(int depth)
{
  volatile int kept = depth;
  int result = depth == 0 ? harness_capture(depth) : harness_recurse(depth - 1);
  return result + kept;
}

/* (not inlined into main either, so that a skip of 3 frames ends in main's frame in every build) */
static void __attribute__((noinline)) testSelf(int depth, int flags)
{
  Lookup lookup;
  memset(&lookup, 0, sizeof(lookup));
  printf("self %d flags %d\n", depth, flags);
  ownFlags = flags;
  ownState = backtrace_create_state(NULL, flags, errorCallback, &lookup);
  printErrors(&lookup);
  if (!ownState)
    return;
  printf("  %d\n", harness_recurse(depth));
}

int main(int argc, char** argv)
{
  size_t size = 0;
  unsigned char* list;
  size_t i = 0;
  Lookup lookup;
  if (argc < 2)
  {
    printf("usage: libbacktrace LISTFILE\n");
    return 2;
  }
  dl_iterate_phdr(baseCallback, NULL);
  if (!ownBaseFound)
    printf("no load address of this program\n");
  memset(&lookup, 0, sizeof(lookup));
  plainState = backtrace_create_state(NULL, 0, errorCallback, &lookup);
  printErrors(&lookup);
  list = readFile(argv[1], &size);
  if (!list)
  {
    printf("cannot read %s\n", argv[1]);
    return 2;
  }
  list[size] = 0;
  while (i < size)
  {
    char* words[8];
    int count = 0;
    char* line = (char*)list + i;
    while (i < size && list[i] != '\n')
      ++i;
    list[i] = 0;
    ++i;
    char* at = line;
    while (*at && count < 8)
    {
      while (*at == ' ' || *at == '\r')
        *at++ = 0;
      if (!*at)
        break;
      words[count++] = at;
      while (*at && *at != ' ' && *at != '\r')
        ++at;
    }
    while (*at)
    {
      if (*at == '\r')
        *at = 0;
      ++at;
    }
    if (count == 0 || words[0][0] == '#')
      continue;
    if (strcmp(words[0], "elf") == 0 && count == 4)
      testElf(words[1], atoi(words[2]), strtoull(words[3], NULL, 10));
    else if (strcmp(words[0], "zdebug") == 0 && count == 2)
      testZdebug(words[1]);
    else if (strcmp(words[0], "zstd") == 0 && count == 3)
      testZstd(words[1], strtoull(words[2], NULL, 10));
    else if (strcmp(words[0], "lzma") == 0 && count == 2)
      testLzma(words[1]);
    else if (strcmp(words[0], "print") == 0 && count == 3)
      testPrint(words[1], atoi(words[2]));
    else if (strcmp(words[0], "self") == 0 && count == 3)
      testSelf(atoi(words[1]), atoi(words[2]));
    else
      printf("unknown line: %s\n", line);
  }
  free(list);
  return 0;
}
