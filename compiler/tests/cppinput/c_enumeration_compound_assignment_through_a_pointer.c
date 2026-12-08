/* A compound assignment to the enumeration a pointer points to, `*p *= v` (C reads it `*p = *p * v`, the int converted
   back to the enumeration as on assignment): OpenSSL's tls13groupselection_test.c notes the server's response in its
   message callback's `enum SERVER_RESPONSE *server_response`, `*server_response *= HRR;`. kpp, as C++, refuses the
   int ("a value of type int32 does not convert to the enumeration SERVER_RESPONSE without a cast"): it is written as C
   reads it, `*server_response = (SERVER_RESPONSE)(*server_response * HRR)`, as a name's and a member's are (a
   pointer's member's too, `*p->member`). An anonymous enumeration's stays an error of kpp's: decltype(*p) is a
   reference. */
typedef enum SERVER_RESPONSE {
    HRR = 0,
    INIT = 1,
    SH = 2
} SERVER_RESPONSE;

struct exchange {
    enum SERVER_RESPONSE *response;
};

static void note(void *arg, int retried)
{
    enum SERVER_RESPONSE *server_response = (enum SERVER_RESPONSE *)arg;
    if (retried)
        *server_response *= HRR;
    else
        *server_response *= SH;
}

static void flags(struct exchange *e)
{
    *e->response |= SH;
}

int main(void)
{
    enum SERVER_RESPONSE first = INIT, second = INIT, third = INIT;
    struct exchange e = {&third};
    note(&first, 0);
    note(&second, 1);
    flags(&e);
    return first == SH && second == HRR && (int)third == 3 ? 0 : 1;
}
