/* The drivers' functions given to the core's pointers to functions, where the core's struct is one each driver
   completes, and the core names it through a typedef: OpenSSL's record layer methods, tls_common.c's `const
   OSSL_RECORD_METHOD ossl_tls_record_method = { tls_new_record_layer, tls_free, ... }` and quic_tls.c's own, each with
   its struct ossl_record_layer_st, which recordmethod.h's `typedef struct ossl_record_layer_st OSSL_RECORD_LAYER;` names
   for them all. The conversion names each driver's struct after its directory (methods_layer_st, quic_layer_st), where
   C's translation unit has one; the core's typedef, which the drivers' code names, stayed the core's struct, whose
   members the drivers' do not have (until 2026-12-08: "layer_st is only declared (no definition in the program): it has
   no member 'a'"). In a driver's files the typedef is the driver's struct, and a driver's function, of the driver's
   struct, is cast to the core's pointer: `(decltype(((method_st*)nullptr)->release))tls_release`. */
#include "core/record.h"

extern const METHOD tls_method, quic_method;

int main(void)
{
  return run_method(&tls_method, 4) == 6 && run_method(&quic_method, 7) == 9 ? 0 : 1;
}
