/* For interop/c_macro_renaming_a_name_the_header_declares.kpp: a header that declares a type and a function,
   then makes their names macros of other ones, as the Windows SDK's tlhelp32.h does under UNICODE: its ANSI
   `typedef struct tagPROCESSENTRY32 {...} PROCESSENTRY32;` and `BOOL Process32First(HANDLE, LPPROCESSENTRY32)`,
   then `#define PROCESSENTRY32 PROCESSENTRY32W` and `#define Process32First Process32FirstW`. C code after the
   header reads ENTRY as WIDE_ENTRY and first as firstWide; the declarations before the macros keep the names
   they were written with, which that code cannot write, and firstOfNarrow calls the first written before them. */
typedef struct WideEntry
{
  int size;
  long long extra;
} WIDE_ENTRY;
int firstWide(WIDE_ENTRY* entry);

typedef struct NarrowEntry
{
  int size;
} ENTRY;
typedef ENTRY* PENTRY;
int first(PENTRY entry);
static inline int firstOfNarrow(PENTRY entry)
{
  return first(entry);
}

#define ENTRY WIDE_ENTRY
#define first firstWide
