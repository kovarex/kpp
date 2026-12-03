/* For interop/c_macro_struct_size.kpp: object-like macros whose bodies take the size of a struct or a union by its tag,
   as Linux's ioctl numbers do (linux/hidraw.h's `#define HIDIOCGRDESC _IOR('H', 0x02, struct hidraw_report_descriptor)`,
   whose _IOR writes `sizeof(struct hidraw_report_descriptor)`), or of an array type (linux/joystick.h's `#define
   JSIOCGAXMAP _IOR('j', 0x32, __u8[ABS_CNT])`), and one of a struct that the header only declares. */
typedef unsigned short cs_u16;
struct cs_pair
{
  int first;
  int second;
};
union cs_word
{
  double value;
  unsigned char bytes[8];
};
struct cs_opaque;
#define CS_IOC(dir, type, nr, size) (((dir) << 30) | ((type) << 8) | (nr) | ((size) << 16))
#define CS_PAIR_SIZE sizeof(struct cs_pair)
#define CS_WORD_SIZE (sizeof (union cs_word))
#define CS_REQUEST CS_IOC(2U, 'H', 0x02, sizeof(struct cs_pair))
#define CS_FIRST 0x100
#define CS_LAST 0x2ff
#define CS_MAP CS_IOC(2U, 'j', 0x34, sizeof(cs_u16[CS_LAST - CS_FIRST + 1]))
#define CS_OPAQUE_SIZE sizeof(struct cs_opaque)
