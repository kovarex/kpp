/* The source file's own header, one file with it in kpp: a static of the file it names stays private. */
static int32_t PlusOne(int32_t value);

inline int32_t PlusTwo(int32_t value)
{
	return PlusOne(PlusOne(value));
}
