// cppinput: a header that every #include of it reads inside one namespace, directly or through another such header, is
// that namespace's, as C++ declares its names there. glog's logging.h and raw_logging.h include log_severity.h and
// vlog_is_on.h inside `namespace google {`, and vlog_is_on.h includes log_severity.h: their names were global in the
// conversion, `google::GLOG_ERROR` and the like not declared (35 errors of Blender's check).
#include "logging.h"
#include "raw_logging.h"

namespace logs {

int logged(LogSeverity severity) { return severe(severity) ? severity : 0; }
int raw_logged(LogSeverity severity) { return severity < NUM_SEVERITIES ? severity + 1 : 0; }
int symbolized(int pc);

}  // namespace logs

int main()
{
  logs::LogSeverity error = logs::ERROR;
  int counts = logs::logged(error) + logs::raw_logged(logs::LOG_INFO) + LOG_DFATAL_COUNT();
  return error == logs::LOG_ERROR && logs::severe(logs::WARNING) && counts == 2 + 1 + 1 && logs::symbolized(1) == 3 ? 0 : 1;
}
