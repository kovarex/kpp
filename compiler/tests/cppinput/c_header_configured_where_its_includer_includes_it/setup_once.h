/* A header whose #if lines test the macros of the one that includes it (includer-headers.txt: `setup_once.h
   setup.h`), which defines them first and then includes it, its one includer: configured with the macros setup.h
   has where it includes it. Configured with what setup.h leaves defined, as a provider that it does not include
   gives a header, it would need its own macros (ONCE_DONE) to be defined already; configured with none, it took
   the branches C takes without the configuration: curl's `Error Missing_definition_of_macro_swrite`. */
#ifndef SETUP_ONCE_H
#define SETUP_ONCE_H
#ifdef HAVE_SEND
int send_it(int size);
#define swrite(size) send_it(size)
#else
  Error Missing_definition_of_macro_swrite
#endif
#if defined(USE_CHUNKS) && SEND_SIZE > 2
#define CHUNK 5
#else
#define CHUNK 1
#endif
#define ONCE_DONE 1
#endif
