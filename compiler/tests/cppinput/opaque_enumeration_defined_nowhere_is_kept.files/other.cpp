enum class EMode : unsigned short;

static unsigned modeOf(EMode mode) { return unsigned(mode) + 1; }

int other() { return int(modeOf(static_cast<EMode>(9))); }
