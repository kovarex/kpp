// A chain of typedefs of a class template's instances, each one's constant arguments naming the previous typedef's members,
// as Unreal's TraceLog declares each trace event's fields (Trace.h's TRACE_PRIVATE_EVENT_FIELD: `typedef
// UE::Trace::TField<Field1_Meta::Index + 1, Field1_Meta::Offset + Field1_Meta::Size, Type> Field2_Meta;`), the members
// enumerators as TField has them and static constexpr ones, in a class and at namespace scope: converted as written, in
// time linear in the chain's links (each link's type is converted once; until 2026-12-20 each mention of a typedef as a
// qualifier converted it again with every link before it, doubling the time with each link: 18 links took 26 s).
#include <cstdio>
#include <cstdint>

namespace UE {
namespace Trace {

template <int InIndex, int InOffset, typename Type>
struct TField
{
  enum
  {
    Index = InIndex,
    Offset = InOffset,
    Size = sizeof(Type),
  };
};

template <int InIndex, int InOffset, typename Type>
struct TConstantField
{
  static constexpr int Index = InIndex;
  static constexpr int Offset = InOffset;
  static constexpr int Size = sizeof(Type);
};

} // namespace Trace
} // namespace UE

struct FTraceEvent
{
  typedef UE::Trace::TField<0, 0, uint32_t> Field1_Meta;
  typedef UE::Trace::TField<Field1_Meta::Index + 1, Field1_Meta::Offset + Field1_Meta::Size, uint32_t> Field2_Meta;
  typedef UE::Trace::TField<Field2_Meta::Index + 1, Field2_Meta::Offset + Field2_Meta::Size, uint64_t> Field3_Meta;
  typedef UE::Trace::TField<Field3_Meta::Index + 1, Field3_Meta::Offset + Field3_Meta::Size, uint16_t> Field4_Meta;
  typedef UE::Trace::TField<Field4_Meta::Index + 1, Field4_Meta::Offset + Field4_Meta::Size, uint32_t> Field5_Meta;
  typedef UE::Trace::TField<Field5_Meta::Index + 1, Field5_Meta::Offset + Field5_Meta::Size, uint64_t> Field6_Meta;
  typedef UE::Trace::TField<Field6_Meta::Index + 1, Field6_Meta::Offset + Field6_Meta::Size, uint16_t> Field7_Meta;
  typedef UE::Trace::TField<Field7_Meta::Index + 1, Field7_Meta::Offset + Field7_Meta::Size, uint32_t> Field8_Meta;
  typedef UE::Trace::TField<Field8_Meta::Index + 1, Field8_Meta::Offset + Field8_Meta::Size, uint64_t> Field9_Meta;
  typedef UE::Trace::TField<Field9_Meta::Index + 1, Field9_Meta::Offset + Field9_Meta::Size, uint16_t> Field10_Meta;
  typedef UE::Trace::TField<Field10_Meta::Index + 1, Field10_Meta::Offset + Field10_Meta::Size, uint32_t> Field11_Meta;
  typedef UE::Trace::TField<Field11_Meta::Index + 1, Field11_Meta::Offset + Field11_Meta::Size, uint64_t> Field12_Meta;
  typedef UE::Trace::TField<Field12_Meta::Index + 1, Field12_Meta::Offset + Field12_Meta::Size, uint16_t> Field13_Meta;
  typedef UE::Trace::TField<Field13_Meta::Index + 1, Field13_Meta::Offset + Field13_Meta::Size, uint32_t> Field14_Meta;
  typedef UE::Trace::TField<Field14_Meta::Index + 1, Field14_Meta::Offset + Field14_Meta::Size, uint64_t> Field15_Meta;
  typedef UE::Trace::TField<Field15_Meta::Index + 1, Field15_Meta::Offset + Field15_Meta::Size, uint16_t> Field16_Meta;
  typedef UE::Trace::TField<Field16_Meta::Index + 1, Field16_Meta::Offset + Field16_Meta::Size, uint32_t> Field17_Meta;
  typedef UE::Trace::TField<Field17_Meta::Index + 1, Field17_Meta::Offset + Field17_Meta::Size, uint64_t> Field18_Meta;
  typedef UE::Trace::TField<Field18_Meta::Index + 1, Field18_Meta::Offset + Field18_Meta::Size, uint16_t> Field19_Meta;
  typedef UE::Trace::TField<Field19_Meta::Index + 1, Field19_Meta::Offset + Field19_Meta::Size, uint32_t> Field20_Meta;
  typedef UE::Trace::TField<Field20_Meta::Index + 1, Field20_Meta::Offset + Field20_Meta::Size, uint64_t> Field21_Meta;
  typedef UE::Trace::TField<Field21_Meta::Index + 1, Field21_Meta::Offset + Field21_Meta::Size, uint16_t> Field22_Meta;
  typedef UE::Trace::TField<Field22_Meta::Index + 1, Field22_Meta::Offset + Field22_Meta::Size, uint32_t> Field23_Meta;
  typedef UE::Trace::TField<Field23_Meta::Index + 1, Field23_Meta::Offset + Field23_Meta::Size, uint64_t> Field24_Meta;
};

typedef UE::Trace::TConstantField<0, 0, uint8_t> Constant1_Meta;
typedef UE::Trace::TConstantField<Constant1_Meta::Index + 1, Constant1_Meta::Offset + Constant1_Meta::Size, uint16_t> Constant2_Meta;
typedef UE::Trace::TConstantField<Constant2_Meta::Index + 1, Constant2_Meta::Offset + Constant2_Meta::Size, uint16_t> Constant3_Meta;
typedef UE::Trace::TConstantField<Constant3_Meta::Index + 1, Constant3_Meta::Offset + Constant3_Meta::Size, uint16_t> Constant4_Meta;
typedef UE::Trace::TConstantField<Constant4_Meta::Index + 1, Constant4_Meta::Offset + Constant4_Meta::Size, uint16_t> Constant5_Meta;
typedef UE::Trace::TConstantField<Constant5_Meta::Index + 1, Constant5_Meta::Offset + Constant5_Meta::Size, uint16_t> Constant6_Meta;
typedef UE::Trace::TConstantField<Constant6_Meta::Index + 1, Constant6_Meta::Offset + Constant6_Meta::Size, uint16_t> Constant7_Meta;
typedef UE::Trace::TConstantField<Constant7_Meta::Index + 1, Constant7_Meta::Offset + Constant7_Meta::Size, uint16_t> Constant8_Meta;
typedef UE::Trace::TConstantField<Constant8_Meta::Index + 1, Constant8_Meta::Offset + Constant8_Meta::Size, uint16_t> Constant9_Meta;
typedef UE::Trace::TConstantField<Constant9_Meta::Index + 1, Constant9_Meta::Offset + Constant9_Meta::Size, uint16_t> Constant10_Meta;
typedef UE::Trace::TConstantField<Constant10_Meta::Index + 1, Constant10_Meta::Offset + Constant10_Meta::Size, uint16_t> Constant11_Meta;
typedef UE::Trace::TConstantField<Constant11_Meta::Index + 1, Constant11_Meta::Offset + Constant11_Meta::Size, uint16_t> Constant12_Meta;
typedef UE::Trace::TConstantField<Constant12_Meta::Index + 1, Constant12_Meta::Offset + Constant12_Meta::Size, uint16_t> Constant13_Meta;
typedef UE::Trace::TConstantField<Constant13_Meta::Index + 1, Constant13_Meta::Offset + Constant13_Meta::Size, uint16_t> Constant14_Meta;
typedef UE::Trace::TConstantField<Constant14_Meta::Index + 1, Constant14_Meta::Offset + Constant14_Meta::Size, uint16_t> Constant15_Meta;
typedef UE::Trace::TConstantField<Constant15_Meta::Index + 1, Constant15_Meta::Offset + Constant15_Meta::Size, uint16_t> Constant16_Meta;
typedef UE::Trace::TConstantField<Constant16_Meta::Index + 1, Constant16_Meta::Offset + Constant16_Meta::Size, uint16_t> Constant17_Meta;
typedef UE::Trace::TConstantField<Constant17_Meta::Index + 1, Constant17_Meta::Offset + Constant17_Meta::Size, uint16_t> Constant18_Meta;
typedef UE::Trace::TConstantField<Constant18_Meta::Index + 1, Constant18_Meta::Offset + Constant18_Meta::Size, uint16_t> Constant19_Meta;
typedef UE::Trace::TConstantField<Constant19_Meta::Index + 1, Constant19_Meta::Offset + Constant19_Meta::Size, uint16_t> Constant20_Meta;
typedef UE::Trace::TConstantField<Constant20_Meta::Index + 1, Constant20_Meta::Offset + Constant20_Meta::Size, uint16_t> Constant21_Meta;
typedef UE::Trace::TConstantField<Constant21_Meta::Index + 1, Constant21_Meta::Offset + Constant21_Meta::Size, uint16_t> Constant22_Meta;
typedef UE::Trace::TConstantField<Constant22_Meta::Index + 1, Constant22_Meta::Offset + Constant22_Meta::Size, uint16_t> Constant23_Meta;
typedef UE::Trace::TConstantField<Constant23_Meta::Index + 1, Constant23_Meta::Offset + Constant23_Meta::Size, uint16_t> Constant24_Meta;

int main()
{
  int fieldIndex = FTraceEvent::Field24_Meta::Index;
  int fieldOffset = FTraceEvent::Field24_Meta::Offset;
  int constantOffset = Constant24_Meta::Offset;
  printf("%d %d %d\n", fieldIndex, fieldOffset, constantOffset);
  return fieldIndex == 23 && constantOffset == 45 ? 0 : 1;
}
