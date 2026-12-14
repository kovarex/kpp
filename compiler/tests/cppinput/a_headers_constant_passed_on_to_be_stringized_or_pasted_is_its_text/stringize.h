#pragma once

// The two-level idioms: the outer macro passes its argument on, which C expands first, and the inner one stringizes
// or pastes what it gets.
#define STR(x) #x
#define XSTR(x) STR(x)
#define CAT(a, b) a##b
#define XCAT(a, b) CAT(a, b)
