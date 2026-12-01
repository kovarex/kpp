/* A table its one includer compiles with the macros it defines before including it: MKCOLOUR, its own, and TWICE,
 * from a header it includes before it. */
static const uint32_t _colours[] = {
	MKCOLOUR(0x01020304),
	TWICE(MKCOLOUR(0x05060708)),
};
