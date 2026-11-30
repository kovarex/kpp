/* A packed enum, as linux/usb/ch11.h has one, and a packed struct with bit fields, as linux/idxd.h has
   (c_packed_enum_and_bit_fields_are_errors.kpp). */
struct SpecPackedBits { unsigned char kind; unsigned int low : 4; unsigned int high : 30; } __attribute__((packed));
enum SpecPackedEnum { SPEC_SMALL, SPEC_LARGE } __attribute__((packed));
struct SpecHoldsPackedEnum { enum { SPEC_ON, SPEC_OFF } __attribute__((packed)) state; int after; };
