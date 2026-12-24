/* A scoped library's interface (interface.txt), most of whose functions macros define in the library's files, after the
   tables they give out: OpenSSL's BLOCK_CIPHER_generic_pack(NID_aes, 128, 0) defines EVP_aes_128_cbc so. C code that
   includes the interface calls them by their C names, as it calls the functions written out there. */
#ifndef SHAPES_H
#define SHAPES_H

typedef struct
{
  int sides;
  int (*perimeter)(int side);
} SHAPE;

typedef struct
{
  int unit;
} ruler;

const SHAPE *shape_triangle(void);
const SHAPE *shape_square(void);
int (*shape_perimeter(const SHAPE *shape))(int side);
int shape_measured(const SHAPE *shape, int side, const ruler *by);
int shapes_count(void);
int shapes_sides(void);

#endif
