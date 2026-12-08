#include <string.h>

/* The build's LIBDIR, defines.txt's string, next to string literals, as OpenSSL's cversion.c has `"OPENSSLDIR: \""
   OPENSSLDIR "\""` and x509_def.c `OPENSSLDIR "/certs"`: written out at its uses, as a header's string macro is. */
static const char *version_dir(void)
{
    return "LIBDIR: \"" LIBDIR "\"";
}

static const char *certs_dir(void)
{
    return LIBDIR "/certs";
}

const char *own_dir(void);

int main(void)
{
    if (strcmp(version_dir(), "LIBDIR: \"/etc/lib\"") != 0 || strcmp(certs_dir(), "/etc/lib/certs") != 0)
        return 1;
    return strcmp(own_dir(), "/own/x") == 0 ? 0 : 2;
}
