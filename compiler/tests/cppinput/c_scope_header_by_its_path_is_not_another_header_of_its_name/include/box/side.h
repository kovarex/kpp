/* A scoped library's interface header that interface.txt names by its path, include/box/side.h: its macros are names of
   the library's scope. The library's own include/internal/side.h, of the same name, is not the interface. (OpenSSL's
   include/openssl/evp.h and include/crypto/evp.h) */
#ifndef BOX_SIDE_H
#define BOX_SIDE_H

#define BOX_MAX_SIDE 64
#define BOX_NAME "box"
#define BOX_AREA(side) ((side) * (side))

int box_area(int side);

#endif
