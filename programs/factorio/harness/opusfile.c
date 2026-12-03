/* opusfile's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once
   with the C library and once converted with it, it must print the same bytes. The game reads Ogg Opus
   through SDL_mixer's decoder_opus.c (op_open_callbacks, op_test_callbacks, op_read_float, op_pcm_seek,
   op_raw_seek, op_head, op_tags ...), but its data has no Opus stream, so the harness makes its own: sound
   made with integers alone, encoded by opus and put in Ogg pages by ogg as RFC 7845 has them (a page of
   OpusHead, the pages of OpusTags, the audio's), in links with their own channel counts, mapping families,
   frame sizes, pre-skips, gains, tags, starting granules and end trims; chained, beside another logical
   stream, cut short and damaged. It reads each:
   - opened from memory (op_open_memory, op_mem_stream_create), and through callbacks that seek and
     callbacks that do not (a stream), in reads of a few bytes, after initial data, and tested first
     (op_test_callbacks or op_test_memory, then op_test_open);
   - by op_read, op_read_float, op_read_stereo and op_read_float_stereo, in buffers of several sizes;
   - seeking by sample (op_pcm_seek) and by byte (op_raw_seek), to the start, the end and between;
   - with each gain (op_set_gain_offset), with dither and without, and through a decode callback that
     decodes itself or leaves it to opusfile;
   - with what op_head, op_tags, op_link_count, op_serialno, op_channel_count, op_pcm_total, op_raw_total,
     op_bitrate, op_bitrate_instant, op_current_link, op_pcm_tell and op_raw_tell say along the way.
   It also runs the tags' functions (opus_tags_*, opus_tagcompare, opus_tagncompare), pictures
   (opus_picture_tag_parse: PNG, JPEG, GIF, URLs and broken blocks), opus_head_parse, opus_granule_sample
   and op_test on good and bad input. Last it writes the chained file to disk and reads it through opusfile's
   stdio functions (op_fopen, op_freopen, op_open_file, op_test_file) and file: URLs (op_url_stream_create,
   op_open_url, op_test_url: with options, with an escaped name), then gives it URLs it refuses.

     opusfile [LISTFILE] > output.txt (harness.cmd opusfile builds and compares both; the list file is not
     read: the files the harness writes, and removes, go beside it) */
#include <opusfile.h>
#include <opus_multistream.h>
#include <ogg/ogg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FNV_START 0xCBF29CE484222325ull
#define MOST_CHANNELS 8
#define MOST_FRAME 2880
#define READ_VALUES (5760 * MOST_CHANNELS)

static unsigned long long state = 0x9E3779B97F4A7C15ull;

static unsigned long long nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return state;
}

static unsigned int below(unsigned int n) { return (unsigned int)(nextRandom() % n); }

static unsigned long long hashBytes(unsigned long long hash, const void* bytes, long length)
{
  const unsigned char* b = (const unsigned char*)bytes;
  long i;
  for (i = 0; i < length; i++)
  {
    hash ^= b[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

static unsigned long long hashValue(unsigned long long hash, long long value)
{
  unsigned char bytes[8];
  int i;
  for (i = 0; i < 8; i++)
    bytes[i] = (unsigned char)((unsigned long long)value >> (8 * i));
  return hashBytes(hash, bytes, 8);
}

static unsigned long long hashText(unsigned long long hash, const char* text)
{
  if (text == NULL)
    return hashValue(hash, -1);
  return hashBytes(hash, text, (long)strlen(text) + 1);
}

static void fail(const char* what, int code)
{
  printf("setup failed: %s (%d)\n", what, code);
  exit(1);
}

/* Bytes that grow. */
typedef struct
{
  unsigned char* data;
  long size;
  long capacity;
} Buffer;

static void append(Buffer* buffer, const void* bytes, long length)
{
  if (length <= 0)
    return;
  if (buffer->size + length > buffer->capacity)
  {
    long capacity = buffer->capacity ? buffer->capacity : 4096;
    while (capacity < buffer->size + length)
      capacity *= 2;
    buffer->data = (unsigned char*)realloc(buffer->data, (size_t)capacity);
    if (buffer->data == NULL)
      fail("realloc", 0);
    buffer->capacity = capacity;
  }
  memcpy(buffer->data + buffer->size, bytes, (size_t)length);
  buffer->size += length;
}

static void appendByte(Buffer* buffer, int value)
{
  unsigned char byte = (unsigned char)value;
  append(buffer, &byte, 1);
}

static void append16(Buffer* buffer, int value)
{
  appendByte(buffer, value & 0xFF);
  appendByte(buffer, (value >> 8) & 0xFF);
}

static void append32(Buffer* buffer, unsigned long value)
{
  int i;
  for (i = 0; i < 4; i++)
    appendByte(buffer, (int)((value >> (8 * i)) & 0xFF));
}

static void append32be(Buffer* buffer, unsigned long value)
{
  int i;
  for (i = 3; i >= 0; i--)
    appendByte(buffer, (int)((value >> (8 * i)) & 0xFF));
}

static void appendText(Buffer* buffer, const char* text) { append(buffer, text, (long)strlen(text)); }

static void release(Buffer* buffer)
{
  free(buffer->data);
  buffer->data = NULL;
  buffer->size = 0;
  buffer->capacity = 0;
}

/* A sine of a 32-bit phase, with integers alone: a parabola for each half period, amplitude at its top. */
static long sine(unsigned int phase, long amplitude)
{
  long x = (long)((phase >> 16) & 0x7FFF);
  long parabola = (x * (32768 - x)) >> 13;
  long value = (parabola * amplitude) >> 15;
  return (phase & 0x80000000u) ? -value : value;
}

/* One channel's sound: silence, a tone, a sweep, noise, a tone in noise, clicks, a square or a faint hum. */
typedef struct
{
  int kind;
  unsigned int phase;
  unsigned int step;
  unsigned int sweep;
  long amplitude;
  long count;
  long period;
} Voice;

static void startVoice(Voice* voice, int kind)
{
  voice->kind = kind;
  voice->phase = (unsigned int)nextRandom();
  voice->step = 300000u + below(60000000u);
  voice->sweep = below(4000u);
  voice->amplitude = 200 + (long)below(30000);
  voice->count = 0;
  voice->period = 40 + (long)below(2000);
}

static long voiceSample(Voice* voice)
{
  long value = 0;
  switch (voice->kind)
  {
  case 1:
    value = sine(voice->phase, voice->amplitude);
    voice->phase += voice->step;
    break;
  case 2:
    value = sine(voice->phase, voice->amplitude);
    voice->phase += voice->step;
    voice->step += voice->sweep;
    break;
  case 3:
    value = ((long)(nextRandom() % 65536) - 32768) * voice->amplitude / 32768;
    break;
  case 4:
    value = sine(voice->phase, voice->amplitude / 2) + ((long)(nextRandom() % 8192) - 4096);
    voice->phase += voice->step;
    break;
  case 5:
    value = voice->count % voice->period == 0 ? voice->amplitude : 0;
    break;
  case 6:
    value = (voice->phase & 0x80000000u) ? 32767 : -32768;
    voice->phase += voice->step;
    break;
  case 7:
    value = sine(voice->phase, 12);
    voice->phase += voice->step;
    break;
  default:
    break;
  }
  voice->count += 1;
  return value > 32767 ? 32767 : value < -32768 ? -32768 : value;
}

/* A link of an Ogg Opus stream, as the writer makes it. */
typedef struct
{
  int channels;      /* the header's count (one more than the encoder's for silent, a mapping of 255) */
  int family;        /* 0 or 1, or 255, which opusfile refuses */
  int silent;        /* family 1: the last channel's mapping is 255, a channel no stream codes */
  int application;
  opus_int32 bitrate;
  int frameSize;     /* the samples of each packet, at 48 kHz */
  long samples;      /* the sound's length */
  int preSkipExtra;  /* beyond the encoder's lookahead */
  int outputGain;    /* Q7.8 dB */
  int trim;          /* samples the last granule cuts beyond the sound's end */
  opus_uint32 serial;
  int kind;          /* the sound's: -1 for each channel its own */
  int tags;          /* the OpusTags packet's variant */
  long long granuleStart;
  int flushEvery;    /* 0: ogg_stream_pageout's pages; n: a page after each n packets */
  int floatInput;
  int version;       /* the header's version */
  opus_uint32 inputRate;
  long pageBytes;    /* 0: ogg's pages of the sound; n: pages of n bytes whatever the packets (splitPages) */
  int noAudio;       /* the headers alone, a pre-skip of preSkipExtra: an empty link */
  int tagsShare;     /* OpusTags shares its page with the sound, which RFC 7845 forbids */
  long silentUntil;  /* the sound's samples before this are silence */
  long long finalJump; /* added to the last granule: a link that says it is that much longer */
} Link;

static void defaultLink(Link* link, int channels, opus_uint32 serial)
{
  memset(link, 0, sizeof(*link));
  link->channels = channels;
  link->family = channels > 2 ? 1 : 0;
  link->application = OPUS_APPLICATION_AUDIO;
  link->bitrate = 32000 * channels;
  link->frameSize = 960;
  link->samples = 24000;
  link->serial = serial;
  link->kind = -1;
  link->version = 1;
  link->inputRate = 48000;
}

static const char* const BASE64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void appendBase64(Buffer* out, const unsigned char* data, long length)
{
  long i;
  for (i = 0; i < length; i += 3)
  {
    unsigned long value = (unsigned long)data[i] << 16;
    if (i + 1 < length)
      value |= (unsigned long)data[i + 1] << 8;
    if (i + 2 < length)
      value |= data[i + 2];
    appendByte(out, BASE64[(value >> 18) & 63]);
    appendByte(out, BASE64[(value >> 12) & 63]);
    appendByte(out, i + 1 < length ? BASE64[(value >> 6) & 63] : '=');
    appendByte(out, i + 2 < length ? BASE64[value & 63] : '=');
  }
}

/* A FLAC picture block (METADATA_BLOCK_PICTURE's value, before BASE64). */
static void pictureBlock(Buffer* out, unsigned long type, const char* mime, const char* description, unsigned long width,
                         unsigned long height, unsigned long depth, unsigned long colors, const unsigned char* data, long length)
{
  append32be(out, type);
  append32be(out, (unsigned long)strlen(mime));
  appendText(out, mime);
  append32be(out, (unsigned long)strlen(description));
  appendText(out, description);
  append32be(out, width);
  append32be(out, height);
  append32be(out, depth);
  append32be(out, colors);
  append32be(out, (unsigned long)length);
  append(out, data, length);
}

/* Images whose headers opusfile reads: a PNG of each color type, a JPEG, a GIF. */
static void pngImage(Buffer* out, unsigned long width, unsigned long height, int depth, int colorType, int paletteEntries)
{
  static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  int i;
  append(out, signature, 8);
  append32be(out, 13);
  appendText(out, "IHDR");
  append32be(out, width);
  append32be(out, height);
  appendByte(out, depth);
  appendByte(out, colorType);
  appendByte(out, 0);
  appendByte(out, 0);
  appendByte(out, 0);
  append32be(out, 0x12345678ul); /* (a CRC opusfile does not check) */
  if (paletteEntries > 0)
  {
    append32be(out, (unsigned long)(3 * paletteEntries));
    appendText(out, "PLTE");
    for (i = 0; i < 3 * paletteEntries; i++)
      appendByte(out, i * 7);
    append32be(out, 0);
  }
  append32be(out, 0);
  appendText(out, "IEND");
  append32be(out, 0xAE426082ul);
}

static void jpegImage(Buffer* out, int width, int height, int components, int frameMarker)
{
  int i;
  appendByte(out, 0xFF);
  appendByte(out, 0xD8);
  appendByte(out, 0xFF);
  appendByte(out, 0xE0); /* APP0, skipped */
  appendByte(out, 0);
  appendByte(out, 16);
  appendText(out, "JFIF");
  for (i = 0; i < 9; i++)
    appendByte(out, i == 0 ? 0 : 1);
  appendByte(out, 0xFF);
  appendByte(out, 0xD0); /* a restart marker, which has no length */
  appendByte(out, 0xFF);
  appendByte(out, frameMarker);
  appendByte(out, 0);
  appendByte(out, 8 + 3 * components);
  appendByte(out, 8);
  appendByte(out, height >> 8);
  appendByte(out, height & 0xFF);
  appendByte(out, width >> 8);
  appendByte(out, width & 0xFF);
  appendByte(out, components);
  for (i = 0; i < 3 * components; i++)
    appendByte(out, i + 1);
  appendByte(out, 0xFF);
  appendByte(out, 0xD9);
}

static void gifImage(Buffer* out, int width, int height, int flags)
{
  appendText(out, "GIF89a");
  append16(out, width);
  append16(out, height);
  appendByte(out, flags);
  appendByte(out, 0);
  appendByte(out, 0);
  appendByte(out, 0x3B);
}

/* The OpusTags packet of a variant: comments, gains, pictures and a binary suffix. */
static void tagsPacket(Buffer* out, int variant, int linkIndex)
{
  Buffer comments[12];
  int count = 0, i;
  char text[160];
  memset(comments, 0, sizeof(comments));
  appendText(out, "OpusTags");
  if (variant == 3)
  {
    append32(out, 0);
    append32(out, 0);
    return;
  }
  sprintf(text, "harness opusfile, link %d", linkIndex);
  append32(out, (unsigned long)strlen(text));
  appendText(out, text);
  sprintf(text, "TITLE=Link %d", linkIndex);
  appendText(&comments[count++], text);
  appendText(&comments[count++], "ARTIST=Someone");
  appendText(&comments[count++], "artist=Someone else");
  if (variant == 1 || variant == 4)
  {
    sprintf(text, "R128_TRACK_GAIN=%d", -1280 + 97 * linkIndex);
    appendText(&comments[count++], text);
    appendText(&comments[count++], "R128_ALBUM_GAIN=+300");
  }
  if (variant == 2)
  {
    Buffer image = {NULL, 0, 0}, block = {NULL, 0, 0};
    pngImage(&image, 32, 32, 8, 6, 0);
    pictureBlock(&block, 1, "image/png", "icon", 0, 0, 0, 0, image.data, image.size);
    appendText(&comments[count], "METADATA_BLOCK_PICTURE=");
    appendBase64(&comments[count++], block.data, block.size);
    release(&image);
    release(&block);
    appendText(&comments[count++], "R128_TRACK_GAIN=not a number");
    appendText(&comments[count++], "R128_TRACK_GAIN=40000");
    appendText(&comments[count++], "NOEQUALSIGN");
  }
  append32(out, (unsigned long)count);
  for (i = 0; i < count; i++)
  {
    append32(out, (unsigned long)comments[i].size);
    append(out, comments[i].data, comments[i].size);
    release(&comments[i]);
  }
  if (variant == 4)
  {
    static const unsigned char suffix[5] = {0x01, 0xFE, 0x00, 0x42, 0x99};
    append(out, suffix, 5);
  }
}

/* The pages ogg makes of a stream, kept one by one (to interleave and damage them). */
typedef struct
{
  Buffer pages[2048];
  int count;
} Pages;

static void takePages(Pages* pages, ogg_stream_state* stream, int flush)
{
  ogg_page page;
  while (flush ? ogg_stream_flush(stream, &page) : ogg_stream_pageout(stream, &page))
  {
    Buffer* buffer;
    if (pages->count == 2048)
      fail("too many pages", pages->count);
    buffer = &pages->pages[pages->count++];
    memset(buffer, 0, sizeof(*buffer));
    append(buffer, page.header, page.header_len);
    append(buffer, page.body, page.body_len);
  }
}

static void releasePages(Pages* pages)
{
  int i;
  for (i = 0; i < pages->count; i++)
    release(&pages->pages[i]);
  pages->count = 0;
}

static void packetIn(ogg_stream_state* stream, unsigned char* data, long bytes, int bos, int eos, long long granule, long long number)
{
  ogg_packet packet;
  packet.packet = data;
  packet.bytes = bytes;
  packet.b_o_s = bos;
  packet.e_o_s = eos;
  packet.granulepos = granule;
  packet.packetno = number;
  if (ogg_stream_packetin(stream, &packet) != 0)
    fail("ogg_stream_packetin", 0);
}

/* A granule position moved by delta, as the stream's 64 bits wrap (opusfile reads them so). */
static long long addGranule(long long granule, long long delta) { return (long long)((unsigned long long)granule + (unsigned long long)delta); }

/* Pages of the packets of at most pageBytes bytes (and 255 segments), whatever the packets' sizes: a packet continues
   across pages, and a page on which none ends has granule -1, as RFC 3533 has it. ogg's own writer ends its pages with
   their packets. */
static void splitPages(Pages* pages, opus_uint32 serial, long sequence, const Buffer* data, const long* sizes,
                       const long long* granules, long count, long pageBytes)
{
  long k = 0, offset = 0, done = 0;
  while (k < count)
  {
    unsigned char lacing[255];
    Buffer* page;
    ogg_page og;
    long body = 0, start = offset + done;
    int segments = 0, flags = done > 0 ? 1 : 0;
    long long granule = -1;
    while (k < count && segments < 255 && body < pageBytes)
    {
      long left = sizes[k] - done;
      int value = left >= 255 ? 255 : (int)left;
      lacing[segments++] = (unsigned char)value;
      body += value;
      done += value;
      if (value < 255)
      {
        granule = granules[k];
        offset += sizes[k];
        done = 0;
        k++;
      }
    }
    if (k == count)
      flags |= 4;
    if (pages->count == 2048)
      fail("too many pages", pages->count);
    page = &pages->pages[pages->count++];
    memset(page, 0, sizeof(*page));
    appendText(page, "OggS");
    appendByte(page, 0);
    appendByte(page, flags);
    append32(page, (unsigned long)((unsigned long long)granule & 0xFFFFFFFFu));
    append32(page, (unsigned long)((unsigned long long)granule >> 32));
    append32(page, serial);
    append32(page, (unsigned long)sequence++);
    append32(page, 0);
    appendByte(page, segments);
    append(page, lacing, segments);
    append(page, data->data + start, body);
    og.header = page->data;
    og.header_len = 27 + segments;
    og.body = page->data + og.header_len;
    og.body_len = body;
    ogg_page_checksum_set(&og);
  }
}

/* Encodes a link into its pages: OpusHead alone on the first, OpusTags ending one, then the audio. */
static void encodeLink(Pages* pages, const Link* link, int linkIndex)
{
  OpusMSEncoder* encoder;
  unsigned char mapping[256];
  unsigned char packet[4000 * MOST_CHANNELS];
  opus_int16 pcm[MOST_FRAME * MOST_CHANNELS];
  float pcmFloat[MOST_FRAME * MOST_CHANNELS];
  Voice voices[MOST_CHANNELS];
  Buffer head = {NULL, 0, 0}, tags = {NULL, 0, 0}, split = {NULL, 0, 0};
  ogg_stream_state stream;
  int streams = 0, coupled = 0, error = 0, coded = link->channels - (link->silent ? 1 : 0), c;
  opus_int32 lookahead = 0;
  long preSkip, packets, k, i;
  long* sizes;
  long long endOffset, number = 0;
  long long* granules;
  if (link->family == 1 && !link->silent)
    encoder = opus_multistream_surround_encoder_create(48000, coded, 1, &streams, &coupled, mapping, link->application, &error);
  else
  {
    /* (the coupled pairs first, then a stream for each other channel) */
    coupled = coded / 2;
    streams = coded - coupled;
    for (c = 0; c < coded; c++)
      mapping[c] = (unsigned char)c;
    encoder = opus_multistream_encoder_create(48000, coded, streams, coupled, mapping, link->application, &error);
  }
  if (encoder == NULL || error != OPUS_OK)
    fail("opus_multistream_encoder_create", error);
  if (link->silent)
    mapping[coded] = 255;
  opus_multistream_encoder_ctl(encoder, OPUS_SET_BITRATE_REQUEST, (opus_int32)link->bitrate);
  opus_multistream_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD_REQUEST, &lookahead);
  preSkip = link->noAudio ? link->preSkipExtra : lookahead + link->preSkipExtra;
  appendText(&head, "OpusHead");
  appendByte(&head, link->version);
  appendByte(&head, link->channels);
  append16(&head, (int)preSkip);
  append32(&head, link->inputRate);
  append16(&head, link->outputGain & 0xFFFF);
  appendByte(&head, link->family);
  if (link->family != 0)
  {
    appendByte(&head, streams);
    appendByte(&head, coupled);
    append(&head, mapping, link->channels);
  }
  tagsPacket(&tags, link->tags, linkIndex);
  if (ogg_stream_init(&stream, (int)link->serial) != 0)
    fail("ogg_stream_init", 0);
  packetIn(&stream, head.data, head.size, 1, 0, 0, number++);
  takePages(pages, &stream, 1);
  packetIn(&stream, tags.data, tags.size, 0, link->noAudio, 0, number++);
  takePages(pages, &stream, !link->tagsShare);
  release(&head);
  release(&tags);
  if (link->noAudio)
  {
    ogg_stream_clear(&stream);
    opus_multistream_encoder_destroy(encoder);
    return;
  }
  for (c = 0; c < coded; c++)
    startVoice(&voices[c], link->kind >= 0 ? link->kind : (int)((c * 3 + linkIndex + 1) % 8));
  packets = (lookahead + link->samples + link->frameSize - 1) / link->frameSize;
  if (packets < 1)
    packets = 1;
  endOffset = preSkip + link->samples - link->trim;
  if (endOffset > packets * (long long)link->frameSize)
    endOffset = packets * (long long)link->frameSize;
  sizes = (long*)malloc(sizeof(long) * (size_t)packets);
  granules = (long long*)malloc(sizeof(long long) * (size_t)packets);
  if (sizes == NULL || granules == NULL)
    fail("malloc", 0);
  for (k = 0; k < packets; k++)
  {
    int bytes;
    long long granule = addGranule(link->granuleStart, (k + 1) * (long long)link->frameSize);
    for (i = 0; i < link->frameSize; i++)
      for (c = 0; c < coded; c++)
      {
        long at = k * link->frameSize + i;
        long value = at < link->samples && at >= link->silentUntil ? voiceSample(&voices[c]) : 0;
        pcm[i * coded + c] = (opus_int16)value;
        pcmFloat[i * coded + c] = (float)value / 32768.0f;
      }
    if (link->floatInput)
      bytes = opus_multistream_encode_float(encoder, pcmFloat, link->frameSize, packet, (opus_int32)sizeof(packet));
    else
      bytes = opus_multistream_encode(encoder, pcm, link->frameSize, packet, (opus_int32)sizeof(packet));
    if (bytes < 0)
      fail("opus_multistream_encode", bytes);
    if (k == packets - 1)
      granule = addGranule(link->granuleStart, endOffset + link->finalJump);
    sizes[k] = bytes;
    granules[k] = granule;
    if (link->pageBytes > 0)
      append(&split, packet, bytes);
    else
    {
      packetIn(&stream, packet, bytes, 0, k == packets - 1, granule, number++);
      if (link->flushEvery > 0 && (k + 1) % link->flushEvery == 0)
        takePages(pages, &stream, 1);
      else
        takePages(pages, &stream, 0);
    }
  }
  if (link->pageBytes > 0)
    splitPages(pages, link->serial, stream.pageno, &split, sizes, granules, packets, link->pageBytes);
  else
    takePages(pages, &stream, 1);
  release(&split);
  free(sizes);
  free(granules);
  ogg_stream_clear(&stream);
  opus_multistream_encoder_destroy(encoder);
}

static void joinPages(Buffer* out, Pages* pages)
{
  int i;
  for (i = 0; i < pages->count; i++)
    append(out, pages->pages[i].data, pages->pages[i].size);
}

/* A stream of another codec beside the Opus one, in the same link: its pages after the Opus BOS page. */
static void otherStream(Pages* pages, opus_uint32 serial, int packets)
{
  ogg_stream_state stream;
  unsigned char data[300];
  int k, i;
  ogg_stream_init(&stream, (int)serial);
  memcpy(data, "\x80theora", 7);
  for (i = 7; i < 42; i++)
    data[i] = (unsigned char)i;
  packetIn(&stream, data, 42, 1, 0, 0, 0);
  takePages(pages, &stream, 1);
  for (k = 0; k < packets; k++)
  {
    for (i = 0; i < 300; i++)
      data[i] = (unsigned char)(nextRandom() & 0x7F);
    packetIn(&stream, data, 100 + (long)below(200), 0, k == packets - 1, k + 1, k + 1);
    takePages(pages, &stream, 1);
  }
  ogg_stream_clear(&stream);
}

/* The files the harness reads. */
#define FILES 48
static Buffer files[FILES];
static const char* fileNames[FILES];
static int fileCount;

static Buffer* newFile(const char* name)
{
  if (fileCount == FILES)
    fail("too many files", fileCount);
  fileNames[fileCount] = name;
  memset(&files[fileCount], 0, sizeof(Buffer));
  return &files[fileCount++];
}

static void singleLink(const char* name, const Link* link)
{
  Pages pages;
  pages.count = 0;
  encodeLink(&pages, link, 0);
  joinPages(newFile(name), &pages);
  releasePages(&pages);
}

/* The offsets of a stream's pages (the capture pattern, its header's segment table). */
static int pageOffsets(const Buffer* file, long* offsets, int most)
{
  long at = 0;
  int count = 0;
  while (at + 27 <= file->size && count < most)
  {
    int segments = file->data[at + 26], i;
    long length = 27 + segments;
    if (memcmp(file->data + at, "OggS", 4) != 0 || at + length > file->size)
      break;
    for (i = 0; i < segments; i++)
      length += file->data[at + 27 + i];
    offsets[count++] = at;
    at += length;
  }
  return count;
}

static void copyFile(Buffer* to, const Buffer* from, long length) { append(to, from->data, length < from->size ? length : from->size); }

/* Flips a bit of the body of the page at offset, then makes its checksum again, or not. */
static void flipBit(Buffer* file, long offset, int checksum)
{
  ogg_page page;
  int segments = file->data[offset + 26], i;
  long body = 0;
  for (i = 0; i < segments; i++)
    body += file->data[offset + 27 + i];
  if (body == 0)
    return;
  page.header = file->data + offset;
  page.header_len = 27 + segments;
  page.body = file->data + offset + page.header_len;
  page.body_len = body;
  page.body[below((unsigned int)body)] ^= (unsigned char)(1 << below(8));
  if (checksum)
    ogg_page_checksum_set(&page);
}

static void makeFiles(void)
{
  Link link, second, third;
  Pages pages;
  Buffer* file;
  long offsets[4096];
  int count, i, base, longFile;
  static const int BIG_CHANNELS[5] = {2, 1, 6, 2, 1};
  static const opus_int32 BIG_BITRATES[5] = {320000, 256000, 384000, 320000, 256000};
  /* one link of each channel count, family 1 for more than two, and family 1's silent channel */
  defaultLink(&link, 1, 0x1001);
  singleLink("mono", &link);
  defaultLink(&link, 2, 0x1002);
  link.samples = 61237;
  link.outputGain = 512;
  link.tags = 1;
  link.flushEvery = 4; /* (16 pages of sound, which the broken files below lose, repeat, swap and damage) */
  singleLink("stereo", &link);
  defaultLink(&link, 6, 0x1006);
  link.samples = 30000;
  singleLink("5.1", &link);
  defaultLink(&link, 8, 0x1008);
  link.samples = 12000;
  link.frameSize = 480;
  singleLink("7.1", &link);
  defaultLink(&link, 3, 0x1003);
  link.silent = 1;
  link.family = 1;
  link.frameSize = 1920;
  link.tags = 2;
  singleLink("silent channel", &link);
  defaultLink(&link, 2, 0x1102);
  link.family = 1; /* (family 1 for two channels) */
  link.frameSize = 2880;
  link.floatInput = 1;
  singleLink("stereo family 1", &link);
  /* frame sizes, applications, bitrates, page shapes */
  defaultLink(&link, 1, 0x2001);
  link.frameSize = 120;
  link.samples = 9000;
  link.application = OPUS_APPLICATION_RESTRICTED_LOWDELAY;
  link.flushEvery = 1;
  singleLink("2.5 ms frames", &link);
  defaultLink(&link, 2, 0x2002);
  link.frameSize = 240;
  link.application = OPUS_APPLICATION_VOIP;
  link.bitrate = 8000;
  link.flushEvery = 7;
  link.kind = 4;
  singleLink("voip", &link);
  /* (in pages of 300 bytes: its packets continue across pages, and pages on which none ends have granule -1) */
  defaultLink(&link, 2, 0x2003);
  link.samples = 200000;
  link.bitrate = 256000;
  link.kind = 3;
  link.pageBytes = 300;
  longFile = fileCount;
  singleLink("long", &link);
  /* pre-skip, start granule, trims, gains, versions, rates */
  defaultLink(&link, 2, 0x3001);
  link.preSkipExtra = 3000;
  link.trim = 500;
  link.outputGain = -2000;
  link.inputRate = 44100;
  link.version = 15;
  link.tags = 4;
  singleLink("skip and trim", &link);
  defaultLink(&link, 1, 0x3002);
  link.granuleStart = 1000000;
  link.samples = 30000;
  singleLink("late start", &link);
  defaultLink(&link, 2, 0x3003);
  link.samples = 300;
  link.trim = 100;
  singleLink("one packet", &link);
  defaultLink(&link, 1, 0x3004);
  link.tags = 3;
  link.kind = 0;
  singleLink("silence", &link);
  defaultLink(&link, 2, 0x3005);
  link.kind = 6;
  link.outputGain = 3000;
  singleLink("loud", &link);
  /* seconds of silence, then seconds of noise at a high rate: a seek's first guess by time lands far from its page */
  defaultLink(&link, 2, 0x2004);
  link.samples = 576000;
  link.silentUntil = 288000;
  link.bitrate = 320000;
  link.kind = 3;
  singleLink("uneven", &link);
  /* granule positions that pass 2^63 - 1 and go on from -2^63, and timestamps the specification forbids: a first page's
     granule smaller than its packets' samples, an end trim of more samples than the pre-skip leaves, a last granule far
     beyond the sound, and two such links whose lengths add up beyond 2^63 - 1 */
  defaultLink(&link, 2, 0x3006);
  link.granuleStart = 0x7FFFFFFFFFFFFFFFll - 12000;
  link.flushEvery = 2;
  singleLink("granules wrap", &link);
  defaultLink(&link, 1, 0x3007);
  link.granuleStart = -1500;
  link.flushEvery = 4;
  singleLink("early granule", &link);
  defaultLink(&link, 1, 0x3008);
  link.samples = 300;
  link.trim = 600;
  singleLink("trimmed too far", &link);
  defaultLink(&link, 2, 0x3009);
  link.finalJump = 1000000000;
  singleLink("granule jump", &link);
  file = newFile("granule jumps beyond 2^63");
  pages.count = 0;
  for (i = 0; i < 2; i++)
  {
    defaultLink(&link, 1, 0x300Au + (opus_uint32)i);
    link.samples = 5000;
    link.finalJump = 0x5000000000000000ll;
    link.flushEvery = 2; /* (the first page's granule is the link's start: its last is another page's) */
    encodeLink(&pages, &link, i);
  }
  joinPages(file, &pages);
  releasePages(&pages);
  /* chained links, of other channel counts and gains */
  file = newFile("chained");
  pages.count = 0;
  defaultLink(&link, 1, 0x4001);
  link.samples = 20000;
  encodeLink(&pages, &link, 0);
  defaultLink(&second, 2, 0x4002);
  second.samples = 33333;
  second.tags = 1;
  second.outputGain = -700;
  encodeLink(&pages, &second, 1);
  defaultLink(&third, 6, 0x4003);
  third.samples = 15000;
  third.tags = 4;
  encodeLink(&pages, &third, 2);
  defaultLink(&link, 1, 0x4004);
  link.samples = 5000;
  link.frameSize = 480;
  encodeLink(&pages, &link, 3);
  joinPages(file, &pages);
  releasePages(&pages);
  /* a long chain of short links */
  file = newFile("many links");
  pages.count = 0;
  for (i = 0; i < 12; i++)
  {
    defaultLink(&link, 1 + i % 2, 0x5000u + (opus_uint32)i);
    link.samples = 2000 + 731 * i;
    link.frameSize = i % 3 == 0 ? 960 : 480;
    link.tags = i % 5;
    encodeLink(&pages, &link, i);
  }
  joinPages(file, &pages);
  releasePages(&pages);
  /* a chain of links longer than opusfile's chunk (64 KB), which it finds by bisection, one in pages of 500 bytes */
  file = newFile("big chain");
  pages.count = 0;
  for (i = 0; i < 5; i++)
  {
    defaultLink(&link, BIG_CHANNELS[i], 0x9000u + (opus_uint32)i);
    link.samples = 110000 + 23000 * i;
    link.bitrate = BIG_BITRATES[i];
    link.pageBytes = i == 3 ? 500 : 0;
    link.tags = i % 5;
    encodeLink(&pages, &link, i);
  }
  joinPages(file, &pages);
  releasePages(&pages);
  /* links of headers alone (first, between and last), and one whose pre-skip asks for samples it has none of */
  file = newFile("empty links");
  pages.count = 0;
  for (i = 0; i < 5; i++)
  {
    defaultLink(&link, 1 + (i == 0 || i >= 3), 0xA001u + (opus_uint32)i);
    link.noAudio = i % 2 == 0;
    link.samples = i == 1 ? 10000 : 8000;
    encodeLink(&pages, &link, i);
  }
  joinPages(file, &pages);
  releasePages(&pages);
  file = newFile("empty link with a pre-skip");
  pages.count = 0;
  for (i = 0; i < 3; i++)
  {
    defaultLink(&link, 1, 0xA101u + (opus_uint32)i);
    link.noAudio = i == 1;
    link.preSkipExtra = i == 1 ? 312 : 0;
    link.samples = 10000 - 5000 * (i / 2);
    encodeLink(&pages, &link, i);
  }
  joinPages(file, &pages);
  releasePages(&pages);
  /* another codec's stream beside the Opus one: its BOS page after Opus's, its pages between */
  file = newFile("multiplexed");
  {
    Pages opus, other;
    int a = 0, b = 0;
    opus.count = 0;
    other.count = 0;
    defaultLink(&link, 2, 0x6001);
    link.samples = 40000;
    link.flushEvery = 3;
    encodeLink(&opus, &link, 0);
    otherStream(&other, 0x6002, 12);
    append(file, opus.pages[a].data, opus.pages[a].size);
    a++;
    /* (its BOS page, and one more before OpusTags) */
    for (; b < 2; b++)
      append(file, other.pages[b].data, other.pages[b].size);
    while (a < opus.count || b < other.count)
    {
      if (a < opus.count)
      {
        append(file, opus.pages[a].data, opus.pages[a].size);
        a++;
      }
      if (b < other.count && (a % 2 == 0 || a >= opus.count))
      {
        append(file, other.pages[b].data, other.pages[b].size);
        b++;
      }
    }
    releasePages(&opus);
    releasePages(&other);
  }
  /* (and going on for more than opusfile's chunk after the Opus stream's end, so that it looks back further for its last
     page) */
  file = newFile("multiplexed, long tail");
  {
    Pages opus, other;
    opus.count = 0;
    other.count = 0;
    defaultLink(&link, 1, 0x6101);
    link.samples = 20000;
    encodeLink(&opus, &link, 0);
    otherStream(&other, 0x6102, 600);
    append(file, opus.pages[0].data, opus.pages[0].size);
    append(file, other.pages[0].data, other.pages[0].size);
    for (i = 1; i < opus.count; i++)
      append(file, opus.pages[i].data, opus.pages[i].size);
    for (i = 1; i < other.count; i++)
      append(file, other.pages[i].data, other.pages[i].size);
    releasePages(&opus);
    releasePages(&other);
  }
  /* broken files: cut, a bit flipped, a page lost, a page twice, pages swapped, granules backwards */
  base = 1; /* (the stereo file) */
  count = pageOffsets(&files[base], offsets, 4096);
  file = newFile("cut");
  copyFile(file, &files[base], files[base].size * 2 / 3 + 17);
  file = newFile("cut in the header");
  copyFile(file, &files[base], 40);
  /* (bits flipped in the sound's packets, each page's checksum made again; then flipped where they stay wrong, which loses
     their pages) */
  file = newFile("flipped bits");
  copyFile(file, &files[base], files[base].size);
  for (i = 2; i < count; i += 2)
    flipBit(file, offsets[i], 1);
  file = newFile("bad checksums");
  copyFile(file, &files[base], files[base].size);
  for (i = 5; i < count; i += 4)
    flipBit(file, offsets[i], 0);
  file = newFile("lost page");
  append(file, files[base].data, offsets[count / 2]);
  append(file, files[base].data + offsets[count / 2 + 1], files[base].size - offsets[count / 2 + 1]);
  file = newFile("page twice");
  append(file, files[base].data, offsets[count / 2 + 1]);
  append(file, files[base].data + offsets[count / 2], files[base].size - offsets[count / 2]);
  file = newFile("pages swapped");
  append(file, files[base].data, offsets[3]);
  append(file, files[base].data + offsets[4], offsets[5] - offsets[4]);
  append(file, files[base].data + offsets[3], offsets[4] - offsets[3]);
  append(file, files[base].data + offsets[5], files[base].size - offsets[5]);
  file = newFile("garbage before");
  for (i = 0; i < 5000; i++)
    appendByte(file, (int)(nextRandom() & 0xFF));
  append(file, files[base].data, files[base].size);
  file = newFile("garbage");
  for (i = 0; i < 70000; i++)
    appendByte(file, (int)(nextRandom() & 0xFF));
  /* the long file cut after a page on which no packet ends, beyond its middle */
  count = pageOffsets(&files[longFile], offsets, 4096);
  for (i = count / 2; i + 2 < count; i++)
    if (memcmp(files[longFile].data + offsets[i] + 6, "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 8) == 0)
      break;
  file = newFile("cut after a page without a granule");
  copyFile(file, &files[longFile], offsets[i + 1] + 11);
  file = newFile("empty");
  /* (a chain whose second link is broken: its OpusHead's version 16) */
  file = newFile("bad second link");
  pages.count = 0;
  defaultLink(&link, 2, 0x7001);
  link.samples = 10000;
  encodeLink(&pages, &link, 0);
  defaultLink(&link, 2, 0x7002);
  link.samples = 10000;
  link.version = 16;
  encodeLink(&pages, &link, 1);
  defaultLink(&link, 1, 0x7003);
  link.samples = 10000;
  encodeLink(&pages, &link, 2);
  joinPages(file, &pages);
  releasePages(&pages);
  file = newFile("family 255");
  pages.count = 0;
  defaultLink(&link, 3, 0x7004);
  link.family = 255;
  encodeLink(&pages, &link, 0);
  joinPages(file, &pages);
  releasePages(&pages);
  /* OpusTags missing before the next link, and on a page with the sound */
  file = newFile("tags missing before the next link");
  {
    Pages opus, other;
    opus.count = 0;
    other.count = 0;
    defaultLink(&link, 2, 0x7101);
    encodeLink(&opus, &link, 0);
    otherStream(&other, 0x7102, 3);
    append(file, opus.pages[0].data, opus.pages[0].size);
    append(file, other.pages[0].data, other.pages[0].size);
    append(file, other.pages[1].data, other.pages[1].size);
    releasePages(&opus);
    defaultLink(&link, 1, 0x7103);
    encodeLink(&opus, &link, 1);
    joinPages(file, &opus);
    releasePages(&opus);
    releasePages(&other);
  }
  defaultLink(&link, 2, 0x7104);
  link.tagsShare = 1;
  singleLink("sound on the tags page", &link);
  file = newFile("tags missing");
  pages.count = 0;
  defaultLink(&link, 2, 0x7005);
  encodeLink(&pages, &link, 0);
  append(file, pages.pages[0].data, pages.pages[0].size);
  for (i = 2; i < pages.count; i++)
    append(file, pages.pages[i].data, pages.pages[i].size);
  releasePages(&pages);
}

/* A file in memory, read through callbacks: seeking or not, in reads of at most chunk bytes. */
typedef struct
{
  const unsigned char* data;
  long size;
  long position;
  int chunk;
  int closes;
  int reads;
} Reader;

static int readerRead(void* stream, unsigned char* ptr, int nbytes)
{
  Reader* reader = (Reader*)stream;
  long left = reader->size - reader->position;
  long n = nbytes < left ? nbytes : left;
  reader->reads++;
  if (reader->chunk > 0 && n > reader->chunk)
    n = reader->chunk;
  if (n > 0)
    memcpy(ptr, reader->data + reader->position, (size_t)n);
  reader->position += n;
  return (int)n;
}

static int readerSeek(void* stream, opus_int64 offset, int whence)
{
  Reader* reader = (Reader*)stream;
  opus_int64 position;
  switch (whence)
  {
  case SEEK_SET:
    position = offset;
    break;
  case SEEK_CUR:
    position = reader->position + offset;
    break;
  case SEEK_END:
    position = reader->size + offset;
    break;
  default:
    return -1;
  }
  if (position < 0 || position > reader->size)
    return -1;
  reader->position = (long)position;
  return 0;
}

static opus_int64 readerTell(void* stream) { return ((Reader*)stream)->position; }

static int readerClose(void* stream)
{
  ((Reader*)stream)->closes++;
  return 0;
}

static const OpusFileCallbacks seekingCallbacks = {readerRead, readerSeek, readerTell, readerClose};
static const OpusFileCallbacks streamCallbacks = {readerRead, NULL, NULL, readerClose};

/* Opens file f as mode says: 0 op_open_memory, 1 seeking callbacks, 2 a stream, 3 a stream in small reads,
   4 seeking callbacks in small reads, 5 seeking after initial data, 6 tested first (op_test_callbacks), 7 op_test_memory
   then op_test_open, 8 op_mem_stream_create, 9 a stream after initial data. */
static OggOpusFile* openFile(int f, int mode, Reader* reader, int* error)
{
  OggOpusFile* file;
  OpusFileCallbacks callbacks;
  void* memory;
  long initial;
  memset(reader, 0, sizeof(*reader));
  reader->data = files[f].data;
  reader->size = files[f].size;
  *error = 0;
  switch (mode)
  {
  case 0:
    return op_open_memory(files[f].data, (size_t)files[f].size, error);
  case 1:
    return op_open_callbacks(reader, &seekingCallbacks, NULL, 0, error);
  case 2:
    return op_open_callbacks(reader, &streamCallbacks, NULL, 0, error);
  case 3:
    reader->chunk = 1 + (int)below(37);
    return op_open_callbacks(reader, &streamCallbacks, NULL, 0, error);
  case 4:
    reader->chunk = 1 + (int)below(300);
    return op_open_callbacks(reader, &seekingCallbacks, NULL, 0, error);
  case 5:
  case 9:
    initial = files[f].size < 200 ? files[f].size : 57 + (long)below(140);
    reader->position = initial;
    return op_open_callbacks(reader, mode == 5 ? &seekingCallbacks : &streamCallbacks, files[f].data, (size_t)initial, error);
  case 6:
    file = op_test_callbacks(reader, &seekingCallbacks, NULL, 0, error);
    if (file == NULL)
      return NULL;
    *error = op_test_open(file);
    if (*error < 0)
    {
      op_free(file);
      return NULL;
    }
    return file;
  case 7:
    /* (where op_test_open fails, opusfile closes no stream, and op_test_memory's is not the caller's to close: 24
       bytes leaked, opusfile's) */
    file = op_test_memory(files[f].data, (size_t)files[f].size, error);
    if (file == NULL)
      return NULL;
    *error = op_test_open(file);
    if (*error < 0)
    {
      op_free(file);
      return NULL;
    }
    return file;
  default:
    memory = op_mem_stream_create(&callbacks, files[f].data, (size_t)files[f].size);
    if (memory == NULL)
    {
      *error = -1000;
      return NULL;
    }
    file = op_open_callbacks(memory, &callbacks, NULL, 0, error);
    if (file == NULL)
      callbacks.close(memory);
    return file;
  }
}

static unsigned long long hashHead(unsigned long long hash, const OpusHead* head)
{
  int c;
  if (head == NULL)
    return hashValue(hash, -1);
  hash = hashValue(hash, head->version);
  hash = hashValue(hash, head->channel_count);
  hash = hashValue(hash, head->pre_skip);
  hash = hashValue(hash, head->input_sample_rate);
  hash = hashValue(hash, head->output_gain);
  hash = hashValue(hash, head->mapping_family);
  hash = hashValue(hash, head->stream_count);
  hash = hashValue(hash, head->coupled_count);
  for (c = 0; c < head->channel_count; c++)
    hash = hashValue(hash, head->mapping[c]);
  return hash;
}

static unsigned long long hashTags(unsigned long long hash, const OpusTags* tags)
{
  int i, length = 0;
  const unsigned char* suffix;
  if (tags == NULL)
    return hashValue(hash, -1);
  hash = hashText(hash, tags->vendor);
  hash = hashValue(hash, tags->comments);
  for (i = 0; i < tags->comments; i++)
  {
    hash = hashValue(hash, tags->comment_lengths[i]);
    hash = hashBytes(hash, tags->user_comments[i], tags->comment_lengths[i]);
  }
  suffix = opus_tags_get_binary_suffix(tags, &length);
  hash = hashValue(hash, length);
  if (suffix != NULL)
    hash = hashBytes(hash, suffix, length);
  return hash;
}

/* What the file says of itself and of each link. */
static void describe(OggOpusFile* file)
{
  int links = op_link_count(file), li;
  printf("  seekable %d, links %d, pcm %lld, raw %lld, bitrate %ld, current %d\n", op_seekable(file), links,
         (long long)op_pcm_total(file, -1), (long long)op_raw_total(file, -1), (long)op_bitrate(file, -1), op_current_link(file));
  for (li = 0; li < links && li < 4; li++)
  {
    const OpusTags* tags = op_tags(file, li);
    int track = 0, album = 0, trackFound = -9, albumFound = -9;
    if (tags != NULL)
    {
      trackFound = opus_tags_get_track_gain(tags, &track);
      albumFound = opus_tags_get_album_gain(tags, &album);
    }
    printf("  link %d: serial %lx, channels %d, pcm %lld, raw %lld, bitrate %ld, head %016llx, tags %016llx, gains %d %d %d %d\n", li,
           (unsigned long)op_serialno(file, li), op_channel_count(file, li), (long long)op_pcm_total(file, li),
           (long long)op_raw_total(file, li), (long)op_bitrate(file, li), hashHead(FNV_START, op_head(file, li)),
           hashTags(FNV_START, tags), trackFound, track, albumFound, album);
  }
  if (links > 4)
  {
    unsigned long long hash = FNV_START;
    for (li = 4; li < links; li++)
    {
      hash = hashValue(hash, (long long)op_serialno(file, li));
      hash = hashValue(hash, op_channel_count(file, li));
      hash = hashValue(hash, (long long)op_pcm_total(file, li));
      hash = hashValue(hash, (long long)op_raw_total(file, li));
      hash = hashHead(hash, op_head(file, li));
      hash = hashTags(hash, op_tags(file, li));
    }
    printf("  links 4 to %d: %016llx\n", links - 1, hash);
  }
}

static opus_int16 shorts[READ_VALUES];
static float floats[READ_VALUES];

/* One read by method (0 op_read, 1 op_read_float, 2 op_read_stereo, 3 op_read_float_stereo) of at most values
   values: the samples read, or the error; their values hashed. */
static int readOnce(OggOpusFile* file, int method, int values, int* li, unsigned long long* hash)
{
  int n, channels;
  *li = -1;
  switch (method)
  {
  case 0:
    n = op_read(file, shorts, values, li);
    break;
  case 1:
    n = op_read_float(file, floats, values, li);
    break;
  case 2:
    n = op_read_stereo(file, shorts, values);
    break;
  default:
    n = op_read_float_stereo(file, floats, values);
    break;
  }
  if (n <= 0)
  {
    *hash = hashValue(*hash, n);
    return n;
  }
  channels = 2;
  if (method < 2)
    channels = op_head(file, *li)->channel_count;
  if (method == 0 || method == 2)
    *hash = hashBytes(*hash, shorts, (long)n * channels * (long)sizeof(opus_int16));
  else
    *hash = hashBytes(*hash, floats, (long)n * channels * (long)sizeof(float));
  return n;
}

/* Reads to the end (or to an error, or to most samples): what came, hashed. */
static void readAll(OggOpusFile* file, int method, int values, long long most, const char* what)
{
  unsigned long long hash = FNV_START, rates = FNV_START;
  long long total = 0;
  int holes = 0, error = 0, links = 0, last = -2, reads = 0;
  for (;;)
  {
    int li, n = readOnce(file, method, values, &li, &hash);
    reads++;
    if (n == OP_HOLE)
    {
      holes++;
      if (holes > 100)
        break;
      continue;
    }
    if (n < 0)
    {
      error = n;
      break;
    }
    if (n == 0)
      break;
    if (li != last)
    {
      links++;
      last = li;
    }
    total += n;
    if (reads % 7 == 0)
      rates = hashValue(rates, (long long)op_bitrate_instant(file));
    if (total >= most)
      break;
  }
  printf("  %s: %lld samples in %d reads, holes %d, error %d, links %d, %016llx, tell %lld %lld, rates %016llx\n", what, total, reads,
         holes, error, links, hash, (long long)op_pcm_tell(file), (long long)op_raw_tell(file), rates);
}

static const char* const METHODS[4] = {"op_read", "op_read_float", "op_read_stereo", "op_read_float_stereo"};

/* Every file through every opener, read whole by each method. */
static void readFiles(void)
{
  int f, mode;
  for (f = 0; f < fileCount; f++)
  {
    printf("%s: %ld bytes\n", fileNames[f], files[f].size);
    for (mode = 0; mode < 10; mode++)
    {
      Reader reader;
      int error = 0, method = (mode + f) % 4, values;
      OggOpusFile* file = openFile(f, mode, &reader, &error);
      char what[64];
      if (file == NULL)
      {
        printf("  mode %d: no file, error %d\n", mode, error);
        continue;
      }
      if (mode == 0 || mode == 2 || mode == 6)
        describe(file);
      values = method >= 2 ? 2 : MOST_CHANNELS;
      values *= mode % 3 == 0 ? 5760 : mode % 3 == 1 ? 1 + (int)below(1000) : 120;
      if (values > READ_VALUES)
        values = READ_VALUES;
      sprintf(what, "mode %d, %s of %d", mode, METHODS[method], values);
      readAll(file, method, values, 1000000000, what);
      op_free(file);
      if (reader.closes != (mode == 0 || mode == 7 || mode == 8 ? 0 : 1))
        printf("  mode %d: closed %d times\n", mode, reader.closes);
    }
  }
}

/* Seeks by sample and by byte in the seekable files, each followed by a read. */
static void seeks(void)
{
  int f, s;
  for (f = 0; f < fileCount; f++)
  {
    Reader reader;
    int error = 0;
    unsigned long long hash = FNV_START;
    OggOpusFile* file = openFile(f, f % 2 ? 1 : 0, &reader, &error);
    long long total;
    opus_int64 raw;
    if (file == NULL || !op_seekable(file))
    {
      if (file != NULL)
        op_free(file);
      continue;
    }
    total = (long long)op_pcm_total(file, -1);
    raw = op_raw_total(file, -1);
    for (s = 0; s < 24; s++)
    {
      int ret, li, n, method = s % 4;
      long long target;
      if (s % 3 == 2)
      {
        opus_int64 offset = s == 2 ? 0 : s == 5 ? raw : (opus_int64)(nextRandom() % (unsigned long long)(raw + 1));
        ret = op_raw_seek(file, offset);
        hash = hashValue(hash, (long long)offset);
      }
      else
      {
        target = s == 0 ? 0 : s == 1 ? total : s == 3 ? total - 1 : s == 4 ? total + 5 : s == 6 ? -1
                                                                                         : (long long)(nextRandom() % (unsigned long long)(total + 1));
        ret = op_pcm_seek(file, (ogg_int64_t)target);
        hash = hashValue(hash, target);
      }
      hash = hashValue(hash, ret);
      hash = hashValue(hash, (long long)op_pcm_tell(file));
      hash = hashValue(hash, (long long)op_raw_tell(file));
      hash = hashValue(hash, op_current_link(file));
      n = readOnce(file, method, method >= 2 ? 2 * 960 : MOST_CHANNELS * (1 + (int)below(2000)), &li, &hash);
      hash = hashValue(hash, n);
      hash = hashValue(hash, li);
      hash = hashValue(hash, (long long)op_pcm_tell(file));
    }
    printf("%s seeks: pcm %lld, raw %lld, %016llx\n", fileNames[f], total, (long long)raw, hash);
    /* then a read across the whole file after a seek into its middle */
    op_pcm_seek(file, (ogg_int64_t)(total / 2));
    readAll(file, f % 4, 4096, 1000000000, "after a seek to the middle");
    op_free(file);
  }
}

/* Gains, dither and the decode callback, on a chain and on the stereo file. */
typedef struct
{
  int calls;
  int mode;
  unsigned long long hash;
} Callback;

static int decodeCallback(void* context, OpusMSDecoder* decoder, void* pcm, const ogg_packet* packet, int samples, int channels,
                          int format, int li)
{
  Callback* callback = (Callback*)context;
  int ret;
  callback->calls++;
  callback->hash = hashValue(callback->hash, samples);
  callback->hash = hashValue(callback->hash, channels);
  callback->hash = hashValue(callback->hash, format);
  callback->hash = hashValue(callback->hash, li);
  callback->hash = hashValue(callback->hash, packet->bytes);
  callback->hash = hashValue(callback->hash, (long long)packet->granulepos);
  callback->hash = hashValue(callback->hash, packet->e_o_s);
  if (callback->mode == 0 || callback->calls % 3 == 0)
    return OP_DEC_USE_DEFAULT;
  if (format == OP_DEC_FORMAT_FLOAT)
    ret = opus_multistream_decode_float(decoder, packet->packet, (opus_int32)packet->bytes, (float*)pcm, samples, 0);
  else
    ret = opus_multistream_decode(decoder, packet->packet, (opus_int32)packet->bytes, (opus_int16*)pcm, samples, 0);
  callback->hash = hashValue(callback->hash, ret);
  if (ret < 0)
    return OP_EBADPACKET;
  return ret == samples ? 0 : OP_EBADPACKET;
}

static int findFile(const char* name)
{
  int f;
  for (f = 0; f < fileCount; f++)
    if (strcmp(fileNames[f], name) == 0)
      return f;
  fail(name, -1);
  return 0;
}

static void settings(void)
{
  static const int GAINS[5] = {OP_HEADER_GAIN, OP_ALBUM_GAIN, OP_TRACK_GAIN, OP_ABSOLUTE_GAIN, 77};
  static const long OFFSETS[6] = {0, 256, -3000, 98303, -200000, 40000};
  const char* names[3] = {"chained", "stereo", "loud"};
  int n, g, o;
  for (n = 0; n < 3; n++)
  {
    int f = findFile(names[n]);
    for (g = 0; g < 5; g++)
      for (o = 0; o < 6; o += (g == 4 ? 6 : 1))
      {
        Reader reader;
        int error = 0, ret;
        char what[96];
        OggOpusFile* file = openFile(f, 0, &reader, &error);
        if (file == NULL)
          fail("open", error);
        ret = op_set_gain_offset(file, GAINS[g], (opus_int32)OFFSETS[o]);
        if (o % 2)
          op_set_dither_enabled(file, 0);
        sprintf(what, "%s, gain %d %ld (%d), dither %d", names[n], GAINS[g], OFFSETS[o], ret, o % 2 == 0);
        readAll(file, (g + o) % 4, 5760 * 2, 100000, what);
        op_free(file);
      }
    for (o = 0; o < 2; o++)
    {
      Reader reader;
      int error = 0;
      Callback callback;
      char what[64];
      OggOpusFile* file = openFile(f, 1, &reader, &error);
      if (file == NULL)
        fail("open", error);
      callback.calls = 0;
      callback.mode = o;
      callback.hash = FNV_START;
      op_set_decode_callback(file, decodeCallback, &callback);
      sprintf(what, "%s, decode callback %d", names[n], o);
      readAll(file, o, 5760 * MOST_CHANNELS, 1000000000, what);
      printf("    callback: %d calls, %016llx\n", callback.calls, callback.hash);
      op_free(file);
    }
  }
}

/* The tags' functions on tags made here, and opus_tags_parse on packets whole, cut and spoilt. */
static void tagsFunctions(void)
{
  OpusTags tags, copy;
  Buffer packet = {NULL, 0, 0};
  unsigned long long hash = FNV_START;
  static const unsigned char suffix[4] = {0x03, 0x00, 0xFF, 0x10};
  int gain = 0, ret, i, length = 0;
  long cut;
  opus_tags_init(&tags);
  /* (opus_tags_init leaves the vendor null, which opus_tags_copy does not take: parsed tags always have one) */
  tags.vendor = (char*)malloc(sizeof "harness");
  memcpy(tags.vendor, "harness", sizeof "harness");
  printf("tags: add %d", opus_tags_add(&tags, "ARTIST", "Someone"));
  printf(" %d", opus_tags_add(&tags, "artist", "Someone else"));
  printf(" %d", opus_tags_add_comment(&tags, "TITLE=A title"));
  printf(" %d", opus_tags_add_comment(&tags, "R128_TRACK_GAIN=-1280"));
  printf(" %d", opus_tags_add_comment(&tags, "R128_ALBUM_GAIN=+32767"));
  printf(" %d", opus_tags_add_comment(&tags, "R128_ALBUM_GAIN=-32768"));
  printf(" %d", opus_tags_add(&tags, "EMPTY", ""));
  printf(", suffix %d %d\n", opus_tags_set_binary_suffix(&tags, suffix, 4), opus_tags_set_binary_suffix(&tags, suffix + 1, 3));
  printf("  queries: %s | %s | %s | %d %d %d\n", opus_tags_query(&tags, "ARTIST", 0), opus_tags_query(&tags, "Artist", 1),
         opus_tags_query(&tags, "ARTIST", 2) == NULL ? "(none)" : "?", opus_tags_query_count(&tags, "artist"),
         opus_tags_query_count(&tags, "TITLE"), opus_tags_query_count(&tags, "NOTHERE"));
  ret = opus_tags_get_track_gain(&tags, &gain);
  printf("  track gain %d %d", ret, gain);
  ret = opus_tags_get_album_gain(&tags, &gain);
  printf(", album gain %d %d", ret, gain);
  opus_tags_get_binary_suffix(&tags, &length);
  printf(", suffix %d, comments %d\n", length, tags.comments);
  printf("  compare: %d %d %d %d %d %d\n", opus_tagcompare("ARTIST", "artist=x"), opus_tagcompare("ARTIST", "ARTISTS=x") < 0,
         opus_tagcompare("ARTIST", "ART=x") != 0, opus_tagncompare("ART", 3, "ARTIST=x") != 0, opus_tagncompare("ARTIST", 6, "Artist=x"),
         opus_tagncompare("TITLE", 5, "TITLE"));
  opus_tags_init(&copy);
  ret = opus_tags_copy(&copy, &tags);
  printf("  copy %d: %016llx %016llx\n", ret, hashTags(FNV_START, &tags), hashTags(FNV_START, &copy));
  opus_tags_clear(&copy);
  /* the tags' packet, then each of its prefixes, then each with a byte spoilt */
  appendText(&packet, "OpusTags");
  append32(&packet, 6);
  appendText(&packet, "vendor");
  append32(&packet, (unsigned long)tags.comments);
  for (i = 0; i < tags.comments; i++)
  {
    append32(&packet, (unsigned long)tags.comment_lengths[i]);
    append(&packet, tags.user_comments[i], tags.comment_lengths[i]);
  }
  append(&packet, suffix, 4);
  opus_tags_clear(&tags);
  for (cut = 0; cut <= packet.size; cut++)
  {
    opus_tags_init(&tags);
    ret = opus_tags_parse(&tags, packet.data, (size_t)cut);
    hash = hashValue(hash, ret);
    if (ret == 0)
      hash = hashTags(hash, &tags);
    hash = hashValue(hash, opus_tags_parse(NULL, packet.data, (size_t)cut));
    opus_tags_clear(&tags);
  }
  printf("  parse of each prefix of %ld bytes: %016llx\n", packet.size, hash);
  hash = FNV_START;
  for (i = 0; i < 400; i++)
  {
    long at = (long)below((unsigned int)packet.size);
    unsigned char kept = packet.data[at];
    packet.data[at] = (unsigned char)(i % 3 == 0 ? 0xFF : i % 3 == 1 ? 0x00 : nextRandom());
    opus_tags_init(&tags);
    ret = opus_tags_parse(&tags, packet.data, (size_t)packet.size);
    hash = hashValue(hash, at);
    hash = hashValue(hash, ret);
    if (ret == 0)
      hash = hashTags(hash, &tags);
    opus_tags_clear(&tags);
    packet.data[at] = kept;
  }
  printf("  parse with a byte spoilt: %016llx\n", hash);
  release(&packet);
  /* packets of empty comments, each its four bytes of length: as many as the bytes after the count hold, then one more,
     and each packet's prefixes */
  hash = FNV_START;
  for (i = 0; i < 2; i++)
  {
    int c;
    appendText(&packet, "OpusTags");
    append32(&packet, 0);
    append32(&packet, (unsigned long)(6 + i));
    for (c = 0; c < 6; c++)
      append32(&packet, 0);
    for (cut = 0; cut <= packet.size; cut++)
    {
      opus_tags_init(&tags);
      ret = opus_tags_parse(&tags, packet.data, (size_t)cut);
      hash = hashValue(hash, ret);
      if (ret == 0)
        hash = hashTags(hash, &tags);
      opus_tags_clear(&tags);
    }
    release(&packet);
  }
  printf("  parse of empty comments: %016llx\n", hash);
}

/* opus_picture_tag_parse on pictures of each format, URLs and broken blocks. */
static void picture(const char* what, const Buffer* block, int prefix, int spoil)
{
  Buffer tag = {NULL, 0, 0};
  OpusPictureTag pic;
  int ret;
  if (prefix)
    appendText(&tag, "METADATA_BLOCK_PICTURE=");
  appendBase64(&tag, block->data, block->size);
  if (spoil == 1)
    tag.data[tag.size - 6] = '*';
  if (spoil == 2)
    tag.size -= 1;
  appendByte(&tag, 0);
  opus_picture_tag_init(&pic);
  ret = opus_picture_tag_parse(&pic, (const char*)tag.data);
  if (ret == 0)
  {
    printf("picture %s: type %ld, mime %s, description %s, %lux%lu, depth %lu, colors %lu, %lu bytes %016llx, format %d\n", what,
           (long)pic.type, pic.mime_type, pic.description, (unsigned long)pic.width, (unsigned long)pic.height,
           (unsigned long)pic.depth, (unsigned long)pic.colors, (unsigned long)pic.data_length,
           hashBytes(FNV_START, pic.data, (long)pic.data_length + (pic.format == OP_PIC_FORMAT_URL ? 1 : 0)), pic.format);
    opus_picture_tag_clear(&pic);
  }
  else
    printf("picture %s: %d\n", what, ret);
  release(&tag);
}

static void pictures(void)
{
  Buffer image = {NULL, 0, 0}, block = {NULL, 0, 0};
  static const char* const url = "https://example.invalid/cover.png";
  int type;
  for (type = 0; type <= 6; type++)
  {
    char what[40];
    if (type == 1 || type == 5)
      continue;
    pngImage(&image, 640 + (unsigned long)type, 480, type == 3 ? 4 : 8, type, type == 3 ? 37 : 0);
    pictureBlock(&block, 3, type % 2 ? "image/png" : "IMAGE/PNG", "front", 0, 0, 0, 0, image.data, image.size);
    sprintf(what, "png color type %d", type);
    picture(what, &block, type % 2, 0);
    release(&image);
    release(&block);
  }
  pngImage(&image, 32, 32, 8, 2, 0);
  pictureBlock(&block, 1, "image/png", "icon", 0, 0, 0, 0, image.data, image.size);
  picture("png icon", &block, 1, 0);
  release(&block);
  pictureBlock(&block, 1, "image/", "icon, declared", 32, 32, 24, 0, image.data, image.size);
  picture("png icon by sniffing", &block, 0, 0);
  release(&block);
  release(&image);
  pngImage(&image, 31, 32, 8, 2, 0);
  pictureBlock(&block, 1, "image/png", "icon too small", 0, 0, 0, 0, image.data, image.size);
  picture("png icon of 31", &block, 1, 0);
  release(&block);
  release(&image);
  jpegImage(&image, 1920, 1080, 3, 0xC0);
  pictureBlock(&block, 4, "image/jpeg", "back", 1, 1, 1, 0, image.data, image.size);
  picture("jpeg", &block, 1, 0);
  release(&block);
  release(&image);
  jpegImage(&image, 300, 200, 1, 0xC2);
  pictureBlock(&block, 4, "", "progressive gray", 0, 0, 0, 0, image.data, image.size);
  picture("jpeg sniffed", &block, 0, 0);
  release(&block);
  release(&image);
  jpegImage(&image, 300, 200, 3, 0xC4); /* (DHT: no frame, so the declared values stand) */
  pictureBlock(&block, 4, "image/jpeg", "no frame", 7, 8, 24, 0, image.data, image.size);
  picture("jpeg without a frame", &block, 0, 0);
  release(&block);
  release(&image);
  gifImage(&image, 77, 99, 0xF5);
  pictureBlock(&block, 8, "image/gif", "animated", 0, 0, 0, 0, image.data, image.size);
  picture("gif", &block, 1, 0);
  release(&block);
  pictureBlock(&block, 8, "image/png", "a gif named png", 0, 0, 0, 0, image.data, image.size);
  picture("gif named png", &block, 1, 0);
  release(&block);
  release(&image);
  appendText(&image, url);
  pictureBlock(&block, 2, "-->", "linked", 0, 0, 0, 0, image.data, image.size);
  picture("url", &block, 1, 0);
  release(&block);
  pictureBlock(&block, 1, "-->", "linked icon", 16, 16, 24, 0, image.data, image.size);
  picture("url icon of 16", &block, 1, 0);
  release(&block);
  release(&image);
  appendText(&image, "not an image at all, just bytes");
  pictureBlock(&block, 0, "application/octet-stream", "other", 10, 10, 8, 256, image.data, image.size);
  picture("unknown", &block, 1, 0);
  picture("bad character", &block, 1, 1);
  picture("bad length", &block, 1, 2);
  release(&block);
  pictureBlock(&block, 0, "image/x", "half declared", 10, 0, 8, 0, image.data, image.size);
  picture("half declared", &block, 1, 0);
  release(&block);
  pictureBlock(&block, 0, "image/x", "", 0, 0, 0, 0, image.data, image.size);
  block.data[11] = 0x7F; /* (the MIME type's length, too long) */
  picture("mime too long", &block, 1, 0);
  release(&block);
  pictureBlock(&block, 0, "image/x", "", 0, 0, 0, 0, image.data, image.size - 25);
  block.size = 33; /* (its data cut off) */
  picture("data cut", &block, 1, 0);
  release(&block);
  release(&image);
  appendText(&block, "short");
  picture("too short", &block, 1, 0);
  release(&block);
}

/* opus_head_parse on headers good and bad, opus_granule_sample on each good one, op_test on each file's start. */
static void heads(void)
{
  unsigned char data[48];
  unsigned long long hash = FNV_START;
  int variant, f;
  for (variant = 0; variant < 64; variant++)
  {
    OpusHead head;
    size_t length = 19;
    int ret, c;
    memcpy(data, "OpusHead", 8);
    data[8] = (unsigned char)(variant % 8 == 7 ? 16 : variant % 4);
    data[9] = (unsigned char)(variant % 9);
    data[10] = (unsigned char)(variant * 37);
    data[11] = (unsigned char)(variant % 3);
    data[12] = 0x80;
    data[13] = 0xBB;
    data[14] = 0;
    data[15] = 0;
    data[16] = (unsigned char)(variant * 11);
    data[17] = (unsigned char)(variant % 2 ? 0xFF : 0x01);
    data[18] = (unsigned char)(variant % 5 == 0 ? 0 : variant % 5 == 1 ? 1 : variant % 5 == 2 ? 255 : variant % 5 == 3 ? 2 : 1);
    if (data[18] != 0)
    {
      data[19] = (unsigned char)(1 + variant % 4);
      data[20] = (unsigned char)(variant % 3);
      for (c = 0; c < 20; c++)
        data[21 + c] = (unsigned char)(c == 2 && variant % 6 == 0 ? 255 : (c + variant) % 5);
      length = 21 + data[9] + (variant % 7 == 3 ? 1 : 0) - (variant % 11 == 4 ? 1 : 0);
    }
    else if (variant % 7 == 5)
      length = 20;
    if (variant == 63)
      length = 8;
    if (variant == 62)
      memcpy(data, "OpusHeat", 8);
    memset(&head, 0, sizeof(head));
    ret = opus_head_parse(&head, data, length);
    hash = hashValue(hash, ret);
    hash = hashValue(hash, opus_head_parse(NULL, data, length));
    if (ret == 0)
    {
      hash = hashHead(hash, &head);
      hash = hashValue(hash, (long long)opus_granule_sample(&head, 0));
      hash = hashValue(hash, (long long)opus_granule_sample(&head, 48000));
      hash = hashValue(hash, (long long)opus_granule_sample(&head, -1));
      hash = hashValue(hash, (long long)opus_granule_sample(&head, (ogg_int64_t)-5000));
    }
  }
  printf("opus_head_parse and opus_granule_sample: %016llx\n", hash);
  /* family 0 at each length of 19 to 21 bytes: versions 0 and 1 allow 19 alone, a later version more */
  hash = FNV_START;
  for (variant = 0; variant < 24; variant++)
  {
    OpusHead head;
    size_t length = (size_t)(19 + variant % 3);
    int ret;
    memcpy(data, "OpusHead", 8);
    data[8] = (unsigned char)(variant / 6 == 3 ? 15 : variant / 6);
    data[9] = (unsigned char)(1 + variant / 3 % 2);
    data[10] = 0x38;
    data[11] = 0x01;
    data[12] = 0x80;
    data[13] = 0xBB;
    data[14] = 0;
    data[15] = 0;
    data[16] = (unsigned char)(variant * 7);
    data[17] = 0;
    data[18] = 0;
    data[19] = 0x5A;
    data[20] = 0xA5;
    memset(&head, 0, sizeof(head));
    ret = opus_head_parse(&head, data, length);
    hash = hashValue(hash, ret);
    if (ret == 0)
      hash = hashHead(hash, &head);
  }
  printf("opus_head_parse of family 0 at each version and length: %016llx\n", hash);
  hash = FNV_START;
  for (f = 0; f < fileCount; f++)
  {
    long length;
    for (length = 0; length <= 300 && length <= files[f].size; length += length < 60 ? 1 : 17)
    {
      OpusHead head;
      int ret;
      memset(&head, 0, sizeof(head));
      ret = op_test(&head, files[f].data, (size_t)length);
      hash = hashValue(hash, ret);
      if (ret == 0)
        hash = hashHead(hash, &head);
    }
  }
  printf("op_test of each file's starts: %016llx\n", hash);
}

/* The openers of files and URLs, on names that do not exist (the harness writes no file). */
static void openers(void)
{
  OpusFileCallbacks callbacks;
  int error = 0;
  OggOpusFile* file;
  void* stream = op_fopen(&callbacks, "no such directory/no such file.opus", "rb");
  printf("op_fopen: %s\n", stream == NULL ? "none" : "a file");
  if (stream != NULL)
    callbacks.close(stream);
  file = op_open_file("no such directory/no such file.opus", &error);
  printf("op_open_file: %s, error %d\n", file == NULL ? "none" : "a file", error);
  if (file != NULL)
    op_free(file);
  file = op_test_file("no such directory/no such file.opus", &error);
  printf("op_test_file: %s, error %d\n", file == NULL ? "none" : "a file", error);
  if (file != NULL)
    op_free(file);
  stream = op_url_stream_create(&callbacks, "file:///no%20such%20directory/x.opus", NULL);
  printf("op_url_stream_create of a file: %s\n", stream == NULL ? "none" : "a stream");
  if (stream != NULL)
    callbacks.close(stream);
  stream = op_url_stream_create(&callbacks, "http://example.invalid/x.opus", NULL);
  printf("op_url_stream_create of http: %s\n", stream == NULL ? "none" : "a stream");
  if (stream != NULL)
    callbacks.close(stream);
  file = op_open_url("not a url", &error, NULL);
  printf("op_open_url: %s, error %d\n", file == NULL ? "none" : "a file", error);
  if (file != NULL)
    op_free(file);
  file = op_test_url("file:///nothing", &error, NULL);
  printf("op_test_url: %s, error %d\n", file == NULL ? "none" : "a file", error);
  if (file != NULL)
    op_free(file);
}

/* A file opened from disk: what it says, read whole, then read again after a seek to its third. */
static void readOpened(const char* what, OggOpusFile* file, int error, int method)
{
  if (file == NULL)
  {
    printf("%s: none, error %d\n", what, error);
    return;
  }
  printf("%s:\n", what);
  describe(file);
  readAll(file, method, 2 * 5760, 1000000000, what);
  if (op_seekable(file))
  {
    printf("  seek to a third: %d\n", op_pcm_seek(file, op_pcm_total(file, -1) / 3));
    readAll(file, (method + 1) % 4, 4000, 1000000000, "after the seek");
  }
  op_free(file);
}

static void readStream(const char* what, void* stream, const OpusFileCallbacks* callbacks, int method)
{
  int error = 0;
  OggOpusFile* file = NULL;
  if (stream != NULL)
  {
    file = op_open_callbacks(stream, callbacks, NULL, 0, &error);
    if (file == NULL)
      callbacks->close(stream);
  }
  else
    error = -1000;
  readOpened(what, file, error, method);
}

/* A file: URL of a path: file: and the path, a Windows path's \ written / (Windows' fopen takes either), the other
   characters a URL's path may have as they are. The rest are escaped, and then the URL names another file:
   opusfile's op_unescape_url_component writes an escape's character in place of its % and keeps the two digits after
   it (diskFiles reads a URL of such a name). Returns the URL's length. */
static size_t fileURL(char* url, const char* path)
{
  size_t length = 5, i;
  memcpy(url, "file:", 5);
  for (i = 0; path[i] != '\0'; i++)
  {
    unsigned char c = (unsigned char)(path[i] == '\\' ? '/' : path[i]);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-._~!$&'()*+,;=:@/", c) != NULL)
      url[length++] = (char)c;
    else
    {
      url[length++] = '%';
      url[length++] = "0123456789ABCDEF"[c >> 4];
      url[length++] = "0123456789ABCDEF"[c & 15];
    }
  }
  url[length] = '\0';
  return length;
}

/* The chained file written to disk, beside the list file (or in the current directory), and read through opusfile's
   stdio streams: op_fopen, op_freopen, op_open_file, op_test_file, and file: URLs, with options and with escapes;
   then file: URLs that opusfile refuses or that name no file. */
static void diskFiles(const char* listFile)
{
  static const char* const BAD_URLS[11] = {"file://localhost/no-such-directory/no-such-file.opus",
                                           "file://%4cOCAL%68ost/no-such-directory/no-such-file.opus",
                                           "file:///no-such-directory/no-such-file.opus",
                                           "file://otherhost/no-such-file.opus",
                                           "file://a-host-name-longer-than-27-characters/x.opus",
                                           "file://localhost:8080/x.opus",
                                           "file:%zz.opus",
                                           "file:%00.opus",
                                           "file:x.opus?query",
                                           "http://localhost/x.opus",
                                           "nonsense"};
  char path[1024], url[3200], escaped[1024];
  const char* name = listFile != NULL ? listFile : "opusfile-harness";
  size_t length = strlen(name), i;
  int f = findFile("chained"), error = 0, u;
  FILE* out;
  OpusFileCallbacks callbacks;
  OpusServerInfo info;
  OggOpusFile* file;
  void* stream;
  if (length + 6 > sizeof(path))
    fail("the list file's name", (int)length);
  memcpy(path, name, length);
  memcpy(path + length, ".opus", 6);
  out = fopen(path, "wb");
  if (out == NULL)
    fail("fopen", 0);
  fwrite(files[f].data, 1, (size_t)files[f].size, out);
  fclose(out);
  fileURL(url, path);
  printf("on disk: %ld bytes\n", files[f].size);
  stream = op_fopen(&callbacks, path, "rb");
  readStream("op_fopen", stream, &callbacks, 0);
  out = fopen(path, "rb");
  stream = out == NULL ? NULL : op_freopen(&callbacks, path, "rb", out);
  readStream("op_freopen", stream, &callbacks, 1);
  file = op_open_file(path, &error);
  readOpened("op_open_file", file, error, 2);
  file = op_test_file(path, &error);
  if (file != NULL && (error = op_test_open(file)) < 0)
  {
    op_free(file);
    file = NULL;
  }
  readOpened("op_test_file", file, error, 3);
  stream = op_url_stream_create(&callbacks, url, NULL);
  readStream("op_url_stream_create", stream, &callbacks, 0);
  /* (the options' macros written out, OP_HTTP_PROXY_PORT(3128) and the others: each is two arguments, a request and its
     value, which no kpp function is) */
  stream = op_url_stream_create(&callbacks, url, OP_URL_OPT(OP_SSL_SKIP_CERTIFICATE_CHECK_REQUEST), (opus_int32)1,
                                OP_URL_OPT(OP_HTTP_PROXY_HOST_REQUEST), "proxy.invalid", OP_URL_OPT(OP_HTTP_PROXY_PORT_REQUEST),
                                (opus_int32)3128, OP_URL_OPT(OP_HTTP_PROXY_USER_REQUEST), "user", OP_URL_OPT(OP_HTTP_PROXY_PASS_REQUEST),
                                "password", NULL);
  readStream("op_url_stream_create with options", stream, &callbacks, 1);
  opus_server_info_init(&info);
  file = op_open_url(url, &error, OP_URL_OPT(OP_GET_SERVER_INFO_REQUEST), &info, NULL);
  readOpened("op_open_url", file, error, 2);
  printf("  server info: %s %s %s %s %s %s, %d kbps, public %d, ssl %d\n", info.name == NULL ? "-" : info.name,
         info.description == NULL ? "-" : info.description, info.genre == NULL ? "-" : info.genre, info.url == NULL ? "-" : info.url,
         info.server == NULL ? "-" : info.server, info.content_type == NULL ? "-" : info.content_type, (int)info.bitrate_kbps,
         info.is_public, info.is_ssl);
  opus_server_info_clear(&info);
  opus_server_info_init(&info);
  file = op_test_url(url, &error, OP_URL_OPT(OP_GET_SERVER_INFO_REQUEST), &info, NULL);
  if (file != NULL && (error = op_test_open(file)) < 0)
  {
    op_free(file);
    file = NULL;
  }
  readOpened("op_test_url", file, error, 3);
  opus_server_info_clear(&info);
  stream = op_url_stream_create(&callbacks, url, OP_URL_OPT(OP_HTTP_PROXY_PORT_REQUEST), (opus_int32)70000, NULL);
  printf("a proxy port of 70000: %s\n", stream == NULL ? "none" : "a stream");
  if (stream != NULL)
    callbacks.close(stream);
  stream = op_url_stream_create(&callbacks, url, OP_URL_OPT(12345), NULL);
  printf("an unknown option: %s\n", stream == NULL ? "none" : "a stream");
  if (stream != NULL)
    callbacks.close(stream);
  /* escapes, a capital hex digit and a small one: harness-%4F%6b.opus beside the chained file names harness-O4Fk6b.opus
     there to opusfile (fileURL), which is written for it */
  for (i = strlen(path); i > 0 && path[i - 1] != '/' && path[i - 1] != '\\'; i--)
    ;
  if (i + sizeof "harness-O4Fk6b.opus" > sizeof(escaped))
    fail("the list file's directory", (int)i);
  memcpy(escaped, path, i);
  memcpy(escaped + i, "harness-O4Fk6b.opus", sizeof "harness-O4Fk6b.opus");
  out = fopen(escaped, "wb");
  if (out == NULL)
    fail("fopen", 1);
  fwrite(files[f].data, 1, (size_t)files[f].size, out);
  fclose(out);
  escaped[i] = '\0';
  length = fileURL(url, escaped);
  memcpy(url + length, "harness-%4F%6b.opus", sizeof "harness-%4F%6b.opus");
  file = op_open_url(url, &error, NULL);
  readOpened("op_open_url of an escaped name", file, error, 1);
  memcpy(escaped + i, "harness-O4Fk6b.opus", sizeof "harness-O4Fk6b.opus");
  remove(escaped);
  for (u = 0; u < 11; u++)
  {
    stream = op_url_stream_create(&callbacks, BAD_URLS[u], NULL);
    printf("%s: %s", BAD_URLS[u], stream == NULL ? "none" : "a stream");
    if (stream != NULL)
      callbacks.close(stream);
    file = op_open_url(BAD_URLS[u], &error, NULL);
    printf(", op_open_url %s %d\n", file == NULL ? "none" : "a file", error);
    if (file != NULL)
      op_free(file);
  }
  remove(path);
}

int main(int argc, char** argv)
{
  int f;
  makeFiles();
  tagsFunctions();
  pictures();
  heads();
  openers();
  readFiles();
  seeks();
  settings();
  diskFiles(argc > 1 ? argv[1] : NULL);
  for (f = 0; f < fileCount; f++)
    release(&files[f]);
  return 0;
}
