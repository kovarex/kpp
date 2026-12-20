#include "constants_of_a_source_file_are_its_own.h"

enum Limits { LIMIT = 1 };

namespace lib {

int third() { return SHARED + LIMIT; }

}
