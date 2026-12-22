/* One of the two headers named side.h, which the line side.h of interface.txt does not tell apart. */
#ifndef BOX_SIDE_H
#define BOX_SIDE_H

#define BOX_MAX_SIDE 64
#define BOX_NAME "box"
#define BOX_AREA(side) ((side) * (side))

int box_area(int side);

#endif
