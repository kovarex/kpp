// The names in a report's stacks. DbgHelp reads them from the program's PDB; LLVM asks it for the function whose code an
// address is in, which in an optimized build is not the one that was written there.
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_dbghelp.h"
#include "sanitizer_common/sanitizer_symbolizer_internal.h"
#include "symbols.h"

namespace __sanitizer
{
// (MinGW-w64's dbghelp.h does not have these)
using SymAddrIncludeInlineTraceFunction = DWORD WINAPI(HANDLE process, DWORD64 address);
using SymQueryInlineTraceFunction = BOOL WINAPI(HANDLE process, DWORD64 startAddress, DWORD startContext, DWORD64 startReturn,
                                                DWORD64 address, DWORD* context, DWORD* frameIndex);
using SymFromInlineContextFunction = BOOL WINAPI(HANDLE process, DWORD64 address, ULONG context, DWORD64* offset, SYMBOL_INFOW* symbol);
using SymGetLineFromInlineContextFunction = BOOL WINAPI(HANDLE process, DWORD64 address, ULONG context, DWORD64 moduleBase,
                                                        DWORD* offset, IMAGEHLP_LINEW64* line);

template<typename Function>
static Function* fromDbgHelp(const char* name)
{
  auto* function = reinterpret_cast<Function*>(GetProcAddress(GetModuleHandleA("dbghelp.dll"), name));
  CHECK(function);
  return function;
}

// A suppressions file is UTF-8, and DbgHelp's narrow names are in the system's code page. The caller frees it (InternalFree).
char* ToUtf8(const wchar_t* text)
{
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  auto* converted = static_cast<char*>(InternalAlloc(size + 1));
  converted[WideCharToMultiByte(CP_UTF8, 0, text, -1, converted, size, nullptr, nullptr)] = 0;
  return converted;
}

// Fills *frame* and the frames it puts after it with the functions inlined at the address, the innermost first. Returns
// the frame left for the function they were inlined into. DbgHelp is initialized and the caller holds the symbolizer's lock.
SymbolizedStack* AddInlinedFrames(uptr address, SymbolizedStack* frame)
{
  static auto* const inlinedAt = fromDbgHelp<SymAddrIncludeInlineTraceFunction>("SymAddrIncludeInlineTrace");
  static auto* const queryInlined = fromDbgHelp<SymQueryInlineTraceFunction>("SymQueryInlineTrace");
  static auto* const nameOf = fromDbgHelp<SymFromInlineContextFunction>("SymFromInlineContextW");
  static auto* const lineOf = fromDbgHelp<SymGetLineFromInlineContextFunction>("SymGetLineFromInlineContextW");

  const HANDLE process = GetCurrentProcess();
  const DWORD count = inlinedAt(process, address);
  DWORD context = 0;
  DWORD index = 0;
  if (count == 0 || !queryInlined(process, address, 0, address, address, &context, &index))
    return frame;

  InternalMmapVector<char> buffer(sizeof(SYMBOL_INFOW) + MAX_SYM_NAME * sizeof(wchar_t));
  auto* symbol = reinterpret_cast<SYMBOL_INFOW*>(buffer.data());
  symbol->SizeOfStruct = sizeof(SYMBOL_INFOW);
  symbol->MaxNameLen = MAX_SYM_NAME;
  for (DWORD i = 0; i < count; ++i, ++context)
  {
    DWORD64 offset = 0;
    if (!nameOf(process, address, context, &offset, symbol))
      break;
    frame->info.function = ToUtf8(symbol->Name);
    frame->info.function_offset = offset;
    DWORD column = 0;
    IMAGEHLP_LINEW64 line;
    line.SizeOfStruct = sizeof(line);
    if (lineOf(process, address, context, 0, &column, &line))
    {
      frame->info.file = ToUtf8(line.FileName);
      frame->info.line = line.LineNumber;
    }
    SymbolizedStack* next = SymbolizedStack::New(address);
    next->info.FillModuleInfo(frame->info.module, frame->info.module_offset, frame->info.module_arch);
    frame->next = next;
    frame = next;
  }
  return frame;
}

static void loadSymbolsOf(uptr address, decltype(&::SymLoadModuleExW) load)
{
  MEMORY_BASIC_INFORMATION region;
  wchar_t path[MAX_PATH];
  if (!VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)) || region.Type != MEM_IMAGE)
    return;
  const uptr base = reinterpret_cast<uptr>(region.AllocationBase);
  const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(base), path, ARRAY_SIZE(path));
  if (length == 0 || length == ARRAY_SIZE(path))
    return;
  const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
  load(GetCurrentProcess(), nullptr, path, nullptr, base, headers->OptionalHeader.SizeOfImage, nullptr, 0);
}

// DbgHelp's own list of the process's modules is made under the loader's lock (loadDbgHelp): it is told of each as a report
// first names a function of it.
void LoadSymbolsOf(uptr address)
{
  static auto* const load = fromDbgHelp<decltype(::SymLoadModuleExW)>("SymLoadModuleExW");
  if (!SymGetModuleBase64(GetCurrentProcess(), address))
    loadSymbolsOf(address, load);
}
}

using namespace __sanitizer;

// A first use of DbgHelp, then closed: the program may open it itself.
void __tsan::loadDbgHelp()
{
  const HMODULE module = LoadLibraryA("dbghelp.dll");
  if (!module)
    return; // (the first report says it)
  const auto initialize = reinterpret_cast<decltype(&::SymInitialize)>(GetProcAddress(module, "SymInitialize"));
  const auto load = reinterpret_cast<decltype(&::SymLoadModuleExW)>(GetProcAddress(module, "SymLoadModuleExW"));
  const auto cleanup = reinterpret_cast<decltype(&::SymCleanup)>(GetProcAddress(module, "SymCleanup"));
  if (!initialize || !load || !cleanup || !initialize(GetCurrentProcess(), nullptr, FALSE))
    return;
  // (a system DLL: the program's own PDB may be large)
  loadSymbolsOf(reinterpret_cast<uptr>(GetModuleHandleW(L"kernel32.dll")), load);
  cleanup(GetCurrentProcess());
}
