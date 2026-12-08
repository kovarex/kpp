/* Addresses given between the core and its drivers, where the core's struct is one each driver completes: OpenSSL's
   tests define their own of the library's structs, bio_core_test.c its `struct ossl_core_bio_st` beside
   crypto/bio/ossl_core_bio.c's, property_test.c its `struct ossl_provider_st`, and tls13encryptiontest.c reads the record
   layer methods' recmethod_local.h; they give the library the addresses of their own structs and pointers:
   `BIO_new_from_core_bio(NULL, &corebio)` of an `OSSL_CORE_BIO corebio`, `ossl_method_store_fetch(..., &nullprov, ...)`
   of a `const OSSL_PROVIDER *nullprov`, `new_record_layer(..., &wrl)` of an `OSSL_RECORD_LAYER *wrl`. The conversion
   names each driver's struct after its directory (lib_handle_st, test_handle_st), where C's translation unit has one,
   and casts a driver's pointer given to the core's; an address, `&mine`, `&back`, got no cast (until 2026-12-08:
   "a pointer (test_handle_st*) does not convert to handle_st* without a cast"), and neither did a pointer to a pointer,
   a driver's `HANDLE **` given to the core's, through a function or a pointer to one. */
int test_run(void);

int main(void)
{
  return test_run();
}
