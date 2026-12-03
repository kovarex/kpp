/* A definition of each file's own that an includer leaves out (vorbisfile.h's static callbacks, which vorbisfile.c
   leaves out with OV_EXCLUDE_STATIC_CALLBACKS): top-level declarations, which the converted program has for every
   file, as kpp has every top-level name. */
#ifndef NO_DEFAULT_CALLBACK
static int default_callback(void)
{
  return 7;
}
#endif

/* Declarations an includer asks for (opus_custom.h's, of the static functions only celt_encoder.c reads): kpp's
   names, visible in any order, do without them. */
#ifdef WANT_PROTOTYPES
static int prototype_value(void);
#endif
