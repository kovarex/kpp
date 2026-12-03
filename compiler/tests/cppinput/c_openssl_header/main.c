/* An OpenSSL header, which curl's TLS code (vtls/openssl.c) and its hashes (md5.c, sha256.c, curl_ntlm_core.c)
   include where curl_config.h has USE_OPENSSL (Linux and FreeBSD, the sysroot's OpenSSL): imported by its path, as a C
   library's header is (zlib's, curl's own). The conversion removed it, which imported nothing: OpenSSL's names were not
   declared. */
#ifdef _WIN32
static long version(void)
{
  return 1;
}
#else
#include <openssl/opensslv.h>

static long version(void)
{
  return OPENSSL_VERSION_NUMBER >= 0x10100000L ? 1 : 0;
}
#endif

int main(void)
{
  return version() == 1 ? 0 : 1;
}
