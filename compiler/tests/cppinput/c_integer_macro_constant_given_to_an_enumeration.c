/* A macro constant of an integer given to an enumeration, which C converts and kpp takes with a cast: OpenSSL's evp.h
   `#define EVP_RAND_STATE_ERROR 2`, which drbg.c gives its `enum drbg_status_e state`. The conversion writes the
   macro's text at its use, and took it for no integer, so it wrote no cast (until 2026-12-08: "a value of type int32
   does not convert to the enumeration status_e without a cast"). */
#define STATE_ERROR 2
#define STATE_READY (1)

enum status_e
{
  STATUS_UNINITIALISED,
  STATUS_READY,
  STATUS_ERROR
};

struct drbg
{
  enum status_e state;
};

int main(void)
{
  struct drbg d;
  d.state = STATE_READY;
  int ready = d.state == STATUS_READY;
  d.state = STATE_ERROR;
  return ready && d.state == STATUS_ERROR ? 0 : 1;
}
