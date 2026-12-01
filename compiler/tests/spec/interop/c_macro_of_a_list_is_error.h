/* For interop/c_macro_of_a_list_is_error.kpp: object-like macros whose body is a list, values with commas between them
   outside parentheses, which C code writes in braces (d3d9types.h's `#define D3DSINCOSCONST1 -1.5500992e-006f,
   -2.1701389e-005f, 0.0026041667f, 0.00026041668f`, for `float c[4] = {D3DSINCOSCONST1};`): no expression. */
#define LS_SINCOS -1.5500992e-006f, -2.1701389e-005f, 0.0026041667f, 0.00026041668f
#define LS_PAIR 1, 2
