#pragma once

struct LogRef
{
  const char *name;
  int count;
};

inline void log_note(LogRef *ref, int amount) { ref->count += amount; }

// A statement macro the uses' arguments go into, as Blender's CLG_log.h's CLOG_WARN takes `LOG`.
#define LOG_AT(ref, amount) \
  { \
    LogRef *_ref = (ref); \
    log_note(_ref, amount); \
  } \
  ((void)0)
#define LOG_NOTE(ref, amount) LOG_AT(ref, amount)
