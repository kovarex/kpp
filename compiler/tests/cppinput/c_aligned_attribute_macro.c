/* Macros of attributes that lay a struct or a variable out, written at their uses as kpp reads them as C does (an
   empty macro's dropped them, as it drops one of attributes that say nothing of a layout, UNUSED here): GCC's aligned
   attribute on a struct, and on a variable through a macro of storage words and it (TABLE, its words and attributes
   through the macros it names); GCC's packed attribute through a macro after a struct's keyword, which makes the
   struct [[packed]] as after its closing brace (c_packed_attribute_macro), and after a struct with a member aligned
   by its own attribute, which [[packed]] would not keep: the attribute, written. */
#define ALIGN16 __attribute__ ((__aligned__ (16)))
#define TABLE static ALIGN16
#define PACKED __attribute__((__packed__))
#define UNUSED __attribute__((unused))

struct ALIGN16 block {
  float x;
};

struct PACKED message {
  unsigned char kind;
  unsigned int length;
};

struct framed {
  unsigned char tag;
  unsigned int value __attribute__((aligned(2)));
  unsigned char end;
} PACKED;

TABLE const unsigned char table[17] = { 1, 2, 3 };

int main(void)
{
  struct block blocks[2];
  struct message messages[2];
  struct framed f;
  UNUSED int result = 0;
  if (sizeof(struct block) != 16 || (char*)&blocks[1] - (char*)&blocks[0] != 16)
    return 1;
  if (sizeof(struct message) != 5 || (char*)&messages[1].length - (char*)&messages[0] != 6)
    return 2;
  if (sizeof(struct framed) != 8 || (char*)&f.value - (char*)&f != 2 || (char*)&f.end - (char*)&f != 6)
    return 3;
  if (((unsigned long long)table & 15) != 0 || table[2] != 3)
    return 4;
  messages[1].length = 0x01020304;
  f.value = 0x05060708;
  if (messages[1].length != 0x01020304 || f.value != 0x05060708)
    return 5;
  return result;
}
