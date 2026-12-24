/* Typedefs to which MSVC's __declspec(align(N)) gives an alignment of their own (c_declspec_aligned_typedef_is_not_imported.kpp),
   beside a struct it aligns, written before its keyword, as winnt.h's DECLSPEC_ALIGN is. */
struct spec_ms_vector { float x, y, z; };
typedef __declspec(align(16)) struct spec_ms_vector spec_ms_aligned_vector;
typedef __declspec(align(8)) int spec_ms_aligned_int;
typedef __declspec(align(32)) struct { int x; } spec_ms_aligned_struct;
