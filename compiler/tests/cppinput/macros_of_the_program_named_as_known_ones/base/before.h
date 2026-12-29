#pragma once

// The known one, as the conversion writes it: its argument.
#define _T(x) x

inline const char* plainTitle() { return _T("plain"); }

#undef _T
