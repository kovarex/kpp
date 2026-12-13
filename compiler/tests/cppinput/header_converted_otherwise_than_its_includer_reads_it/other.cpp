// A file that includes step.h without FAST: the header is preprocessed so, once (another file's #include not having
// FAST first, the converter does not give it main.cpp's).
#include "step.h"

int other_step() { return stepped(0); }
