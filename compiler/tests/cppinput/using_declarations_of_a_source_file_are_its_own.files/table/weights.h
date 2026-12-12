/* A header only the case's source file includes, after its `using local::Weight;`, whose name it uses. */
inline int32_t Weighted(int32_t value)
{
	return Weight(value) + 1;
}
