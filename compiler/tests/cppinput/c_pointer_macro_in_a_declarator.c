/* A function-like macro whose body is a pointer's `*` and its parameter, used in a declarator (curl's curl_ntlm_core.c:
   `#define DESKEYARG(x) *x` in `static void setup_des_key(const unsigned char *key_56, DES_key_schedule DESKEYARG(ks))`,
   OpenSSL's key schedule passed by pointer): read as the declarator it makes, `DES_key_schedule *ks`, where the parse
   read a parameter named DESKEYARG and then did not parse. Its uses in expressions stay calls, as before. */
#define KEYARG(x) *x
#define KEY(x) &x

typedef struct
{
  int rounds[4];
} schedule;

static void set_key(int seed, schedule KEYARG(ks))
{
  int i;
  for (i = 0; i < 4; i++)
    ks->rounds[i] = seed + i;
}

static int sum(const schedule KEYARG(ks))
{
  return ks->rounds[0] + ks->rounds[1] + ks->rounds[2] + ks->rounds[3];
}

int main(void)
{
  schedule ks;
  schedule KEYARG(pointer) = KEY(ks);
  set_key(10, KEY(ks));
  if (sum(KEY(ks)) != 46 || pointer->rounds[3] != 13)
    return 1;
  return 0;
}
