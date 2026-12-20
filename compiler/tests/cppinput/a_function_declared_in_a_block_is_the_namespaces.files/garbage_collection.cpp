extern int disabled;

void onDisregardSetDisabled(int objects) { disabled = objects; }

namespace gc
{
int collectedHere(int n) { return n * 2; }
} // namespace gc
