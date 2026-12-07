// cppinput: a source file's macro constant defined in a namespace that the code after the namespace names goes before
// the namespace, private, and before the `extern "C" {` blocks around it too, where no declaration is private: Unreal's
// TraceLog wraps LZ4 in `extern "C++" { namespace Trace {` inside lz4.h's `extern "C" {` (Trace/Codec.cpp). The
// converter wrote it in the block, "a private declaration declares a name of its file". One only the namespace names
// (LZ4_MAX_INPUT_SIZE) stays in it.
#include <cstdint>

extern "C" {

extern "C++" { namespace Trace {

#define LZ4_MEMORY_USAGE 14
#define LZ4_MAX_INPUT_SIZE 0x7E000000

int compressBound(int inputSize) { return inputSize > LZ4_MAX_INPUT_SIZE ? 0 : inputSize + inputSize / 255 + 16; }

} }

extern "C++" { namespace Trace {

uint32_t hashTable[1 << (LZ4_MEMORY_USAGE - 2)];

} }

}

int main()
{
  return Trace::compressBound(10) == 26 && sizeof(Trace::hashTable) == 16384 ? 0 : 1;
}
