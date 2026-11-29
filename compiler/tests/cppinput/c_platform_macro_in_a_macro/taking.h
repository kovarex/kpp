#ifndef TAKING_H
#define TAKING_H

#define ELEMENT int

/* A statement each platform writes otherwise (opus's ALLOC: _alloca on Windows, alloca elsewhere). */
#ifdef _WIN32
#  define TAKE(var, values, type) var = (type*)((values) + 1)
#else
#  define TAKE(var, values, type) var = (type*)((values) + 2)
#endif

#endif
