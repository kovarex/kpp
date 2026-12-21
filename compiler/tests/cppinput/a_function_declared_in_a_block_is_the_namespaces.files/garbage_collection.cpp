typedef int int32;

struct Count
{
	int n;
};

extern int disabled;

void onDisregardSetDisabled(int32 objects) { disabled = objects; }

namespace gc
{
int collectedHere(Count count, int32 more) { return count.n * 2 + more; }
} // namespace gc
