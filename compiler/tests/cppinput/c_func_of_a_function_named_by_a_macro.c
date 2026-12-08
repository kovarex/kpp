/* A function whose definition names it by an object-like macro is the function the macro's expansion names, and its
   __func__ is that name, as C's preprocessor makes it: OpenSSL's test provider, p_test.c, `#define OSSL_provider_init
   PROVIDER_INIT_FUNCTION_NAME`, which its build gives -DPROVIDER_INIT_FUNCTION_NAME=p_test_init, records its errors as
   p_test_init's (`ctx->thisfunc = strdup(OPENSSL_FUNC)`), which were OSSL_provider_init's. A function of a name of its
   own has that name. */
#include <string.h>

#define INIT_FUNCTION_NAME thing_init
#define provider_init INIT_FUNCTION_NAME

const char *provider_init(int argument)
{
    return argument ? __func__ : "";
}

static const char *helper(void)
{
    return __func__;
}

int main(void)
{
    return strcmp(thing_init(1), "thing_init") == 0 && strcmp(helper(), "helper") == 0 ? 0 : 1;
}
