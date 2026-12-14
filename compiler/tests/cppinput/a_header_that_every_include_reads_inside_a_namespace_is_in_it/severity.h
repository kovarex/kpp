// A logging library's severities, which its headers include inside their namespace (glog's log_severity.h, included
// inside `namespace google {` by logging.h and raw_logging.h, and by vlog_is_on.h, itself included so).
#ifndef SEVERITY_H
#define SEVERITY_H

typedef int LogSeverity;

const int LOG_INFO = 0, LOG_WARNING = 1, LOG_ERROR = 2, NUM_SEVERITIES = 3;
const int INFO = LOG_INFO, WARNING = LOG_WARNING, ERROR = LOG_ERROR;

// (the severity a debug build's fatal errors log with: a macro of the namespace's names, which its users qualify,
// `logs::DFATAL_LEVEL`, as glog's `google::DFATAL_LEVEL`)
#define DFATAL_LEVEL WARNING

#endif  // SEVERITY_H
