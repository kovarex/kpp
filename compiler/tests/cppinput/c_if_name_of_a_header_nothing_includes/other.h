/* A header that no file of the library includes, which its C build never reads: its #if names are no question of the
   conversion's, as those of a file that only another platform's build compiles are not (minizip's iowin32.c off
   Windows). The converter reported them all the same, as errors that did not fail the conversion: a check of the #if
   names, left from before the one that skips the files the build does not reach, ran first. tools/ports/convert.py
   stops at such a report (kpp-minizip's Linux conversion, at iowin32.c's INVALID_HANDLE_VALUE). */
#if PLATFORM_FEATURE
int platform_feature(void);
#endif
