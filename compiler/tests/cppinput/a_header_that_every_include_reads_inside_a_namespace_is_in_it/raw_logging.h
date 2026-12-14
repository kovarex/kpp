// The library's logging that allocates nothing, the same headers included inside the namespace (glog's raw_logging.h).
#pragma once

namespace logs {

#include "severity.h"
#include "verbosity.h"

int raw_logged(LogSeverity severity);

}  // namespace logs
