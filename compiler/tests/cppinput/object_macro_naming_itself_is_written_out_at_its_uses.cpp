// cppinput: an object macro whose text names the macro itself (Blender's bmesh_opdefines.cc `#define BM_FACE
// ((eBMOpSlotSubType_Elem)BM_FACE)`, which gives the enumerator BM_FACE another enumeration's type) is written out at
// its uses, where the name in its text is what it names without the macro: C does not replace a macro's name in its
// own text (until 2026-12-07 it was `const auto BM_FACE = ((eBMOpSlotSubType_Elem)BM_FACE);`, a constant that read
// itself, on which kpp's check of Blender recursed until its stack ran out)
enum
{
  BM_VERT = 1,
  BM_EDGE = 2,
  BM_FACE = 8
};
enum eSubType
{
  SUBTYPE_VERT = BM_VERT,
  SUBTYPE_EDGE = BM_EDGE,
  SUBTYPE_FACE = BM_FACE
};

#define BM_FACE ((eSubType)BM_FACE)
#define BM_EDGE ((eSubType)BM_EDGE)

struct Slot
{
  const char *name;
  eSubType type;
};

static const Slot slots[] = {{"faces", BM_FACE}, {"edges", BM_EDGE}};

int main()
{
  return slots[0].type == SUBTYPE_FACE && slots[1].type == SUBTYPE_EDGE && BM_VERT == 1 ? 0 : 1;
}
