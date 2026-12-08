#ifndef HANDLE_H
#define HANDLE_H

/* (the core's struct, which the core keeps and gives back without reading it, as core.h's `typedef struct
   ossl_core_bio_st OSSL_CORE_BIO;` and BIO_new_from_core_bio, property.h's OSSL_PROVIDER and
   ossl_method_store_fetch, recordmethod.h's OSSL_RECORD_METHOD and its new_record_layer) */
typedef struct handle_st HANDLE;
typedef struct handles_st
{
  int (*take)(HANDLE **out);
} HANDLES;

HANDLE *handle_keep(HANDLE *handle);
int handle_take(HANDLE **out);
int handle_peek(const HANDLE **out);
extern const HANDLES core_handles;

#endif
