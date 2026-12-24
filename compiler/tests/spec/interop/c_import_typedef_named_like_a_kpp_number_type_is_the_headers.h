/* For interop/c_import_typedef_named_like_a_kpp_number_type_is_the_headers.kpp: a header whose own u32 and i16 are
   wider than kpp's. */
typedef unsigned long long u32;
typedef int i16;

typedef struct Reading
{
  u32 value;
  i16 step;
} Reading;

Reading reading_made(u32 value, i16 step);
u32 reading_total(const Reading* readings, int count);
int reading_size(void);
static inline u32 reading_top(void) { return 0x100000001ull; }
