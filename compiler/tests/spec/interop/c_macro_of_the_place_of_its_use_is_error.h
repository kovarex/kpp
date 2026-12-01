/* For interop/c_macro_of_the_place_of_its_use_is_error.kpp: object-like macros whose body is the line or the file where
   they are used, through a function-like macro, as OpenCL's cl.h's `#define CL_PROGRAM_STRING_DEBUG_INFO "#line "
   __CL_STRINGIFY(__LINE__) " \"" __FILE__ "\" \n\n"`, and one of __COUNTER__, which counts its uses. */
#define PU_STRINGIFY(x) PU_STRINGIFY2(x)
#define PU_STRINGIFY2(x) #x
#define PU_HERE "#line " PU_STRINGIFY(__LINE__) " \"" __FILE__ "\""
#define PU_LINE PU_STRINGIFY(__LINE__)
#define PU_NEXT PU_STRINGIFY(__COUNTER__)
