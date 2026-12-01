/* A system header's object-like macros of type words and qualifiers, which the library's code writes as types: X11's
   Xlib.h `#define Bool int` and `#define Status int`, its Xfuncproto.h `#define _Xconst const`, in SDL3's X11 code
   (`static Bool isMapNotify(...)`, `Status status = 0;`, and in the arguments of its SDL_X11_SYM, which declares each
   Xlib function it loads, `SDL_X11_SYM(int, XStoreName, (Display *a, Window b, _Xconst char *c), ...)`). Written out
   where the code names them, the library's macros' arguments too, as C expands them, in the files that include their
   header and in a header of the library's that those include after it (settings.h, as SDL3's xsettings-client.h): kpp's
   C import declares nothing of such a name that the converted code could name (Bool is a constant there, which no type
   is, and _Xconst nothing). They were names kept as written, and `_Xconst char *name` a parse error. (The test machines
   have no X11: the three are given to stddef.h in the case's system headers.) */
#include <stddef.h>
#include "settings.h"

#define DECLARE(rc, fn, params) typedef rc (*fn##_function) params
DECLARE(Bool, check, (Bool flag, _Xconst char *name));
DECLARE(Status, report, (_Xconst char *text, int length));

static Bool checked(Bool flag, _Xconst char *name)
{
    return flag && name[0] == 'x';
}

static Status reported(_Xconst char *text, int length)
{
    Status status = 0;
    for (int i = 0; i < length; ++i)
        status += text[i] == 'a';
    return status;
}

Bool settled(int value)
{
    return value > 2;
}

int main(void)
{
    check_function check = checked;
    report_function report = reported;
    settled_function settle = settled;
    Bool (*predicate)(int) = settled;
    _Xconst char *name = "xlib";
    char _Xconst *text = "banana";
    Bool flag = (Bool)1;
    if (!check(flag, name) || check(0, name) || report(text, 6) != 3)
        return 1;
    if (!settle(3) || predicate(2))
        return 2;
    if (sizeof(Bool) != sizeof(int) || sizeof(Status) != sizeof(int))
        return 3;
    return 0;
}
