// cppinput: a #define inside a namespace that the code after the namespace names (imgui.cpp's `#define
// STB_TEXTEDIT_K_LEFT 0x10000` in its namespace ImGuiStb, where it configures the stb_textedit.h included after
// it, and InputTextEx's `case STB_TEXTEDIT_K_LEFT:` outside it): a macro is no namespace's, so its constant goes
// before the namespace, private to the file, where a constant of the namespace was not declared after it. One
// only the namespace names stays in it.
namespace Keys
{
#define KEY_LEFT 0x10000 // the left arrow
#define KEY_SHIFT 0x20000
#define KEY_COUNT 2

int keyCount() { return KEY_COUNT; }
bool isLeft(int key) { return (key & ~KEY_SHIFT) == KEY_LEFT; }
}

int main()
{
  if (!Keys::isLeft(KEY_LEFT | KEY_SHIFT) || Keys::isLeft(KEY_SHIFT))
    return 1;
  return Keys::keyCount() == 2 ? 0 : 2;
}
