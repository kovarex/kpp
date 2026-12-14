// The library's verbosity, which includes the severities in turn (glog's vlog_is_on.h).
#ifndef VERBOSITY_H
#define VERBOSITY_H

#include "severity.h"

inline bool severe(LogSeverity severity) { return severity >= WARNING; }

#endif  // VERBOSITY_H
