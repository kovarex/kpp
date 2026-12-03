/* stddef.h's offsetof and clang's answers to the attribute tests of libpng's pngconf.h, which the C mode did not
   have: each an error ("an #if tests offsetof, which nothing the conversion reads defines"). pngpriv.h aligns by
   offsetof where it is defined, as it is after pngconf.h's #include <stddef.h>. */
#include <stddef.h>

#ifdef offsetof
int offsetofDefined = 1;
#else
int offsetofDefined = 0;
#endif

#if __has_attribute(__warn_unused_result__) && __has_attribute(__noreturn__) && __has_attribute(__malloc__) && \
  __has_attribute(__deprecated__) && __has_extension(attribute_unavailable_with_message)
int attributes = 1;
#else
int attributes = 0;
#endif

int main(void)
{
  return offsetofDefined + attributes == 2 ? 0 : 1;
}
