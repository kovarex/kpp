// cppinput: namespace macros that a header defines for C++ and, empty, for C (audaspace's Audaspace.h: `#ifdef
// __cplusplus` `#define AUD_NAMESPACE_BEGIN namespace aud {` ... `#else` `#define AUD_NAMESPACE_BEGIN` ...; here also the
// other way round, `#if !defined(__cplusplus)` first): the definitions for C are dead in C++, so the macros open and
// close their namespaces as macros defined once do (namespace_macros_read_as_namespaces). Until 2026-12-07 a macro of
// two bodies stayed a name, which kpp does not parse.
#ifdef __cplusplus
#define AUD_NAMESPACE_BEGIN namespace aud {
#define AUD_NAMESPACE_END }
#else
#define AUD_NAMESPACE_BEGIN
#define AUD_NAMESPACE_END
#endif

#if !defined(__cplusplus)
#define TOOLS_BEGIN
#define TOOLS_END
#else
#define TOOLS_BEGIN namespace tools {
#define TOOLS_END }
#endif

AUD_NAMESPACE_BEGIN
static int twice(int x)
{
  return 2 * x;
}
AUD_NAMESPACE_END

TOOLS_BEGIN
int thrice(int x)
{
  return 3 * x;
}
TOOLS_END

int main()
{
  return aud::twice(3) + tools::thrice(1) == 9 ? 0 : 1;
}
