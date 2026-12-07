#include "label.h"

namespace ccl
{
unique_ptr<string> label(int id) { return make_unique<string>(twice(to_string(id))); }
}
