/* What C converts where kpp asks for a cast, of a system header's types, which the converter knows by the `declare`
   lines of system-macros-PLATFORM.txt (system-macros.py writes the typedefs and enumerations the library's code names,
   and those its functions' declarations and they themselves name, as kpp's C import reads the headers): an integer
   given to a system header's enumeration (SDL3's `snd_pcm_format_t alsa_format = 0;` of ALSA's, its `getrlimit(nLimit,
   &rlimit)` of an int nLimit, whose parameter is glibc's __rlimit_resource_t, an enumeration with _GNU_SOURCE, also
   through a pointer to the function, as SDL loads PulseAudio's), the enumeration's enumerators combined with `|`
   (PulseAudio's PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE, an int), and a system header's integer type
   given to the library's enumeration (xsettings-client.c's `setting->type = type;` of X11's CARD8, an unsigned char).
   Each was a kpp error (6 in SDL3): kpp, as C++, converts none of them without a cast. An enumeration's own enumerator
   gets none. */
#include <stdio.h>
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/types.h>
#endif

enum layer
{
  LAYER_GROUND,
  LAYER_AIR
};

struct unit
{
  enum layer layer;
};

#if defined(__linux__)
static int (*limit_of)(__rlimit_resource_t, struct rlimit *) = getrlimit;
#endif

int main(void)
{
  struct unit unit = {LAYER_GROUND};
#if defined(__linux__)
  {
    struct rlimit limit;
    int resource = RLIMIT_NOFILE;
    __rlimit_resource_t kind = 0;
    __rlimit_resource_t same = RLIMIT_CPU;
    u_char level = 1;
    if (getrlimit(resource, &limit) != 0 || limit_of(resource, &limit) != 0 || kind != RLIMIT_CPU || same != kind)
      return 2;
    kind = RLIMIT_CPU | RLIMIT_FSIZE;
    unit.layer = level;
    if (kind != RLIMIT_FSIZE || unit.layer != LAYER_AIR)
      return 3;
  }
#else
  unit.layer = LAYER_AIR;
#endif
  printf("%d\n", (int)unit.layer);
  return unit.layer == LAYER_AIR ? 0 : 1;
}
