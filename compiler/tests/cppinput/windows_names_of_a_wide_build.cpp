// Windows' functions with an A and a W form in a build that defines UNICODE (Unreal Engine's; this case's conversion is
// told so by windows_names_of_a_wide_build.options, `--convert-define UNICODE`): windows.h names the W one there,
// GetModuleHandle is GetModuleHandleW and GetModuleFileNameEx K32GetModuleFileNameExW, and the converter writes them so,
// where the game's narrow build has the A ones. Unreal's `GetModuleHandle(TEXT("ntdll.dll"))` was GetModuleHandleA of a
// wide string. (The two forms here stand in for windows.h's and psapi.h's.)
int GetModuleHandleA(const char* name)
{
  return name[0] == 'n' ? 1 : 0;
}

int GetModuleHandleW(const wchar_t* name)
{
  return name[0] == L'n' ? 2 : 0;
}

int K32GetModuleFileNameExA(void*, void*, char* name, int)
{
  name[0] = 'a';
  return 1;
}

int K32GetModuleFileNameExW(void*, void*, wchar_t* name, int)
{
  name[0] = L'w';
  return 2;
}

int main()
{
  if (GetModuleHandle(L"ntdll.dll") != 2)
    return 1;
  wchar_t name[8] = {};
  if (GetModuleFileNameEx(nullptr, nullptr, name, 8) != 2 || name[0] != L'w')
    return 2;
  return 0;
}
