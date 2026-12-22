#pragma once
#include "span.h"

/* EDGE is defined where this header is read, SIDE no more. */
const Size edge(EDGE);

template<typename SIDE> int doubled(SIDE side) { return side * 2; }
