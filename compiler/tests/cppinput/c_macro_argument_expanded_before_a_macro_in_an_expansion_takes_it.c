/* A macro's argument that its body passes on to another macro, which pastes or stringizes it, where the macro is used in
   another macro's expansion: C puts the argument in with its macros expanded (C11 6.10.3.1) there too. curl's
   CURL_OFF_T_MAX is CURL_OFF_T_C(0x7FFFFFFFFFFFFFFF), CURL_OFF_T_C(Val) passes CURL_SUFFIX_CURL_OFF_T (L on 64-bit
   Linux) through CURLINC_OFF_T_C_HLPR1(Val, Suffix) to HLPR2's `Val ## Suffix`; the conversion pasted the macro's name,
   `0x7FFFFFFFFFFFFFFFCURL_SUFFIX_CURL_OFF_T`, which named no literal suffix, and the two-level STRING_OF(LEVEL) in a
   macro's expansion made "LEVEL", not "3" (a silent wrong string). A macro that pastes or stringizes its own argument
   takes it as written, as in C. */
#define SUFFIX_OFF_T LL
#define OFF_T_C_HLPR2(Val, Suffix) Val##Suffix
#define OFF_T_C_HLPR1(Val, Suffix) OFF_T_C_HLPR2(Val, Suffix)
#define OFF_T_C(Val) OFF_T_C_HLPR1(Val, SUFFIX_OFF_T)
#define OFF_T_MAX OFF_T_C(0x7FFFFFFFFFFFFFFF)
#define OFF_T_MIN (-OFF_T_MAX - 1)
#define NAME_OF(x) #x
#define STRING_OF(x) NAME_OF(x)
#define LEVEL 3
#define LEVEL_TEXT STRING_OF(LEVEL)
#define LEVEL_NAME NAME_OF(LEVEL)

static int same(const char *a, const char *b)
{
  while (*a != 0 && *a == *b)
  {
    ++a;
    ++b;
  }
  return *a == *b;
}

int main(void)
{
  long long limit = OFF_T_MAX;
  long long low = OFF_T_MIN;
  if (limit != 9223372036854775807LL || low >= 0 || low + limit != -1)
    return 1;
  if (!same(LEVEL_TEXT, "3") || !same(LEVEL_NAME, "LEVEL"))
    return 2;
  return 0;
}
