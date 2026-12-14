// The library's logging, its severities and verbosity included inside its namespace (glog's logging.h).
#ifndef LOGGING_H
#define LOGGING_H

namespace logs {

#include "severity.h"
#include "verbosity.h"

int logged(LogSeverity severity);

}  // namespace logs

#define LOG_DFATAL_COUNT() logs::logged(logs::DFATAL_LEVEL)

#endif  // LOGGING_H
