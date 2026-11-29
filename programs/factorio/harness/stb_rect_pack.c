/* stb_rect_pack's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with
   the C library (stb_rect_pack.h's implementation as kpp-native's header_only.c compiled it:
   c-libraries\stb_rect_pack\implementation.c) and once converted with it, it must print the same bytes. The game
   packs each sprite it compresses into a staging texture (TextureProcessor: a target of its width and height in
   blocks of 4 by 4 pixels, with a node for each block of its width), one rectangle at a time, and starts a new
   target when one does not fit. The harness packs:
   - the game's way: one rectangle at a time, of sprites' sizes in blocks, into targets of the game's shape;
   - batches of rectangles at once (sorted by height for the packing, then put back in their order), with each
     heuristic, with fewer nodes than the target is wide (widths rounded up) and with running out of nodes
     allowed, and more batches into the same target;
   - rectangles of no width or no height, larger than the target, as large as it, many of one size and of one
     height, and targets of one block;
   and prints where each rectangle went (or that it was not packed) and, after each call, the skyline (each
   node's place and which node it is) and the free list's length.

     stb_rect_pack [LISTFILE] > output.txt (harness.cmd stb_rect_pack builds and compares both; the list file is
     not read) */
#include <imgui/stb_rect_pack.h>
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

/* A number from low to high, both included. */
static int between(int low, int high)
{
  return low + (int)(nextRandom() % (unsigned int)(high - low + 1));
}

#define FNV_START 0xCBF29CE484222325ull

/* FNV-1a over a value's 8 bytes, continued from hash. */
static unsigned long long hashValue(unsigned long long hash, long long value)
{
  int i;
  for (i = 0; i < 8; ++i)
  {
    hash ^= (unsigned char)(value >> (8 * i));
    hash *= 0x100000001B3ull;
  }
  return hash;
}

/* The most nodes a target here has. */
#define MOST_NODES 2048

static stbrp_node nodes[MOST_NODES];

/* Which node it is: its index in nodes, or -1 and -2 for the context's two extra ones. */
static long nodeIndex(const stbrp_context* context, const stbrp_node* node)
{
  if (node >= nodes && node < nodes + MOST_NODES)
    return (long)(node - nodes);
  return -1 - (long)(node - context->extra);
}

/* The skyline (each node of the active list: its place and which node it is) and the free list's length, as a
   hash and counts, and in full while it is short. */
static void printContext(const stbrp_context* context)
{
  const stbrp_node* node;
  unsigned long long hash = FNV_START;
  int active = 0, free = 0;
  for (node = context->active_head; node; node = node->next)
  {
    hash = hashValue(hash, node->x);
    hash = hashValue(hash, node->y);
    hash = hashValue(hash, nodeIndex(context, node));
    ++active;
  }
  for (node = context->free_head; node; node = node->next)
    ++free;
  printf("  skyline of %d nodes %016llx, %d free, align %d, heuristic %d", active, hash, free, context->align,
         context->heuristic);
  if (active <= 10)
    for (node = context->active_head; node; node = node->next)
      printf(" %d,%d#%ld", node->x, node->y, nodeIndex(context, node));
  printf("\n");
}

/* Packs the rectangles and prints where they went: a hash and counts, each one while they are few. */
static void pack(stbrp_context* context, stbrp_rect* rects, int count)
{
  int i, packed = 0;
  unsigned long long hash = FNV_START;
  stbrp_pack_rects(context, rects, count);
  for (i = 0; i < count; ++i)
  {
    hash = hashValue(hash, rects[i].id);
    hash = hashValue(hash, rects[i].w);
    hash = hashValue(hash, rects[i].h);
    hash = hashValue(hash, rects[i].x);
    hash = hashValue(hash, rects[i].y);
    hash = hashValue(hash, rects[i].was_packed);
    packed += rects[i].was_packed != 0;
  }
  printf(" packed %d of %d: %016llx\n", packed, count, hash);
  if (count <= 24)
    for (i = 0; i < count; ++i)
      printf("  #%d %dx%d %s %d,%d (%d)\n", rects[i].id, rects[i].w, rects[i].h, rects[i].was_packed ? "at" : "not packed",
             rects[i].x, rects[i].y, rects[i].was_packed);
  printContext(context);
}

static void start(stbrp_context* context, int width, int height, int nodeCount, int heuristic, int allowOutOfMemory)
{
  memset(context, 0xA5, sizeof(*context));
  memset(nodes, 0xA5, sizeof(nodes));
  stbrp_init_target(context, width, height, nodes, nodeCount);
  if (heuristic)
    stbrp_setup_heuristic(context, heuristic);
  if (allowOutOfMemory)
    stbrp_setup_allow_out_of_mem(context, allowOutOfMemory);
  printf("target %dx%d, %d nodes, heuristic %d, out of memory %s\n", width, height, nodeCount, heuristic,
         allowOutOfMemory ? "allowed" : "not allowed");
  printContext(context);
}

/* ---- The game's way ---- */

/* A sprite's size in blocks: mostly small, some wide or tall, now and then large. */
static void spriteSize(stbrp_rect* rect)
{
  unsigned int kind = nextRandom() % 16;
  if (kind < 9)
  {
    rect->w = (stbrp_coord)between(1, 16);
    rect->h = (stbrp_coord)between(1, 16);
  }
  else if (kind < 12)
  {
    rect->w = (stbrp_coord)between(16, 64);
    rect->h = (stbrp_coord)between(1, 8);
  }
  else if (kind < 15)
  {
    rect->w = (stbrp_coord)between(1, 8);
    rect->h = (stbrp_coord)between(16, 64);
  }
  else
  {
    rect->w = (stbrp_coord)between(32, 128);
    rect->h = (stbrp_coord)between(32, 128);
  }
}

/* TextureProcessor's createCompressionRequest: one rectangle at a time; one that does not fit flushes (a new
   target) and is packed again. */
static void gameWay(int width, int height, int sprites)
{
  stbrp_context context;
  int i, targets = 1;
  unsigned long long hash = FNV_START;
  start(&context, width, height, width, 0, 0);
  for (i = 0; i < sprites; ++i)
  {
    stbrp_rect rect;
    memset(&rect, 0, sizeof(rect));
    rect.id = i;
    spriteSize(&rect);
    stbrp_pack_rects(&context, &rect, 1);
    if (!rect.was_packed)
    {
      printf(" #%d %dx%d does not fit: target %d starts\n", i, rect.w, rect.h, ++targets);
      printContext(&context);
      stbrp_init_target(&context, width, height, nodes, width);
      rect.x = rect.y = 0;
      rect.was_packed = 0;
      stbrp_pack_rects(&context, &rect, 1);
      if (!rect.was_packed)
      {
        printf(" #%d %dx%d does not fit an empty target\n", i, rect.w, rect.h);
        continue;
      }
    }
    hash = hashValue(hash, rect.x);
    hash = hashValue(hash, rect.y);
    if (sprites <= 40)
      printf(" #%d %dx%d at %d,%d\n", i, rect.w, rect.h, rect.x, rect.y);
  }
  printf(" %d sprites in %d targets: %016llx\n", sprites, targets, hash);
  printContext(&context);
}

/* ---- Batches ---- */

/* count rectangles of sizes up to most (each way), a few of no width or no height when empty is set. */
static stbrp_rect* randomRects(int count, int mostWidth, int mostHeight, int empty, int firstId)
{
  stbrp_rect* rects = (stbrp_rect*)malloc(sizeof(stbrp_rect) * (size_t)(count > 0 ? count : 1));
  int i;
  if (!rects)
  {
    printf("out of memory\n");
    exit(1);
  }
  memset(rects, 0x5A, sizeof(stbrp_rect) * (size_t)(count > 0 ? count : 1));
  for (i = 0; i < count; ++i)
  {
    rects[i].id = firstId + i;
    rects[i].w = (stbrp_coord)between(1, mostWidth);
    rects[i].h = (stbrp_coord)between(1, mostHeight);
    if (empty && nextRandom() % 9 == 0)
    {
      if (nextRandom() % 2)
        rects[i].w = 0;
      else
        rects[i].h = 0;
    }
  }
  return rects;
}

static void batches(void)
{
  static const int counts[] = {1, 2, 3, 10, 40, 300};
  static const int shapes[][2] = {{64, 64}, {100, 37}, {16, 200}, {512, 512}};
  int shape, heuristic, outOfMemory, nodeChoice, c;
  for (shape = 0; shape < 4; ++shape)
    for (heuristic = 0; heuristic < 2; ++heuristic)
      for (outOfMemory = 0; outOfMemory < 2; ++outOfMemory)
        for (nodeChoice = 0; nodeChoice < 3; ++nodeChoice)
        {
          int width = shapes[shape][0], height = shapes[shape][1];
          /* as many nodes as the target is wide, half as many, and a seventh */
          int nodeCount = nodeChoice == 0 ? width : nodeChoice == 1 ? width / 2 : width / 7 + 1;
          stbrp_context context;
          start(&context, width, height, nodeCount, heuristic, outOfMemory);
          for (c = 0; c < 6; ++c)
          {
            /* (no rectangle wider than the target: best fit walks off the skyline's end on one) */
            stbrp_rect* rects = randomRects(counts[c], width / (c < 3 ? 2 : 8), height / (c < 3 ? 2 : 8), c > 1, 1000 * c);
            pack(&context, rects, counts[c]);
            free(rects);
          }
        }
}

/* ---- Special cases ---- */

static void specials(void)
{
  stbrp_context context;
  stbrp_rect rects[64];
  int i, heuristic;
  /* no width or no height: no space, and packed */
  start(&context, 32, 32, 32, 0, 0);
  memset(rects, 0, sizeof(rects));
  for (i = 0; i < 6; ++i)
  {
    rects[i].id = i;
    rects[i].w = (stbrp_coord)(i % 3 == 0 ? 0 : 5);
    rects[i].h = (stbrp_coord)(i % 3 == 1 ? 0 : 7);
  }
  pack(&context, rects, 6);
  /* larger than the target, each way (bottom-left alone: best fit walks off the skyline on a wider one), as large
     as it, then nothing fits */
  start(&context, 40, 30, 40, 0, 0);
  memset(rects, 0, sizeof(rects));
  rects[0].id = 0;
  rects[0].w = 41;
  rects[0].h = 1;
  rects[1].id = 1;
  rects[1].w = 1;
  rects[1].h = 31;
  rects[2].id = 2;
  rects[2].w = 40;
  rects[2].h = 30;
  rects[3].id = 3;
  rects[3].w = 1;
  rects[3].h = 1;
  pack(&context, rects, 4);
  for (heuristic = 0; heuristic < 2; ++heuristic)
  {
    /* taller than the target, as large as it */
    start(&context, 40, 30, 40, heuristic, 0);
    memset(rects, 0, sizeof(rects));
    rects[0].id = 0;
    rects[0].w = 10;
    rects[0].h = 31;
    rects[1].id = 1;
    rects[1].w = 40;
    rects[1].h = 30;
    pack(&context, rects, 2);
    /* the target filled with single blocks, and one more */
    start(&context, 8, 8, 8, heuristic, 0);
    for (i = 0; i < 64; ++i)
    {
      rects[i].id = i;
      rects[i].w = 1;
      rects[i].h = 1;
    }
    pack(&context, rects, 64);
    memset(rects, 0, sizeof(rects));
    rects[0].w = 1;
    rects[0].h = 1;
    pack(&context, rects, 1);
    /* many of one size, and of one height: the sort's order of equal ones is C's qsort's */
    start(&context, 50, 50, 50, heuristic, 0);
    for (i = 0; i < 40; ++i)
    {
      rects[i].id = i;
      rects[i].w = (stbrp_coord)(i < 20 ? 6 : 3 + i % 5);
      rects[i].h = 7;
      rects[i].x = rects[i].y = 0;
      rects[i].was_packed = 0;
    }
    pack(&context, rects, 40);
    /* a target of one block, and of one node */
    start(&context, 1, 1, 1, heuristic, 0);
    memset(rects, 0, sizeof(rects));
    rects[0].w = 1;
    rects[0].h = 1;
    rects[1].id = 1;
    rects[1].w = 1;
    rects[1].h = 1;
    pack(&context, rects, 2);
    start(&context, 30, 20, 1, heuristic, 1);
    for (i = 0; i < 8; ++i)
    {
      rects[i].id = i;
      rects[i].w = (stbrp_coord)(3 + i);
      rects[i].h = (stbrp_coord)(2 + i % 3);
      rects[i].x = rects[i].y = 0;
      rects[i].was_packed = 0;
    }
    pack(&context, rects, 8);
  }
}

int main(void)
{
  /* staging textures of the game's sizes, in blocks */
  gameWay(64, 64, 40);
  gameWay(256, 256, 600);
  gameWay(512, 512, 2000);
  gameWay(1024, 256, 1500);
  gameWay(2048, 512, 3000);
  batches();
  specials();
  return 0;
}
