/* Two .c files' statics of one name that a header the files include names only as a struct's member and a parameter:
   each file's own, private. curl.h's curl_version_info_data has `const char * const *protocols;`, version.c a static
   table of protocol names and url.c one of protocol handlers, both `protocols`, which the conversion took for statics
   the header names (as vorbisenc.c's _map_nominal, which its residue_44.h's tables point to) and made the program's:
   one name twice. */
#ifndef INFO_H
#define INFO_H
struct info
{
  const char *const *names;
  int count;
};
int count_names(const struct info *names);
const struct info *version_info(void);
int handler_count(void);
#endif
