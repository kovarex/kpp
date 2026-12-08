#include "lib.h"

int main()
{
    lib::Twice twice;
    return twice.of(21) == 42 ? 0 : 1;
}
