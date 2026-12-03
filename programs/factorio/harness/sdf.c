/* sdf's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C
   library (sdf.h's implementation as kpp-native's header_only.c compiled it: c-libraries\sdf\implementation.c)
   and once converted with it, it must print the same bytes. The game builds a sprite's signed distance field
   (AtlasBuilder, generate_sdf) with sdfBuildDistanceFieldNoAlloc: the sprite's alpha, scaled, in a margin of 8
   empty pixels, at radius 8. The harness draws its own images with integers alone, each pixel's coverage
   counted on a grid of 8 by 8 subsamples: discs, rings, boxes, edges at an angle, triangles, strokes like a
   letter's, hairlines thinner than a pixel and a sprite in the game's margin; and single full pixels, lines
   and checkers of full pixels beside empty ones (the generator's special case), noise, full or empty noise, a
   ramp, solid images and a tile whose gradient nearly cancels. Each is drawn at sizes from 1 by 1 to 130 by 97
   (and a few to 256 by 256), and given to:
   - sdfBuildDistanceFieldNoAlloc at radius 8, as the game calls it, and at other radii, with rows longer than
     the image in the input, the output or both;
   - sdfBuildDistanceField, which allocates, also in place (the input is the output);
   - sdfCoverageToDistanceField.
   For each call it prints a hash of the output with the bytes around it (none may change) and, for
   sdfBuildDistanceFieldNoAlloc, of its scratch memory too (each pixel's squared distance and nearest point,
   as their float bits: what the output rounds away), and a small image's output in full.
   On Linux (clang 19) it runs every line of sdf.h and every branch but two: `gy < 0.000f`, after gy's fabsf,
   and malloc's failure.

     sdf [LISTFILE] > output.txt (harness.cmd sdf builds and compares both; the list file is not read) */
#include <sdf/sdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

#define FNV_START 0xCBF29CE484222325ull

/* FNV-1a over bytes, continued from hash. */
static unsigned long long hashBytes(unsigned long long hash, const unsigned char* bytes, long length)
{
  long i;
  for (i = 0; i < length; ++i)
  {
    hash ^= bytes[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

/* ---- Images ---- */

/* Subsamples per pixel each way, and a shape's units per pixel: subsample centres fall on odd units. */
#define SUB 8
#define UNIT (2 * SUB)

/* A shape, in units: 0 a disc (centre p0 p1, radius p2), 1 a ring (centre p0 p1, radii p2 to p3), 2 a box
   (p0 <= x < p2, p1 <= y < p3), 3 a half-plane (p0 x + p1 y <= p2), 4 a stroke (the points within p4 of the
   segment from p0 p1 to p2 p3), 5 a triangle (three half-planes: p0 x + p1 y <= p2, p3 x + p4 y <= p5,
   p6 x + p7 y <= p8). */
typedef struct
{
  int kind;
  long long p[9];
} Shape;

static int inside(const Shape* shape, long long x, long long y)
{
  const long long* p = shape->p;
  long long dx, dy, lengthSquared, along, distanceSquared;
  switch (shape->kind)
  {
    case 0:
      return (x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]) <= p[2] * p[2];
    case 1:
      distanceSquared = (x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]);
      return distanceSquared >= p[2] * p[2] && distanceSquared <= p[3] * p[3];
    case 2:
      return x >= p[0] && x < p[2] && y >= p[1] && y < p[3];
    case 3:
      return p[0] * x + p[1] * y <= p[2];
    case 4:
      dx = p[2] - p[0];
      dy = p[3] - p[1];
      lengthSquared = dx * dx + dy * dy;
      along = (x - p[0]) * dx + (y - p[1]) * dy;
      if (lengthSquared == 0 || along <= 0)
        return (x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]) <= p[4] * p[4];
      if (along >= lengthSquared)
        return (x - p[2]) * (x - p[2]) + (y - p[3]) * (y - p[3]) <= p[4] * p[4];
      /* the squared distance to the line, times lengthSquared */
      distanceSquared = ((x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1])) * lengthSquared - along * along;
      return distanceSquared <= p[4] * p[4] * lengthSquared;
    case 5:
      return p[0] * x + p[1] * y <= p[2] && p[3] * x + p[4] * y <= p[5] && p[6] * x + p[7] * y <= p[8];
  }
  return 0;
}

/* Draws the union of the shapes: each pixel the share of its subsamples inside one, 0 to 255. */
static void cover(unsigned char* image, int width, int height, int stride, const Shape* shapes, int count)
{
  int x, y, sx, sy, i;
  for (y = 0; y < height; ++y)
    for (x = 0; x < width; ++x)
    {
      int hits = 0;
      for (sy = 0; sy < SUB; ++sy)
        for (sx = 0; sx < SUB; ++sx)
        {
          long long ux = (long long)x * UNIT + 2 * sx + 1, uy = (long long)y * UNIT + 2 * sy + 1;
          for (i = 0; i < count; ++i)
            if (inside(&shapes[i], ux, uy))
            {
              ++hits;
              break;
            }
        }
      image[x + y * stride] = (unsigned char)((hits * 255 + SUB * SUB / 2) / (SUB * SUB));
    }
}

static Shape disc(long long x, long long y, long long radius)
{
  Shape shape;
  memset(&shape, 0, sizeof(shape));
  shape.kind = 0;
  shape.p[0] = x;
  shape.p[1] = y;
  shape.p[2] = radius;
  return shape;
}

static Shape stroke(long long x0, long long y0, long long x1, long long y1, long long radius)
{
  Shape shape;
  memset(&shape, 0, sizeof(shape));
  shape.kind = 4;
  shape.p[0] = x0;
  shape.p[1] = y0;
  shape.p[2] = x1;
  shape.p[3] = y1;
  shape.p[4] = radius;
  return shape;
}

/* The pictures, each drawn at any size. */
static const char* const pictureNames[] = {"disc", "ring", "box", "edge", "triangle", "letter", "hairline", "sprite",
                                           "dots", "lines", "checker", "noise", "speckle", "ramp", "empty", "full",
                                           "grey", "cancel"};
#define PICTURES ((int)(sizeof(pictureNames) / sizeof(pictureNames[0])))

/* A tile whose gradient nearly cancels at its centre: each way, -99 against 70 times the generator's sqrt(2),
   about -0.005, long enough to be one and too short to normalize. */
static const unsigned char cancelTile[3][3] = {{150, 100, 100}, {100, 128, 170}, {100, 170, 51}};

/* Draws picture number `picture` into image (width by height, rows of stride bytes). */
static void draw(int picture, unsigned char* image, int width, int height, int stride)
{
  /* the picture's frame in units, a third of a pixel off the grid so that no edge is straight on it */
  long long w = (long long)width * UNIT, h = (long long)height * UNIT, small = w < h ? w : h;
  long long cx = w / 2 + UNIT / 3, cy = h / 2 + UNIT / 3;
  Shape shapes[6];
  int x, y;
  memset(shapes, 0, sizeof(shapes));
  for (y = 0; y < height; ++y)
    memset(image + y * stride, 0, (size_t)width);
  switch (picture)
  {
    case 0:
      shapes[0] = disc(cx, cy, small * 3 / 8);
      cover(image, width, height, stride, shapes, 1);
      return;
    case 1:
      shapes[0].kind = 1;
      shapes[0].p[0] = cx;
      shapes[0].p[1] = cy;
      shapes[0].p[2] = small / 4;
      shapes[0].p[3] = small * 3 / 8 + UNIT / 5;
      cover(image, width, height, stride, shapes, 1);
      return;
    case 2:
      shapes[0].kind = 2;
      shapes[0].p[0] = w / 4 + UNIT / 3;
      shapes[0].p[1] = h / 4 + UNIT * 2 / 3;
      shapes[0].p[2] = w * 3 / 4 + UNIT / 5;
      shapes[0].p[3] = h * 3 / 4 + UNIT / 7;
      cover(image, width, height, stride, shapes, 1);
      return;
    case 3:
      /* 3x + 5y <= through the centre */
      shapes[0].kind = 3;
      shapes[0].p[0] = 3;
      shapes[0].p[1] = 5;
      shapes[0].p[2] = 3 * cx + 5 * cy;
      cover(image, width, height, stride, shapes, 1);
      return;
    case 4:
      /* below the line from top left to bottom right, right of a steep one, above a shallow one */
      shapes[0].kind = 5;
      shapes[0].p[0] = h;
      shapes[0].p[1] = -w;
      shapes[0].p[2] = 0;
      shapes[0].p[3] = -7;
      shapes[0].p[4] = 2;
      shapes[0].p[5] = -7 * (w / 8);
      shapes[0].p[6] = -1;
      shapes[0].p[7] = -4;
      shapes[0].p[8] = -(w / 2) - 4 * (h / 6);
      cover(image, width, height, stride, shapes, 1);
      return;
    case 5:
      /* a K: a stem, two arms and a dot, strokes a pixel wide */
      shapes[0] = stroke(w / 4, h / 6, w / 4, h * 5 / 6, UNIT / 2);
      shapes[1] = stroke(w / 4, h / 2, w * 3 / 4 + UNIT / 3, h / 6, UNIT / 2);
      shapes[2] = stroke(w * 3 / 8, h * 2 / 5, w * 3 / 4, h * 5 / 6 + UNIT / 4, UNIT / 2);
      shapes[3] = disc(w * 7 / 8, h * 5 / 6, UNIT * 3 / 4);
      cover(image, width, height, stride, shapes, 4);
      return;
    case 6:
      /* strokes a quarter and a third of a pixel wide */
      shapes[0] = stroke(UNIT / 2, h / 3, w - UNIT, h * 2 / 3 + UNIT / 3, UNIT / 8);
      shapes[1] = stroke(w / 3, UNIT, w * 2 / 3, h - UNIT, UNIT / 6);
      cover(image, width, height, stride, shapes, 2);
      return;
    case 7:
      /* the game's: a sprite (a wheel on a box) within a margin of 8 empty pixels, where it fits */
      if (width > 16 && height > 16)
      {
        long long left = 8 * UNIT, top = 8 * UNIT, right = w - 8 * UNIT, bottom = h - 8 * UNIT;
        long long inner = right - left < bottom - top ? right - left : bottom - top;
        shapes[0].kind = 2;
        shapes[0].p[0] = left + UNIT / 3;
        shapes[0].p[1] = top + (bottom - top) / 2;
        shapes[0].p[2] = right - UNIT / 3;
        shapes[0].p[3] = bottom - UNIT / 2;
        shapes[1] = disc((left + right) / 2, top + inner / 2, inner / 2 - UNIT / 3);
        shapes[2] = stroke(left + UNIT, bottom - UNIT, right - UNIT, top + UNIT, UNIT);
        cover(image, width, height, stride, shapes, 3);
        for (y = 0; y < height; ++y)
          for (x = 0; x < width; ++x)
            if (x < 8 || y < 8 || x >= width - 8 || y >= height - 8)
              image[x + y * stride] = 0;
      }
      return;
    case 8:
      /* a full pixel here and there in empty ones, and one beside a half one */
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          if ((x * 7 + y * 3) % 11 == 0)
            image[x + y * stride] = 255;
      if (width > 3 && height > 3)
        image[2 + 2 * stride] = 128;
      return;
    case 9:
      /* full lines a pixel wide, across and down */
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          if (y == height / 2 || x == width / 3)
            image[x + y * stride] = 255;
      return;
    case 10:
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          image[x + y * stride] = (unsigned char)((x + y) % 2 ? 255 : 0);
      return;
    case 11:
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          image[x + y * stride] = (unsigned char)nextRandom();
      return;
    case 12:
      /* empty and full, and now and then something between */
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
        {
          unsigned int r = nextRandom() % 16;
          image[x + y * stride] = (unsigned char)(r < 7 ? 0 : r < 14 ? 255 : r * 13);
        }
      return;
    case 13:
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          image[x + y * stride] = (unsigned char)(width > 1 ? x * 255 / (width - 1) : 128);
      return;
    case 14:
      return;
    case 15:
      for (y = 0; y < height; ++y)
        memset(image + y * stride, 255, (size_t)width);
      return;
    case 16:
      for (y = 0; y < height; ++y)
        memset(image + y * stride, 128, (size_t)width);
      return;
    case 17:
      for (y = 0; y < height; ++y)
        for (x = 0; x < width; ++x)
          image[x + y * stride] = cancelTile[y % 3][x % 3];
      return;
  }
}

/* ---- The calls ---- */

/* Bytes around an image (below its last row) and its rows' padding: a call must leave them as they are. */
#define GUARD 64
#define FILL 0xA5

/* The output, its padding and the bytes after it, as a hash; and a small one's pixels. */
static void printOutput(const char* what, const unsigned char* out, int width, int height, int outstride)
{
  long size = (long)outstride * (height > 0 ? height - 1 : 0) + width + GUARD;
  int x, y;
  printf("  %s %016llx", what, hashBytes(FNV_START, out, size));
  if (width * height <= 64)
  {
    printf(":");
    for (y = 0; y < height; ++y)
    {
      printf(" ");
      for (x = 0; x < width; ++x)
        printf("%02x", out[x + y * outstride]);
    }
  }
  printf("\n");
}

static unsigned char* filled(long size)
{
  unsigned char* bytes = (unsigned char*)malloc((size_t)size);
  if (!bytes)
  {
    printf("out of memory\n");
    exit(1);
  }
  memset(bytes, FILL, (size_t)size);
  return bytes;
}

/* The radii (the game's 8 first), and those each image is built at. */
static const float radii[] = {8.0f, 1.0f, 2.5f, 0.5f, 4.0f, 16.0f, 3.25f, 64.0f};
#define RADII ((int)(sizeof(radii) / sizeof(radii[0])))

/* Runs the three functions on one picture at one size. */
static void run(int picture, int width, int height, int radiusCount)
{
  int strides[2], outstrides[2], s, r;
  strides[0] = width;
  strides[1] = width + 3 + width % 5;
  outstrides[0] = width;
  outstrides[1] = width + 5;
  printf("%s %dx%d\n", pictureNames[picture], width, height);
  for (s = 0; s < 3; ++s)
  {
    /* rows of the input and output the width of the image, the input's longer, the output's longer */
    int stride = strides[s == 1], outstride = outstrides[s == 2];
    long inSize = (long)stride * (height - 1) + width + GUARD, outSize = (long)outstride * (height - 1) + width + GUARD;
    long tempSize = (long)width * height * (long)sizeof(float) * 3;
    unsigned char* image = filled(inSize);
    unsigned long long saved = state;
    draw(picture, image, width, height, stride);
    printf(" stride %d outstride %d input %016llx\n", stride, outstride, hashBytes(FNV_START, image, inSize));
    for (r = 0; r < (s == 0 ? radiusCount : 1); ++r)
    {
      unsigned char* out = filled(outSize);
      unsigned char* temp = filled(tempSize + GUARD);
      char what[64];
      sdfBuildDistanceFieldNoAlloc(out, outstride, radii[r], image, width, height, stride, temp);
      sprintf(what, "noalloc r%d", r);
      printOutput(what, out, width, height, outstride);
      printf("  temp %016llx\n", hashBytes(FNV_START, temp, tempSize + GUARD));
      free(temp);
      free(out);
    }
    {
      unsigned char* out = filled(outSize);
      int result = sdfBuildDistanceField(out, outstride, radii[s], image, width, height, stride);
      char what[64];
      sprintf(what, "alloc r%d returned %d", s, result);
      printOutput(what, out, width, height, outstride);
      free(out);
    }
    {
      unsigned char* out = filled(outSize);
      sdfCoverageToDistanceField(out, outstride, image, width, height, stride);
      printOutput("coverage", out, width, height, outstride);
      free(out);
    }
    /* in place: the input is the output (its rows the input's), and the input is left as it was drawn */
    {
      int result = sdfBuildDistanceField(image, stride, radii[(s + 3) % RADII], image, width, height, stride);
      char what[64];
      sprintf(what, "in place r%d returned %d", (s + 3) % RADII, result);
      printOutput(what, image, width, height, stride);
    }
    free(image);
    /* (each stride draws the same noise) */
    if (s < 2)
      state = saved;
  }
}

static const int sizes[][2] = {{1, 1}, {1, 6}, {6, 1}, {2, 2}, {3, 3}, {2, 5}, {4, 7}, {8, 8}, {9, 9},
                               {16, 16}, {31, 17}, {17, 40}, {64, 64}, {80, 48}, {130, 97}};
#define SIZES ((int)(sizeof(sizes) / sizeof(sizes[0])))

int main(void)
{
  int size, picture;
  for (size = 0; size < SIZES; ++size)
    for (picture = 0; picture < PICTURES; ++picture)
      run(picture, sizes[size][0], sizes[size][1], sizes[size][0] * sizes[size][1] >= 64 ? RADII : 3);
  /* the game's larger sprites, at its radius alone */
  run(7, 256, 256, 1);
  run(5, 200, 120, 1);
  run(12, 256, 192, 2);
  return 0;
}
