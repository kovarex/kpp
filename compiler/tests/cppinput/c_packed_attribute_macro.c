/* A macro of GCC's packed attribute after a struct: curl 7.71.1's smb.h packs its messages with `} PACK;`, PACK being
   `__attribute__((packed))` for GCC and nothing for MSVC, which packs them with #pragma pack(1) instead. The conversion
   dropped such a macro, as it drops one of attributes that say nothing of a layout (UNUSED here), so on Linux
   smb_header had C's padding, 40 bytes where the messages curl sends and reads have 36. The struct is [[packed]] on
   both platforms, as #pragma pack(1) makes it (c_aligned_attribute_macro: where it is not, the attribute is written
   at the macro's use), so that their texts are one. */
#if defined(_MSC_VER)
#  define PACK
#  pragma pack(push)
#  pragma pack(1)
#elif defined(__GNUC__)
#  define PACK __attribute__((packed))
#else
#  define PACK
#endif
#define UNUSED __attribute__((unused))

struct smb_header {
  unsigned char nbt_type;
  unsigned char nbt_flags;
  unsigned short nbt_length;
  unsigned char magic[4];
  unsigned char command;
  unsigned int status;
  unsigned char flags;
  unsigned short flags2;
  unsigned short pid_high;
  unsigned char signature[8];
  unsigned short pad;
  unsigned short tid;
  unsigned short pid;
  unsigned short uid;
  unsigned short mid;
} PACK;

struct smb_close {
  unsigned char word_count;
  unsigned short fid;
  unsigned int last_mtime;
  unsigned short byte_count;
} PACK;

#if defined(_MSC_VER)
#  pragma pack(pop)
#endif

int main(void)
{
  struct smb_header h;
  struct smb_close c[2];
  UNUSED int result = 0;
  if (sizeof(struct smb_header) != 36 || sizeof(struct smb_close) != 9 || sizeof c != 18)
    return 1;
  if ((char*)&h.status - (char*)&h != 9 || (char*)&h.mid - (char*)&h != 34)
    return 2;
  if ((char*)&c[1].last_mtime - (char*)&c[0] != 12)
    return 3;
  c[1].last_mtime = 0x01020304;
  if (c[1].last_mtime != 0x01020304)
    return 4;
  return result;
}
