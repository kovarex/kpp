// tchar.h's _T and winnt.h's TEXT in a build that defines UNICODE (Unreal Engine's; this case's conversion is told so by
// text_macros_of_a_wide_build.options, `--convert-define UNICODE`): `_T("%s\n")` is `L"%s\n"` there, a wide string, and
// `_T('x')` a wide character, and the converter writes them so, where the game's narrow build has the narrow ones.
// Unreal's `_tprintf(_T("%s\n"), Data)` (its OutputDeviceRedirector) was wprintf of a narrow string, "a pointer (const
// char*) does not convert to const wchar_t* without a cast".
int main()
{
  const wchar_t* format = _T("%s\n");
  if (format[0] != L'%' || format[1] != L's' || format[2] != L'\n' || format[3] != L'\0')
    return 1;
  const wchar_t* name = TEXT("abc");
  if (name[2] != L'c')
    return 2;
  wchar_t letter = _T('x');
  return letter == L'x' ? 0 : 3;
}
