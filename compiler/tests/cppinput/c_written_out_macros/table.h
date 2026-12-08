/* A table that one use opens and another closes, as OpenSSL's ASN1_SEQUENCE and ASN1_SEQUENCE_END, and one that an
   object-like macro closes, as digestcommon.h's PROV_DISPATCH_FUNC_DIGEST_CONSTRUCT_END: written out at each use, the
   parse reads the braces. */
#ifndef TABLE_H
#define TABLE_H

struct entry
{
    int key;
    int value;
};

#define TABLE(name) static const struct entry name##_entries[] = {
#define TABLE_END(name) { 0, 0 } }; \
    static const struct entry *name##_table(void) { return name##_entries; }
#define TABLE_CLOSE { 0, 0 } };

#endif
