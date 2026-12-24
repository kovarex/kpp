// The names in a report's stacks. DbgHelp reads them from the program's PDB; LLVM asks it for the function whose code an
// address is in, which in an optimized build is not the one that was written there.
#include "sanitizer_common/sanitizer_common.h"
#include "sanitizer_common/sanitizer_dbghelp.h"
#include "sanitizer_common/sanitizer_symbolizer_internal.h"

namespace __sanitizer
{
// (MinGW-w64's dbghelp.h does not have these)
using SymAddrIncludeInlineTraceFunction = DWORD WINAPI(HANDLE process, DWORD64 address);
using SymQueryInlineTraceFunction = BOOL WINAPI(HANDLE process, DWORD64 startAddress, DWORD startContext, DWORD64 startReturn,
                                                DWORD64 address, DWORD* context, DWORD* frameIndex);
using SymFromInlineContextFunction = BOOL WINAPI(HANDLE process, DWORD64 address, ULONG context, DWORD64* offset, SYMBOL_INFO* symbol);
using SymGetLineFromInlineContextFunction = BOOL WINAPI(HANDLE process, DWORD64 address, ULONG context, DWORD64 moduleBase,
                                                        DWORD* offset, IMAGEHLP_LINE64* line);

template<typename Function>
static Function* fromDbgHelp(const char* name)
{
  auto* function = reinterpret_cast<Function*>(GetProcAddress(GetModuleHandleA("dbghelp.dll"), name));
  CHECK(function);
  return function;
}

// Fills *frame* and the frames it puts after it with the functions inlined at the address, the innermost first. Returns
// the frame left for the function they were inlined into. DbgHelp is initialized and the caller holds the symbolizer's lock.
SymbolizedStack* AddInlinedFrames(uptr address, SymbolizedStack* frame)
{
  static auto* const inlinedAt = fromDbgHelp<SymAddrIncludeInlineTraceFunction>("SymAddrIncludeInlineTrace");
  static auto* const queryInlined = fromDbgHelp<SymQueryInlineTraceFunction>("SymQueryInlineTrace");
  static auto* const nameOf = fromDbgHelp<SymFromInlineContextFunction>("SymFromInlineContext");
  static auto* const lineOf = fromDbgHelp<SymGetLineFromInlineContextFunction>("SymGetLineFromInlineContext");

  const HANDLE process = GetCurrentProcess();
  const DWORD count = inlinedAt(process, address);
  DWORD context = 0;
  DWORD index = 0;
  if (count == 0 || !queryInlined(process, address, 0, address, address, &context, &index))
    return frame;

  InternalMmapVector<char> buffer(sizeof(SYMBOL_INFO) + MAX_SYM_NAME);
  auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer.data());
  symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
  symbol->MaxNameLen = MAX_SYM_NAME;
  for (DWORD i = 0; i < count; ++i, ++context)
  {
    DWORD64 offset = 0;
    if (!nameOf(process, address, context, &offset, symbol))
      break;
    frame->info.function = internal_strdup(symbol->Name);
    frame->info.function_offset = offset;
    DWORD column = 0;
    IMAGEHLP_LINE64 line;
    line.SizeOfStruct = sizeof(line);
    if (lineOf(process, address, context, 0, &column, &line))
    {
      frame->info.file = internal_strdup(line.FileName);
      frame->info.line = line.LineNumber;
    }
    SymbolizedStack* next = SymbolizedStack::New(address);
    next->info.FillModuleInfo(frame->info.module, frame->info.module_offset, frame->info.module_arch);
    frame->next = next;
    frame = next;
  }
  return frame;
}
}
