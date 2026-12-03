/* GCC's packed and aligned attributes where C headers write them (c_gcc_packed_and_aligned_attributes.kpp): after a
   struct's closing brace (glibc's epoll_event, curl's smb.h), after its keyword, on a member after its name or before
   its type, in a typedef (zstd's unalign16), with an alignment beside them, without a value, and on a union; and a
   member of an aligned type in a packed struct or union, which Windows' MSVC dialect keeps at its type's alignment. */
struct SpecAfterBrace { char kind; int status; } __attribute__((packed));
struct __attribute__((__packed__)) SpecAfterKeyword { char kind; long long size; };
typedef struct { char kind; short value; } __attribute__((packed)) SpecPackedTypedef;
struct SpecPackedMember { char kind; int status __attribute__((packed)); short after; };
struct SpecPackedFirstDeclarator { char kind; int first __attribute__((packed)), second; };
struct SpecInner { char c; int x; };
struct SpecPackedBeforeKeyword { char kind; __attribute__((packed)) struct SpecInner inner; char after; };
struct SpecPackedBeforeDefinition
{
  char kind;
  __attribute__((packed)) struct SpecDefined { char c; int x; } defined;
  char after;
};
struct SpecPackedAligned { char kind; int status; } __attribute__((packed, aligned(2)));
struct SpecPackedKeepsMemberAlignment
{
  char kind;
  int status __attribute__((aligned(8)));
  char tail;
} __attribute__((packed));
struct SpecAlignedAfterBrace { char c; } __attribute__((aligned(16)));
struct SpecPackedHoldsAligned { char kind; struct SpecAlignedAfterBrace inner; } __attribute__((packed));
struct SpecPackedMemberOfAlignedType { char kind; struct SpecAlignedAfterBrace inner __attribute__((packed)); };
union SpecPackedUnionHoldsAligned { char c; struct SpecAlignedAfterBrace inner; } __attribute__((packed));
struct SpecPackedHoldsAlignedArray { char kind; struct SpecAlignedAfterBrace inner[2]; } __attribute__((packed));
struct __attribute__((aligned(8))) SpecAlignedAfterKeyword { char c; };
struct SpecAlignedWithoutValue { char c; } __attribute__((aligned));
struct SpecAlignedFirstDeclarator { char c; int first __attribute__((aligned(16))), second; };
struct SpecAlignedBeforeKeyword { char c; __attribute__((aligned(16))) struct SpecDefinedToo { int x; } plain; int after; };
union SpecPackedUnion { char c[5]; int x __attribute__((aligned(8))); double d; } __attribute__((packed));
union SpecAlignedUnion { char c; } __attribute__((aligned(16)));

unsigned long long spec_layout(int which);
void spec_fill(struct SpecPackedKeepsMemberAlignment* p, struct SpecPackedMember* q, struct SpecPackedAligned pair[2]);
void spec_fill_aligned(struct SpecPackedHoldsAligned* h, struct SpecPackedMemberOfAlignedType* m,
                       struct SpecPackedHoldsAlignedArray* a);
