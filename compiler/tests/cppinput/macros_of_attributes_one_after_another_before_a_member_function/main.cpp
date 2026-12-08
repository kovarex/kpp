#include "lib.h"

int main()
{
    return lib::Token::name(0)[0] == 'n' && lib::Token::length(1) == 5 ? 0 : 1;
}
