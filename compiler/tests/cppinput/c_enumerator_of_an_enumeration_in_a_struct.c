/* The enumerators of an enumeration defined in a struct, used outside it: C declares them in the scope around the struct,
   the file's, kpp in the struct's, so such a use is written qualified by the struct's name (a typedef's for an unnamed
   struct). curl's urldata.h has `enum { TRNSPRT_TCP = 3, ... } transport;` in struct connectdata, its ftplistparser.c
   `typedef struct { enum { PL_UNIX_TOTALSIZE_INIT = 0, ... } total_dirsize; ... } pl_unix_substate;`. Uses in the
   struct, a local of the name and a member after `.` or `->` stay as they are. */
struct connection
{
  int socket;
  enum
  {
    TRANSPORT_TCP = 3,
    TRANSPORT_UDP = 4
  } transport;
  int buffer[TRANSPORT_UDP];
};

typedef struct
{
  enum
  {
    STATE_INIT = 0,
    STATE_DONE
  } state;
  int count;
} parser;

struct limits
{
  int STATE_INIT;
};

static int describe(const struct connection *c)
{
  switch (c->transport)
  {
  case TRANSPORT_TCP:
    return 1;
  case TRANSPORT_UDP:
    return 2;
  }
  return 0;
}

static int initial(void)
{
  int TRANSPORT_TCP = 7;
  return TRANSPORT_TCP;
}

int main(void)
{
  struct connection c;
  struct limits l;
  parser p;
  c.socket = 0;
  c.transport = TRANSPORT_UDP;
  p.state = STATE_INIT;
  p.count = (int)(sizeof(c.buffer) / sizeof(c.buffer[0]));
  l.STATE_INIT = 5;
  if (describe(&c) != 2 || p.count != TRANSPORT_UDP)
    return 1;
  p.state = STATE_DONE;
  if (p.state != STATE_DONE || l.STATE_INIT != 5)
    return 2;
  if (initial() != 7 || TRANSPORT_TCP != 3)
    return 3;
  return 0;
}
