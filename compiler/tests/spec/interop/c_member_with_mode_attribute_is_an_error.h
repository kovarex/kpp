/* A struct whose member GCC's mode attribute gives another size than its type's
   (c_member_with_mode_attribute_is_an_error.kpp), and one beside it without. */
struct SpecModeMember { int wide __attribute__((mode(DI))); int after; };
struct SpecPlainMembers { int narrow; int after; };
