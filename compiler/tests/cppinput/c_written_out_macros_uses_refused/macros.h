/* Macros whose uses written-out-macros.txt cannot write out as C expands them there */
#define QUOTE(x) #x
#define NAME(x) x##_name
#define LATER(x) APPLY
#define APPLY(x) ((x) + 1)
#define SELF(x) SELF(x)
