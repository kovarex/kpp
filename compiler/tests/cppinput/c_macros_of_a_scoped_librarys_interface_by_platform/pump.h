/* A scoped library's interface macros whose #define line is one for all platforms and gives each its own text, or a name
   on some of them only: the platforms' conversions are made one, each platform's names as they are there. */
#ifndef PUMP_H
#define PUMP_H
#include <stdint.h>

typedef struct pump_st { int level; } PUMP;

#if defined(_WIN32)
#define PUMP_START 3
#define PUMP_UNIT "bar"
#define pump_word uint32_t
#define pump_kick(pump) ((pump)->level += 2)
#elif defined(__linux__)
#define PUMP_START 4
#define PUMP_UNIT "kPa"
#define pump_word uint64_t
#define pump_kick(pump) pump_push(pump, 5)
#else
#define PUMP_START pump_level(0)
#define PUMP_UNIT 7
#define pump_word uint64_t
#define pump_kick(pump) pump_push(pump, 5)
#endif

int pump_level(const PUMP *pump);
int pump_push(PUMP *pump, int by);

#define PUMP_FIRST PUMP_START
#define PUMP_SECOND (PUMP_START + 1)
#define PUMP_LABEL PUMP_UNIT
#define PUMP_WORD pump_word
#define PUMP_kick(pump) pump_kick(pump)
#define PUMP_is_full(pump) ((pump)->level > PUMP_START * 2)
#define PUMP_PLAIN 9
#define PUMP_NAME "pump"

struct pump_state {
#define PUMP_STATE_FIRST PUMP_START
#define PUMP_STATE_LAST 12
  int last;
#if defined(_WIN32)
#define PUMP_STATE_COUNT 2
#else
#define PUMP_STATE_COUNT 3
#endif
};
#endif
