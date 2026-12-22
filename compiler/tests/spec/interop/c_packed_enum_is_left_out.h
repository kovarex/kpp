/* A packed enum, as linux/usb/ch11.h has one, and a struct that holds one (c_packed_enum_is_left_out.kpp). */
enum SpecPackedEnum { SPEC_SMALL, SPEC_LARGE } __attribute__((packed));
struct SpecHoldsPackedEnum { enum { SPEC_ON, SPEC_OFF } __attribute__((packed)) state; int after; };
