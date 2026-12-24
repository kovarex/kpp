/* For interop/c_struct_of_long_double_off_windows_is_error.kpp: C structs that store a long double, as clang's stddef.h
   has max_align_t's second member, and one that points to one. */
typedef long double spec_real;
struct SpecSample { char kind; long double value; };
struct SpecRow { spec_real cells[3]; int count; };
struct SpecView { const long double* cells; int count; };
#define SPEC_REAL_SIZE sizeof(long double)
