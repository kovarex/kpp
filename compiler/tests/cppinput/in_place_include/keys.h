// A header whose code its includer's macros make: KEY_TYPE, KEY_SCALE and KEY_BASE are the includer's.
#ifndef KEYS_H
#define KEYS_H
KEY_TYPE keyCount();
#endif

#ifdef KEYS_IMPLEMENTATION
KEY_TYPE scaled(KEY_TYPE k) { return KEY_BASE(k) * KEY_SCALE; }
KEY_TYPE keyCount() { return 2; }
#endif
