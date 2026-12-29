#pragma once
// (its includer defines BASE)
#define LABEL BASE "7"
#define SUFFIX (".kpp")
#define ENDING (SUFFIX)
#define BOTH (BASE ".kpp")
inline int labelSize() { return int(sizeof(LABEL)); }
inline int suffixSize() { return int(sizeof(SUFFIX)); }
inline int endingSize() { return int(sizeof(ENDING)); }
inline int bothSize() { return int(sizeof(BOTH)); }
