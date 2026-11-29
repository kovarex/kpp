/* jc_voronoi's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the
   C++ library (jc_voronoi.h's implementation as kpp-native's jc_voronoi.cpp compiled it, configured as Factorio's
   Triangulation.cpp configures it: c-libraries\jc_voronoi\implementation.cpp) and once converted with it, it must
   print the same bytes. The game builds the Voronoi diagram of a logistic network's cells (roboports, at map
   positions: multiples of 1/256) and draws a connection between two neighbors whose regions share an edge
   (Triangulation: each edge's two sites, and its ends to skip a degenerate one; LogisticCell's edges, kept for
   rendering, not as game state). A conversion prints what C prints all the same, so the doubles must be the same
   to the bit. The harness builds the diagrams of:
   - one, two and three points, collinear ones, squares (four points on one circle), grids of them and staggered
     grids, as roboports are placed, at the origin and at negative and large map positions;
   - random map positions, from 5 to 5,000 points, over a large area and clustered, with duplicates, on lines,
     and one cell beside a grid (the game's preview of a roboport being placed);
   - arbitrary doubles, and points 1/256 apart;
   - with a rectangle given: points outside it pruned, and points on its border;
   through jcv_diagram_generate_useralloc, whose allocator fills each block with a pattern (no build reads what its
   malloc left) and logs the sizes asked for (from the internal structs' packed sizes), and again through
   jcv_diagram_generate (the game's call: malloc), whose output must hash the same. For each diagram it prints
   the bounds, every edge (its sites' indices, its ends and its line) and every site's edges in their order (the
   neighbor, the ends and the angle they are sorted by), the doubles as their bits; for more than 40 points, a
   hash of those lines. First it prints the public structs' sizes and their members' offsets, which their
   `#pragma pack(push, 1)` gives them.

     jc_voronoi > output.txt (harness.cmd jc_voronoi builds and compares both) */
#define JCV_REAL_TYPE double
#include <jc_voronoi/jc_voronoi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>

/* The game's deterministic atan2 (CommonUtil's Math::atan2: Go's, from Cephes), which the game's Triangulation
   defines for C as kppMathAtan2 and jc_voronoi calls (defines.txt's JCV_ATAN2): the same arithmetic in both
   builds. */
static const double P0 = -8.750608600031904122785e-01;
static const double P1 = -1.615753718733365076637e+01;
static const double P2 = -7.500855792314704667340e+01;
static const double P3 = -1.228866684490136173410e+02;
static const double P4 = -6.485021904942025371773e+01;
static const double Q0 = +2.485846490142306297962e+01;
static const double Q1 = +1.650270098316988542046e+02;
static const double Q2 = +4.328810604912902668951e+02;
static const double Q3 = +4.853903996359136964868e+02;
static const double Q4 = +1.945506571482613964425e+02;
static const double MOREBITS = 6.123233995736765886130e-17;
static const double TAN3PIO8 = 2.41421356237309504880;

static double xatan(double x)
{
  double z = x * x;
  z = z * ((((P0 * z + P1) * z + P2) * z + P3) * z + P4) / (((((z + Q0) * z + Q1) * z + Q2) * z + Q3) * z + Q4);
  z = x * z + x;
  return z;
}

static double satan(double x)
{
  if (x <= 0.66)
    return xatan(x);
  if (x > TAN3PIO8)
    return 1.57079632679489661923 - xatan(1 / x) + MOREBITS;
  return 0.78539816339744830962 + xatan((x - 1) / (x + 1)) + 0.5 * MOREBITS;
}

static double gameAtan(double x)
{
  if (x > 0)
    return satan(x);
  if (x < 0)
    return -satan(-x);
  return x;
}

double kppMathAtan2(double y, double x)
{
  if (x > 0)
    return gameAtan(y / x);
  if (x < 0)
    return gameAtan(y / x) + copysign(3.14159265358979323846, y);
  return copysign(1.57079632679489661923, y);
}

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

/* A number from low to high, both included. */
static int between(int low, int high)
{
  return low + (int)(nextRandom() % (unsigned int)(high - low + 1));
}

/* A map position's coordinate from low to high tiles: a multiple of 1/256, as the game's fixed point is. */
static double mapCoordinate(int low, int high)
{
  return between(low * 256, high * 256) / 256.0;
}

static unsigned long long bitsOf(double value)
{
  unsigned long long bits;
  memcpy(&bits, &value, sizeof bits);
  return bits;
}

#define FNV_START 0xCBF29CE484222325ull

/* The output's lines: each printed while printLines, and hashed (FNV-1a, with its newline) into lineHash. While
   quiet, only a difference between a diagram's two builds is printed. */
static unsigned long long lineHash;
static int printLines;
static int quiet;

/* FNV-1a over a value's 8 bytes, continued from hash. */
static unsigned long long hashValue(unsigned long long hash, unsigned long long value)
{
  int i;
  for (i = 0; i < 8; ++i)
  {
    hash ^= (unsigned char)(value >> (8 * i));
    hash *= 0x100000001B3ull;
  }
  return hash;
}

static void line(const char* text)
{
  const unsigned char* p;
  for (p = (const unsigned char*)text; *p; ++p)
  {
    lineHash ^= *p;
    lineHash *= 0x100000001B3ull;
  }
  lineHash ^= '\n';
  lineHash *= 0x100000001B3ull;
  if (printLines)
    puts(text);
}

/* The allocator jcv_diagram_generate_useralloc is given: each block filled with a pattern, its size logged, its
   context checked. */
static int allocatorContext;
static int allocations;
static int frees;
static size_t firstAllocation;
static size_t allocatedTotal;
static int wrongContexts;

static void* patternAlloc(void* context, size_t size)
{
  void* block = malloc(size);
  if (context != &allocatorContext)
    ++wrongContexts;
  memset(block, 0xA5, size);
  if (allocations == 0)
    firstAllocation = size;
  ++allocations;
  allocatedTotal += size;
  return block;
}

static void countedFree(void* context, void* block)
{
  if (context != &allocatorContext)
    ++wrongContexts;
  ++frees;
  free(block);
}

/* The most points a diagram here has. */
#define MOST_POINTS 5000

static jcv_point points[MOST_POINTS];

/* The edge a graph edge belongs to, as its two sites' indices (-1 for none: a gap at the border of a single
   site). */
static void edgeSites(const jcv_edge* edge, int* first, int* second)
{
  *first = edge ? edge->sites[0]->index : -1;
  *second = edge ? edge->sites[1]->index : -1;
}

/* The diagram's lines: its bounds and counts, every edge, every site with its edges. */
static void describe(const char* name, int count, const jcv_diagram* diagram)
{
  char text[640];
  const jcv_edge* edge;
  const jcv_site* sites = jcv_diagram_get_sites(diagram);
  int edges = 0;
  int graphEdges = 0;
  int i;
  for (edge = jcv_diagram_get_edges(diagram); edge; edge = edge->next)
    ++edges;
  for (i = 0; i < diagram->numsites; ++i)
  {
    const jcv_graphedge* graphEdge;
    for (graphEdge = sites[i].edges; graphEdge; graphEdge = graphEdge->next)
      ++graphEdges;
  }
  snprintf(text, sizeof text, "%s: points %d, sites %d, edges %d, graph edges %d, bounds %016llx %016llx %016llx %016llx",
           name, count, diagram->numsites, edges, graphEdges, bitsOf(diagram->min.x), bitsOf(diagram->min.y),
           bitsOf(diagram->max.x), bitsOf(diagram->max.y));
  line(text);
  i = 0;
  for (edge = jcv_diagram_get_edges(diagram); edge; edge = edge->next, ++i)
  {
    snprintf(text, sizeof text, "edge %d: sites %d %d, %016llx %016llx to %016llx %016llx, line %016llx %016llx %016llx", i,
             edge->sites[0]->index, edge->sites[1]->index, bitsOf(edge->pos[0].x), bitsOf(edge->pos[0].y),
             bitsOf(edge->pos[1].x), bitsOf(edge->pos[1].y), bitsOf(edge->a), bitsOf(edge->b), bitsOf(edge->c));
    line(text);
  }
  for (i = 0; i < diagram->numsites; ++i)
  {
    const jcv_graphedge* graphEdge;
    snprintf(text, sizeof text, "site %d: point %d at %016llx %016llx", i, sites[i].index, bitsOf(sites[i].p.x),
             bitsOf(sites[i].p.y));
    line(text);
    for (graphEdge = sites[i].edges; graphEdge; graphEdge = graphEdge->next)
    {
      int first;
      int second;
      edgeSites(graphEdge->edge, &first, &second);
      snprintf(text, sizeof text, "  to %d (edge of %d %d), %016llx %016llx to %016llx %016llx, angle %016llx",
               graphEdge->neighbor ? graphEdge->neighbor->index : -1, first, second, bitsOf(graphEdge->pos[0].x),
               bitsOf(graphEdge->pos[0].y), bitsOf(graphEdge->pos[1].x), bitsOf(graphEdge->pos[1].y),
               bitsOf(graphEdge->angle));
      line(text);
    }
  }
}

/* The diagram of points[0..count), within rect unless it is null: built through jcv_diagram_generate_useralloc,
   its lines printed (or, for more than 40 points, their hash), then through jcv_diagram_generate, whose lines must
   hash the same. Returns the hash. */
static unsigned long long diagramOf(const char* name, int count, const jcv_rect* rect)
{
  char text[256];
  jcv_diagram diagram;
  unsigned long long hash;
  memset(&diagram, 0, sizeof(jcv_diagram));
  allocations = 0;
  frees = 0;
  firstAllocation = 0;
  allocatedTotal = 0;
  jcv_diagram_generate_useralloc(count, points, rect, &allocatorContext, patternAlloc, countedFree, &diagram);
  lineHash = FNV_START;
  printLines = count <= 40 && !quiet;
  describe(name, count, &diagram);
  printLines = !quiet;
  hash = lineHash;
  jcv_diagram_free(&diagram);
  snprintf(text, sizeof text, "  %s: hash %016llx, %d allocations (the first %d bytes, %d in all), %d freed", name, hash,
           allocations, (int)firstAllocation, (int)allocatedTotal, frees);
  line(text);

  memset(&diagram, 0, sizeof(jcv_diagram));
  jcv_diagram_generate(count, points, rect, &diagram);
  lineHash = FNV_START;
  printLines = 0;
  describe(name, count, &diagram);
  printLines = 1;
  jcv_diagram_free(&diagram);
  if (lineHash != hash)
  {
    snprintf(text, sizeof text, "  %s: through malloc, hash %016llx", name, lineHash);
    line(text);
  }
  return hash;
}

/* The same diagram again, its points moved by (dx, dy) tiles. */
static void moved(const char* name, int count, double dx, double dy)
{
  int i;
  for (i = 0; i < count; ++i)
  {
    points[i].x += dx;
    points[i].y += dy;
  }
  diagramOf(name, count, NULL);
}

/* A grid of columns by rows points, spacing tiles apart from (x, y); staggered, every other row moved by half the
   spacing. Returns the count. */
static int grid(int columns, int rows, double spacing, double x, double y, int staggered)
{
  int count = 0;
  int row;
  for (row = 0; row < rows; ++row)
  {
    int column;
    for (column = 0; column < columns; ++column)
    {
      points[count].x = x + column * spacing + (staggered && (row & 1) ? spacing / 2 : 0);
      points[count].y = y + row * spacing;
      ++count;
    }
  }
  return count;
}

/* count random map positions within low to high tiles on both axes. */
static void randomPositions(int count, int low, int high)
{
  int i;
  for (i = 0; i < count; ++i)
  {
    points[i].x = mapCoordinate(low, high);
    points[i].y = mapCoordinate(low, high);
  }
}

static void layout(void)
{
  printf("jcv_point %d: x %d, y %d\n", (int)sizeof(jcv_point), (int)offsetof(jcv_point, x), (int)offsetof(jcv_point, y));
  printf("jcv_graphedge %d: next %d, edge %d, neighbor %d, pos %d, angle %d\n", (int)sizeof(jcv_graphedge),
         (int)offsetof(jcv_graphedge, next), (int)offsetof(jcv_graphedge, edge), (int)offsetof(jcv_graphedge, neighbor),
         (int)offsetof(jcv_graphedge, pos), (int)offsetof(jcv_graphedge, angle));
  printf("jcv_site %d: p %d, index %d, edges %d\n", (int)sizeof(jcv_site), (int)offsetof(jcv_site, p),
         (int)offsetof(jcv_site, index), (int)offsetof(jcv_site, edges));
  printf("jcv_edge %d: next %d, sites %d, pos %d, a %d, b %d, c %d\n", (int)sizeof(jcv_edge), (int)offsetof(jcv_edge, next),
         (int)offsetof(jcv_edge, sites), (int)offsetof(jcv_edge, pos), (int)offsetof(jcv_edge, a), (int)offsetof(jcv_edge, b),
         (int)offsetof(jcv_edge, c));
  printf("jcv_rect %d: min %d, max %d\n", (int)sizeof(jcv_rect), (int)offsetof(jcv_rect, min), (int)offsetof(jcv_rect, max));
  printf("jcv_diagram %d: internal %d, edges %d, sites %d, numsites %d, min %d, max %d\n", (int)sizeof(jcv_diagram),
         (int)offsetof(jcv_diagram, internal), (int)offsetof(jcv_diagram, edges), (int)offsetof(jcv_diagram, sites),
         (int)offsetof(jcv_diagram, numsites), (int)offsetof(jcv_diagram, min), (int)offsetof(jcv_diagram, max));
}

/* Few points, and the shapes Fortune's algorithm finds hard: collinear points, and four on one circle. */
static void smallShapes(void)
{
  int count;
  points[0].x = 0;
  points[0].y = 0;
  diagramOf("one point", 1, NULL);
  points[0].x = 12.5;
  points[0].y = -7.25;
  diagramOf("one point off the origin", 1, NULL);
  points[1].x = 30;
  points[1].y = -7.25;
  diagramOf("two points side by side", 2, NULL);
  points[1].x = 12.5;
  points[1].y = 20;
  diagramOf("two points one above the other", 2, NULL);
  points[1].x = 40.5;
  points[1].y = 21.75;
  diagramOf("two points diagonal", 2, NULL);
  points[2].x = 0;
  points[2].y = 30;
  diagramOf("three points", 3, NULL);
  count = grid(3, 1, 25, 0, 0, 0);
  diagramOf("three in a row", count, NULL);
  count = grid(1, 3, 25, 0, 0, 0);
  diagramOf("three in a column", count, NULL);
  for (count = 0; count < 3; ++count)
  {
    points[count].x = count * 17.5;
    points[count].y = count * 17.5;
  }
  diagramOf("three on a diagonal", count, NULL);
  count = grid(7, 1, 50, -150, 3, 0);
  diagramOf("seven in a row", count, NULL);
  count = grid(1, 7, 50, 3, -150, 0);
  diagramOf("seven in a column", count, NULL);
  count = grid(2, 2, 50, 0, 0, 0);
  diagramOf("a square", count, NULL);
  points[0].x = 0;
  points[0].y = -25;
  points[1].x = 25;
  points[1].y = 0;
  points[2].x = 0;
  points[2].y = 25;
  points[3].x = -25;
  points[3].y = 0;
  diagramOf("a diamond", 4, NULL);
  points[4].x = 0;
  points[4].y = 0;
  diagramOf("a diamond and its center", 5, NULL);
  points[0].x = 0;
  points[0].y = 0;
  points[1].x = 1 / 256.0;
  points[1].y = 0;
  points[2].x = 0;
  points[2].y = 1 / 256.0;
  points[3].x = 1 / 256.0;
  points[3].y = 1 / 256.0;
  diagramOf("four 1/256 apart", 4, NULL);
}

/* Grids as roboports are placed: square and staggered, at the origin, at negative and at large map positions. */
static void grids(void)
{
  int count = grid(3, 3, 50, 0, 0, 0);
  diagramOf("grid 3 by 3", count, NULL);
  moved("grid 3 by 3 at negative positions", count, -1000.5, -2000.25);
  moved("grid 3 by 3 at a million tiles", count, 1001000.5, 1002000.25);
  count = grid(4, 3, 50, 0, 0, 1);
  diagramOf("staggered grid 4 by 3", count, NULL);
  count = grid(5, 5, 50, -125, -125, 0);
  diagramOf("grid 5 by 5", count, NULL);
  count = grid(6, 6, 45.5, 10, 20, 1);
  diagramOf("staggered grid 6 by 6", count, NULL);
  count = grid(10, 10, 50, -250, -250, 0);
  diagramOf("grid 10 by 10", count, NULL);
  moved("grid 10 by 10 at negative positions", count, -12345.5, -54321.75);
  count = grid(30, 30, 50, -750, -750, 0);
  diagramOf("grid 30 by 30", count, NULL);
  count = grid(40, 25, 48.5, -1000, 300, 1);
  diagramOf("staggered grid 40 by 25", count, NULL);
  count = grid(70, 70, 50, -1750, -1750, 0);
  diagramOf("grid 70 by 70", count, NULL);
  /* (a roboport being placed beside a grid: the game's preview puts it first) */
  count = grid(5, 5, 50, 0, 0, 0);
  points[count] = points[0];
  points[0].x = 260.5;
  points[0].y = 75.25;
  diagramOf("a preview beside a grid", count + 1, NULL);
  points[0].x = 75;
  points[0].y = 75;
  diagramOf("a preview inside a grid", count + 1, NULL);
  points[0].x = 50;
  points[0].y = 100;
  diagramOf("a preview on a grid point", count + 1, NULL);
}

/* The same points again, x and y swapped. */
static void transposed(const char* name, int count)
{
  char transposedName[96];
  int i;
  for (i = 0; i < count; ++i)
  {
    double x = points[i].x;
    points[i].x = points[i].y;
    points[i].y = x;
  }
  snprintf(transposedName, sizeof transposedName, "%s, transposed", name);
  diagramOf(transposedName, count, NULL);
}

/* Random map positions: over a large area and clustered (and the same transposed), with duplicates, on lines. */
static void randomPoints(void)
{
  static const int counts[] = {5, 10, 30, 40, 100, 1000, 5000};
  char name[64];
  int c;
  for (c = 0; c < (int)(sizeof counts / sizeof counts[0]); ++c)
  {
    snprintf(name, sizeof name, "%d random positions", counts[c]);
    randomPositions(counts[c], -5000, 5000);
    diagramOf(name, counts[c], NULL);
    transposed(name, counts[c]);
    snprintf(name, sizeof name, "%d clustered positions", counts[c]);
    randomPositions(counts[c], -20, 20);
    diagramOf(name, counts[c], NULL);
    transposed(name, counts[c]);
  }
  for (c = 0; c < 6; ++c)
  {
    int count = c < 3 ? 20 : 400;
    int i;
    randomPositions(8 + c, -100, 100);
    for (i = 8 + c; i < count; ++i)
      points[i] = points[between(0, 7 + c)];
    snprintf(name, sizeof name, "%d positions, %d of them distinct", count, 8 + c);
    diagramOf(name, count, NULL);
  }
  for (c = 0; c < 4; ++c)
  {
    int count = c < 2 ? 12 : 300;
    int i;
    for (i = 0; i < count; ++i)
    {
      double t = mapCoordinate(-400, 400);
      points[i].x = c & 1 ? t : 7.5;
      points[i].y = c & 1 ? t * 0.5 - 3 : t;
    }
    snprintf(name, sizeof name, "%d positions on a %s line", count, c & 1 ? "slanted" : "vertical");
    diagramOf(name, count, NULL);
  }
  for (c = 0; c < 3; ++c)
  {
    int count = c == 0 ? 30 : 600 * c;
    int i;
    for (i = 0; i < count; ++i)
    {
      int cluster = between(0, 3);
      points[i].x = mapCoordinate(-5, 5) + 3000 * (cluster & 1) - 1500;
      points[i].y = mapCoordinate(-5, 5) + 3000 * (cluster >> 1) - 1500;
    }
    snprintf(name, sizeof name, "%d positions in four clusters", count);
    diagramOf(name, count, NULL);
  }
}

/* Arbitrary doubles, not map positions. */
static void arbitraryPoints(void)
{
  int c;
  for (c = 0; c < 4; ++c)
  {
    int count = c < 2 ? 25 : 800;
    int i;
    char name[64];
    for (i = 0; i < count; ++i)
    {
      points[i].x = (nextRandom() / 4294967296.0 - 0.5) * (c & 1 ? 1e-3 : 1e5);
      points[i].y = (nextRandom() / 4294967296.0 - 0.5) * (c & 1 ? 1e-3 : 1e5) + nextRandom() / 4294967296.0 / 3;
    }
    snprintf(name, sizeof name, "%d arbitrary doubles%s", count, c & 1 ? ", close" : "");
    diagramOf(name, count, NULL);
  }
}

/* A rectangle given: the points outside it pruned, and points on its border. */
static void withRectangle(void)
{
  jcv_rect rect;
  int count;
  rect.min.x = -100;
  rect.min.y = -50;
  rect.max.x = 150;
  rect.max.y = 120;
  randomPositions(30, -200, 200);
  diagramOf("30 random positions, some outside a rectangle", 30, &rect);
  count = grid(6, 5, 50, -100, -50, 0);
  diagramOf("a grid on a rectangle's border", count, &rect);
  points[0].x = 25;
  points[0].y = 35;
  diagramOf("one point in a rectangle", 1, &rect);
  points[0].x = -100;
  points[0].y = -50;
  diagramOf("one point at a rectangle's corner", 1, &rect);
  points[1].x = 150;
  points[1].y = 120;
  diagramOf("two points at a rectangle's corners", 2, &rect);
  points[0].x = 400;
  points[0].y = 400;
  diagramOf("one point inside and one outside a rectangle", 2, &rect);
  points[1].x = -100.5;
  points[1].y = 0;
  diagramOf("two points outside a rectangle", 2, &rect);
  randomPositions(2000, -300, 300);
  diagramOf("2000 random positions, many outside a rectangle", 2000, &rect);
  rect.min.x = 0.5;
  rect.min.y = 0.25;
  rect.max.x = 0.75;
  rect.max.y = 0.5;
  randomPositions(40, 0, 1);
  diagramOf("40 positions in a small rectangle", 40, &rect);
}

/* Many small diagrams, of 3 to 8 random positions within 100 tiles, alone and in a rectangle of those 100 tiles
   (where an edge outside it is dropped, one left of it or right of it too): a hash of their lines for every 100. */
static void smallDiagrams(void)
{
  char text[96];
  unsigned long long hash = FNV_START;
  jcv_rect rect;
  int i;
  rect.min.x = 0;
  rect.min.y = 0;
  rect.max.x = 100;
  rect.max.y = 100;
  quiet = 1;
  for (i = 1; i <= 400; ++i)
  {
    int count = between(3, 8);
    int j;
    for (j = 0; j < count; ++j)
    {
      points[j].x = mapCoordinate(0, 100);
      points[j].y = mapCoordinate(0, 100);
    }
    hash = hashValue(hash, diagramOf("small diagram", count, i & 1 ? &rect : NULL));
    if (i % 100 == 0)
    {
      quiet = 0;
      snprintf(text, sizeof text, "small diagrams %d to %d: hash %016llx", i - 99, i, hash);
      line(text);
      hash = FNV_START;
      quiet = 1;
    }
  }
  quiet = 0;
}

/* A diagram generated again before it was freed: jcv_diagram_generate_useralloc frees the old one first, through
   the old one's allocator. Its lines must hash as the same points' diagram built afresh. */
static void reused(void)
{
  char text[160];
  jcv_diagram diagram;
  int count = grid(4, 4, 50, 0, 0, 0);
  memset(&diagram, 0, sizeof(jcv_diagram));
  allocations = 0;
  frees = 0;
  jcv_diagram_generate_useralloc(count, points, NULL, &allocatorContext, patternAlloc, countedFree, &diagram);
  randomPositions(50, -500, 500);
  jcv_diagram_generate_useralloc(50, points, NULL, &allocatorContext, patternAlloc, countedFree, &diagram);
  lineHash = FNV_START;
  printLines = 0;
  describe("50 random positions", 50, &diagram);
  printLines = 1;
  snprintf(text, sizeof text, "  generated again before it was freed: hash %016llx, %d allocations, %d of them freed", lineHash,
           allocations, frees);
  line(text);
  jcv_diagram_free(&diagram);
  diagramOf("50 random positions", 50, NULL);
}

int main(void)
{
  layout();
  smallShapes();
  grids();
  randomPoints();
  arbitraryPoints();
  withRectangle();
  smallDiagrams();
  reused();
  if (wrongContexts)
    printf("the allocator's context was wrong %d times\n", wrongContexts);
  printf("done\n");
  return 0;
}
