/* vorbis's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once
   with the C library and once converted with it, it must print the same bytes. It runs:
   - the encoder: pseudo-random sound (tones, noise, silence, clicks) at several rates and channel
     counts through vorbis_encode_init_vbr at qualities from -0.1 to 1, vorbis_encode_init (an average
     and a managed bitrate) and vorbis_encode_setup_* with vorbis_encode_ctl's settings, every packet
     hashed and decoded again by vorbis_synthesis; the streams then chained into one file and read
     through vorbisfile: each link's info, seeks across the links, a crosslap, every sample's bits;
   - every .ogg file the list file names (one path per line), through vorbisfile from memory, as the
     game's SDL_mixer reads it (ov_test_callbacks, ov_open_callbacks, ov_read_float): one line per file
     with its info, comments, totals and a hash of every sample. Every 3rd file is read by ov_read
     instead (another sample format each time), every 4th also seeked (ov_pcm_seek, ov_raw_seek,
     ov_time_seek, their _page and _lap forms, the last where libvorbis 1.3.3 laps without undefined
     behaviour: lapClear), every 5th read as a stream that cannot seek, every 7th
     opened from its file (ov_fopen, ov_open, the header's OV_CALLBACKS_NOCLOSE), every 8th read at
     half rate, every 16th damaged and cut short, and every 100th has its first seconds encoded again.

     vorbis LISTFILE > output.txt (harness.cmd vorbis builds and compares both) */
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>
#include <vorbis/vorbisfile.h>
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
static unsigned long long hashValue(unsigned long long hash, long long value)
{
  unsigned char bytes[8];
  int i;
  for (i = 0; i < 8; ++i)
    bytes[i] = (unsigned char)(value >> (8 * i));
  return hashBytes(hash, bytes, 8);
}

/* Samples, by their bits: FNV-1a's steps over each 32-bit word (a sample a step: a song's millions). */
static unsigned long long hashSamples(unsigned long long hash, const float* samples, long count)
{
  long i;
  for (i = 0; i < count; ++i)
  {
    unsigned int bits;
    memcpy(&bits, &samples[i], 4);
    hash ^= bits;
    hash *= 0x100000001B3ull;
  }
  return hash;
}

/* A double's bits, which print the same from any printf. */
static unsigned long long doubleBits(double value)
{
  unsigned long long bits;
  memcpy(&bits, &value, 8);
  return bits;
}

/* Bytes that grow: an encoded stream, a file's copy. */
typedef struct
{
  unsigned char* data;
  long size;
  long capacity;
} Bytes;

static void append(Bytes* bytes, const unsigned char* data, long size)
{
  if (bytes->size + size > bytes->capacity)
  {
    long capacity = bytes->capacity * 2 + size + 4096;
    bytes->data = (unsigned char*)realloc(bytes->data, (size_t)capacity);
    bytes->capacity = capacity;
  }
  memcpy(bytes->data + bytes->size, data, (size_t)size);
  bytes->size += size;
}

/* An .ogg in memory, read through vorbisfile's callbacks as SDL_mixer reads an SDL_IOStream; with
   shortReads, each read gives a pseudo-random part of what was asked (vorbisfile takes what it gets). */
typedef struct
{
  const unsigned char* data;
  long size;
  long position;
  int shortReads;
  int closes;
} Memory;

static size_t memoryRead(void* destination, size_t size, size_t count, void* source)
{
  Memory* memory = (Memory*)source;
  size_t bytes = size * count;
  size_t left = (size_t)(memory->size - memory->position);
  if (size == 0)
    return 0;
  if (bytes > left)
    bytes = left;
  if (memory->shortReads && bytes > 1)
    bytes = 1 + nextRandom() % bytes;
  bytes -= bytes % size;
  if (bytes > 0)
    memcpy(destination, memory->data + memory->position, bytes);
  memory->position += (long)bytes;
  return bytes / size;
}

static int memorySeek(void* source, ogg_int64_t offset, int whence)
{
  Memory* memory = (Memory*)source;
  ogg_int64_t to = offset;
  if (whence == SEEK_CUR)
    to += memory->position;
  else if (whence == SEEK_END)
    to += memory->size;
  if (to < 0 || to > memory->size)
    return -1;
  memory->position = (long)to;
  return 0;
}

static int memoryClose(void* source)
{
  Memory* memory = (Memory*)source;
  memory->closes += 1;
  return 0;
}

static long memoryTell(void* source)
{
  Memory* memory = (Memory*)source;
  return memory->position;
}

static ov_callbacks seekableMemory = {memoryRead, memorySeek, memoryClose, memoryTell};
static ov_callbacks streamedMemory = {memoryRead, NULL, memoryClose, NULL};

static void openMemory(Memory* memory, const unsigned char* data, long size, int shortReads)
{
  memory->data = data;
  memory->size = size;
  memory->position = 0;
  memory->shortReads = shortReads;
  memory->closes = 0;
}

/* Reads from an open file until its end, or until limit samples (a negative limit: no limit), by
   ov_read_float in reads of pseudo-random lengths (format < 0), else by ov_read in the format's bits
   (1: big endian, 2: 16 bits, 4: signed); a change of link and every error go into the hash. */
typedef struct
{
  unsigned long long hash;
  long long samples;
  long holes;
  long reads;
  int link;
  int error;
} Reading;

static void startReading(Reading* reading)
{
  reading->hash = 0xCBF29CE484222325ull;
  reading->samples = 0;
  reading->holes = 0;
  reading->reads = 0;
  reading->link = -1;
  reading->error = 0;
}

static void readSamples(OggVorbis_File* file, Reading* reading, int format, long long limit)
{
  char buffer[4096];
  long long samples = 0;
  while (limit < 0 || samples < limit)
  {
    int link = -1;
    long got;
    if (format < 0)
    {
      float** pcm = NULL;
      int wanted = 1 + (int)(nextRandom() % 1024);
      got = ov_read_float(file, &pcm, wanted, &link);
      if (got > 0)
      {
        vorbis_info* info = ov_info(file, -1);
        int channel;
        for (channel = 0; channel < info->channels; ++channel)
          reading->hash = hashSamples(reading->hash, pcm[channel], got);
        samples += got;
      }
    }
    else
    {
      /* (at least a sample of every channel: a shorter buffer is ov_read's OV_EINVAL) */
      int length = 64 + (int)(nextRandom() % (sizeof(buffer) - 64));
      int word = (format & 2) ? 2 : 1;
      got = ov_read(file, buffer, length, format & 1, word, (format & 4) ? 1 : 0, &link);
      if (got > 0)
      {
        vorbis_info* info = ov_info(file, -1);
        reading->hash = hashBytes(reading->hash, (const unsigned char*)buffer, got);
        samples += got / (word * info->channels);
      }
    }
    reading->reads += 1;
    if (got == OV_HOLE)
    {
      reading->holes += 1;
      reading->hash = hashValue(reading->hash, samples);
      continue;
    }
    if (got < 0)
    {
      reading->error = (int)got;
      reading->hash = hashValue(reading->hash, got);
      break;
    }
    if (got == 0)
      break;
    if (link != reading->link)
    {
      reading->hash = hashValue(reading->hash, link);
      reading->link = link;
    }
  }
  reading->samples += samples;
}

/* What vorbisfile says of an open file: its links' info and comments, totals, bitrates. */
static unsigned long long describe(OggVorbis_File* file, unsigned long long hash)
{
  long links = ov_streams(file);
  long i;
  hash = hashValue(hash, links);
  hash = hashValue(hash, ov_seekable(file));
  for (i = -1; i < links; ++i)
  {
    vorbis_info* info = ov_info(file, (int)i);
    vorbis_comment* comment = ov_comment(file, (int)i);
    int c;
    hash = hashValue(hash, ov_serialnumber(file, (int)i));
    hash = hashValue(hash, ov_bitrate(file, (int)i));
    hash = hashValue(hash, ov_raw_total(file, (int)i));
    hash = hashValue(hash, ov_pcm_total(file, (int)i));
    hash = hashValue(hash, (long long)doubleBits(ov_time_total(file, (int)i)));
    if (info)
    {
      hash = hashValue(hash, info->version);
      hash = hashValue(hash, info->channels);
      hash = hashValue(hash, info->rate);
      hash = hashValue(hash, info->bitrate_upper);
      hash = hashValue(hash, info->bitrate_nominal);
      hash = hashValue(hash, info->bitrate_lower);
      hash = hashValue(hash, info->bitrate_window);
      hash = hashValue(hash, vorbis_info_blocksize(info, 0));
      hash = hashValue(hash, vorbis_info_blocksize(info, 1));
    }
    if (comment)
    {
      if (comment->vendor)
        hash = hashBytes(hash, (const unsigned char*)comment->vendor, (long)strlen(comment->vendor));
      hash = hashValue(hash, comment->comments);
      for (c = 0; c < comment->comments; ++c)
        hash = hashBytes(hash, (const unsigned char*)comment->user_comments[c], comment->comment_lengths[c]);
      hash = hashValue(hash, vorbis_comment_query_count(comment, "TITLE"));
      hash = hashValue(hash, vorbis_comment_query(comment, "ARTIST", 0) != NULL);
    }
  }
  return hash;
}

/* Whether vorbisfile may lap at a pcm position (a seekable file's): libvorbis 1.3.3's lapping is
   undefined behaviour near a link's end. Its _ov_getlap, out of samples there, takes the rest from
   vorbis_synthesis_lapout, which after a link's last, trimmed packet returns a negative count that
   _ov_getlap then memcpys (and its zero fill is `sizeof(**pcm)*lapsize-lapcount` bytes); the C build
   itself prints something else on each run. So the _lap seeks and ov_crosslap lap only where two of
   the longest blocks still follow in the link, from and to. The game never laps (SDL_mixer seeks with
   ov_pcm_seek and ov_raw_seek). */
static int lapClear(OggVorbis_File* file, ogg_int64_t position)
{
  ogg_int64_t end = 0;
  long link;
  if (position < 0)
    return 0;
  for (link = 0; link < ov_streams(file); ++link)
  {
    ogg_int64_t length = ov_pcm_total(file, (int)link);
    if (length < 0)
      return 0;
    end += length;
    if (position < end)
      return end - position >= 2 * 8192;
  }
  return 0;
}

/* The pcm position of a time (a seekable file's), each link at its rate; -1 past the end. */
static ogg_int64_t pcmOfTime(OggVorbis_File* file, double time)
{
  ogg_int64_t pcm = 0;
  long link;
  for (link = 0; link < ov_streams(file); ++link)
  {
    double length = ov_time_total(file, (int)link);
    if (time < length)
      return pcm + (ogg_int64_t)(time * (double)ov_info(file, (int)link)->rate);
    time -= length;
    pcm += ov_pcm_total(file, (int)link);
  }
  return -1;
}

/* Seeks of every kind to pseudo-random places (some outside the file), each followed by a short read.
   A _lap seek that lapClear does not allow is its plain twin instead (a raw one always: where it lands
   is not known before). */
static unsigned long long seeks(OggVorbis_File* file, unsigned long long hash, int count, int format)
{
  ogg_int64_t pcmTotal = ov_pcm_total(file, -1);
  ogg_int64_t rawTotal = ov_raw_total(file, -1);
  double timeTotal = ov_time_total(file, -1);
  int k;
  for (k = 0; k < count; ++k)
  {
    unsigned int kind = nextRandom() % 10;
    unsigned int where = nextRandom() % 1100;
    ogg_int64_t pcm = pcmTotal > 0 ? (pcmTotal * (ogg_int64_t)where) / 1000 - 5 : (ogg_int64_t)where;
    ogg_int64_t raw = rawTotal > 0 ? (rawTotal * (ogg_int64_t)where) / 1000 - 5 : (ogg_int64_t)where;
    double time = timeTotal * (double)where / 1000.0 - 0.001;
    int result;
    Reading reading;
    if (kind >= 5 && (kind == 7 || !lapClear(file, ov_pcm_tell(file)) || !lapClear(file, kind >= 8 ? pcmOfTime(file, time) : pcm)))
      kind -= 5;
    if (kind == 0)
      result = ov_pcm_seek(file, pcm);
    else if (kind == 1)
      result = ov_pcm_seek_page(file, pcm);
    else if (kind == 2)
      result = ov_raw_seek(file, raw);
    else if (kind == 3)
      result = ov_time_seek(file, time);
    else if (kind == 4)
      result = ov_time_seek_page(file, time);
    else if (kind == 5)
      result = ov_pcm_seek_lap(file, pcm);
    else if (kind == 6)
      result = ov_pcm_seek_page_lap(file, pcm);
    else if (kind == 7)
      result = ov_raw_seek_lap(file, raw);
    else if (kind == 8)
      result = ov_time_seek_lap(file, time);
    else
      result = ov_time_seek_page_lap(file, time);
    hash = hashValue(hash, kind);
    hash = hashValue(hash, result);
    hash = hashValue(hash, ov_pcm_tell(file));
    hash = hashValue(hash, ov_raw_tell(file));
    hash = hashValue(hash, (long long)doubleBits(ov_time_tell(file)));
    startReading(&reading);
    readSamples(file, &reading, format, 1 + (long long)(nextRandom() % 6000));
    hash = hashValue(hash, (long long)reading.hash);
    hash = hashValue(hash, reading.error);
    hash = hashValue(hash, ov_bitrate_instant(file));
  }
  return hash;
}

/* The first seconds of an open file, decoded into one buffer per channel: what encode takes. */
typedef struct
{
  float* channel[8];
  int channels;
  long rate;
  long samples;
} Sound;

static void decodeStart(OggVorbis_File* file, Sound* sound, long most)
{
  vorbis_info* info = ov_info(file, -1);
  int c;
  sound->channels = info->channels < 8 ? info->channels : 8;
  sound->rate = info->rate;
  sound->samples = 0;
  for (c = 0; c < sound->channels; ++c)
    sound->channel[c] = (float*)malloc(sizeof(float) * (size_t)most);
  while (sound->samples < most)
  {
    float** pcm = NULL;
    int link = 0;
    long got = ov_read_float(file, &pcm, (int)(most - sound->samples), &link);
    if (got == OV_HOLE)
      continue;
    if (got <= 0)
      break;
    for (c = 0; c < sound->channels; ++c)
      memcpy(sound->channel[c] + sound->samples, pcm[c], sizeof(float) * (size_t)got);
    sound->samples += got;
  }
}

static void freeSound(Sound* sound)
{
  int c;
  for (c = 0; c < sound->channels; ++c)
    free(sound->channel[c]);
}

/* Pseudo-random sound, with integers alone: per channel a tone (a triangle of a pseudo-random
   period), noise, silence and clicks, each for a pseudo-random part. */
static void makeSound(Sound* sound, int channels, long rate, long samples)
{
  int c;
  sound->channels = channels;
  sound->rate = rate;
  sound->samples = samples;
  for (c = 0; c < channels; ++c)
  {
    float* out = (float*)malloc(sizeof(float) * (size_t)samples);
    long i = 0;
    sound->channel[c] = out;
    while (i < samples)
    {
      long length = 256 + (long)(nextRandom() % 8192);
      unsigned int kind = nextRandom() % 5;
      long period = 8 + (long)(nextRandom() % 400);
      long loudness = 64 + (long)(nextRandom() % 32000);
      long end = i + length < samples ? i + length : samples;
      for (; i < end; ++i)
      {
        long value = 0;
        if (kind == 0 || kind == 3)
        {
          long phase = i % period;
          long triangle = phase < period / 2 ? phase : period - phase;
          value = (triangle * 4 * loudness) / period - loudness;
        }
        if (kind == 1 || kind == 3)
        {
          long noise = (long)(nextRandom() % 65536) - 32768;
          value += (noise * loudness) / 65536;
        }
        if (kind == 4 && i % period == 0)
          value = loudness;
        if (value > 32767)
          value = 32767;
        if (value < -32768)
          value = -32768;
        out[i] = (float)value / 32768.0f;
      }
    }
  }
}

/* An encoder's settings: mode 0 vorbis_encode_init_vbr, 1 vorbis_encode_init, 2 vorbis_encode_setup_vbr
   with vorbis_encode_ctl's lowpass, impulse block and coupling, 3 vorbis_encode_setup_managed with
   its rate management set by vorbis_encode_ctl. */
typedef struct
{
  int mode;
  int channels;
  long rate;
  float quality;
  long maximum;
  long nominal;
  long minimum;
} Setting;

static const Setting settings[] = {
  {0, 1, 8000, -0.1f, 0, 0, 0},
  {0, 2, 44100, 0.0f, 0, 0, 0},
  {0, 2, 44100, 0.3f, 0, 0, 0},
  {0, 1, 22050, 0.45f, 0, 0, 0},
  {0, 2, 48000, 0.7f, 0, 0, 0},
  {0, 2, 32000, 1.0f, 0, 0, 0},
  {0, 6, 48000, 0.2f, 0, 0, 0},
  {0, 1, 11025, 0.9f, 0, 0, 0},
  {1, 2, 44100, 0.0f, -1, 128000, -1},
  {1, 2, 44100, 0.0f, 96000, 96000, 96000},
  {1, 1, 16000, 0.0f, 48000, 32000, 16000},
  {2, 2, 44100, 0.4f, 0, 0, 0},
  {2, 1, 48000, 0.6f, 0, 0, 0},
  {3, 2, 44100, 0.0f, 160000, 112000, 64000},
  {3, 2, 22050, 0.0f, -1, 64000, -1},
};

/* Encodes a sound into out (pages of the given serial number); the packets' hash, printed, and then
   each packet decoded again by vorbis_synthesis, into a second hash. Returns the encoder's status. */
static int encode(const char* name, const Setting* setting, Sound* sound, int serial, Bytes* out)
{
  vorbis_info info;
  vorbis_comment comment;
  vorbis_dsp_state dsp;
  vorbis_block block;
  ogg_stream_state stream;
  ogg_page page;
  ogg_packet header, headerComment, headerCode, packet;
  unsigned long long hash = 0xCBF29CE484222325ull;
  unsigned long long decoded = 0xCBF29CE484222325ull;
  vorbis_info decodeInfo;
  vorbis_comment decodeComment;
  vorbis_dsp_state decodeDsp;
  vorbis_block decodeBlock;
  int decoding = 0;
  int result;
  long position = 0;
  long packets = 0;
  long decodedSamples = 0;
  int ended = 0;
  vorbis_info_init(&info);
  if (setting->mode == 0)
    result = vorbis_encode_init_vbr(&info, sound->channels, sound->rate, setting->quality);
  else if (setting->mode == 1)
    result = vorbis_encode_init(&info, sound->channels, sound->rate, setting->maximum, setting->nominal, setting->minimum);
  else if (setting->mode == 2)
  {
    result = vorbis_encode_setup_vbr(&info, sound->channels, sound->rate, setting->quality);
    if (result == 0)
    {
      double lowpass = 12.5;
      int coupling = 0;
      int coupled = 0;
      double iblock = -7.5;
      result = vorbis_encode_ctl(&info, OV_ECTL_LOWPASS_SET, &lowpass);
      hash = hashValue(hash, result);
      result = vorbis_encode_ctl(&info, OV_ECTL_IBLOCK_SET, &iblock);
      hash = hashValue(hash, result);
      result = vorbis_encode_ctl(&info, OV_ECTL_COUPLING_SET, &coupling);
      hash = hashValue(hash, result);
      result = vorbis_encode_ctl(&info, OV_ECTL_COUPLING_GET, &coupled);
      hash = hashValue(hash, coupled);
      result = vorbis_encode_ctl(&info, OV_ECTL_LOWPASS_GET, &lowpass);
      hash = hashValue(hash, (long long)doubleBits(lowpass));
      result = vorbis_encode_setup_init(&info);
    }
  }
  else
  {
    result = vorbis_encode_setup_managed(&info, sound->channels, sound->rate, setting->maximum, setting->nominal, setting->minimum);
    if (result == 0)
    {
      struct ovectl_ratemanage2_arg manage;
      result = vorbis_encode_ctl(&info, OV_ECTL_RATEMANAGE2_GET, &manage);
      hash = hashValue(hash, manage.bitrate_limit_min_kbps);
      hash = hashValue(hash, manage.bitrate_limit_max_kbps);
      hash = hashValue(hash, manage.bitrate_average_kbps);
      hash = hashValue(hash, (long long)doubleBits(manage.bitrate_limit_reservoir_bias));
      hash = hashValue(hash, (long long)doubleBits(manage.bitrate_average_damping));
      manage.bitrate_limit_reservoir_bias = 0.2;
      manage.bitrate_average_damping = 2.5;
      result = vorbis_encode_ctl(&info, OV_ECTL_RATEMANAGE2_SET, &manage);
      hash = hashValue(hash, result);
      result = vorbis_encode_setup_init(&info);
    }
  }
  if (result != 0)
  {
    printf("encode %s: %d channels at %ld, mode %d: %d\n", name, sound->channels, sound->rate, setting->mode, result);
    vorbis_info_clear(&info);
    return result;
  }
  vorbis_comment_init(&comment);
  vorbis_comment_add_tag(&comment, "TITLE", name);
  vorbis_comment_add_tag(&comment, "ENCODER", "kpp's harness");
  vorbis_comment_add(&comment, "COMMENT=a pseudo-random sound");
  vorbis_analysis_init(&dsp, &info);
  vorbis_block_init(&dsp, &block);
  ogg_stream_init(&stream, serial);
  vorbis_analysis_headerout(&dsp, &comment, &header, &headerComment, &headerCode);
  vorbis_info_init(&decodeInfo);
  vorbis_comment_init(&decodeComment);
  hash = hashValue(hash, vorbis_synthesis_idheader(&header));
  hash = hashValue(hash, vorbis_synthesis_headerin(&decodeInfo, &decodeComment, &header));
  hash = hashValue(hash, vorbis_synthesis_headerin(&decodeInfo, &decodeComment, &headerComment));
  hash = hashValue(hash, vorbis_synthesis_headerin(&decodeInfo, &decodeComment, &headerCode));
  if (vorbis_synthesis_init(&decodeDsp, &decodeInfo) == 0)
  {
    vorbis_block_init(&decodeDsp, &decodeBlock);
    decoding = 1;
  }
  ogg_stream_packetin(&stream, &header);
  ogg_stream_packetin(&stream, &headerComment);
  ogg_stream_packetin(&stream, &headerCode);
  while (ogg_stream_flush(&stream, &page) != 0)
  {
    append(out, page.header, page.header_len);
    append(out, page.body, page.body_len);
  }
  while (!ended)
  {
    long chunk = 1 + (long)(nextRandom() % 3000);
    if (position >= sound->samples)
      vorbis_analysis_wrote(&dsp, 0);
    else
    {
      float** buffer = vorbis_analysis_buffer(&dsp, (int)chunk);
      int c;
      if (chunk > sound->samples - position)
        chunk = sound->samples - position;
      for (c = 0; c < sound->channels; ++c)
        memcpy(buffer[c], sound->channel[c] + position, sizeof(float) * (size_t)chunk);
      vorbis_analysis_wrote(&dsp, (int)chunk);
      position += chunk;
    }
    while (vorbis_analysis_blockout(&dsp, &block) == 1)
    {
      vorbis_analysis(&block, NULL);
      vorbis_bitrate_addblock(&block);
      while (vorbis_bitrate_flushpacket(&dsp, &packet) != 0)
      {
        ++packets;
        hash = hashBytes(hash, packet.packet, packet.bytes);
        hash = hashValue(hash, packet.granulepos);
        hash = hashValue(hash, packet.packetno);
        hash = hashValue(hash, packet.e_o_s);
        hash = hashValue(hash, (long long)doubleBits(vorbis_granule_time(&dsp, packet.granulepos)));
        if (decoding)
        {
          float** pcm;
          int got;
          hash = hashValue(hash, vorbis_packet_blocksize(&decodeInfo, &packet));
          /* (a packet in seven only tracked, as vorbisfile's seeks take one) */
          if (packets % 7 == 3)
            result = vorbis_synthesis_trackonly(&decodeBlock, &packet);
          else
            result = vorbis_synthesis(&decodeBlock, &packet);
          hash = hashValue(hash, result);
          if (result == 0)
            hash = hashValue(hash, vorbis_synthesis_blockin(&decodeDsp, &decodeBlock));
          while ((got = vorbis_synthesis_pcmout(&decodeDsp, &pcm)) > 0)
          {
            int c;
            for (c = 0; c < decodeInfo.channels; ++c)
              decoded = hashSamples(decoded, pcm[c], got);
            decodedSamples += got;
            vorbis_synthesis_read(&decodeDsp, got);
          }
          if (packets % 50 == 25)
          {
            got = vorbis_synthesis_lapout(&decodeDsp, &pcm);
            decoded = hashValue(decoded, got);
            hash = hashValue(hash, vorbis_synthesis_restart(&decodeDsp));
          }
        }
        ogg_stream_packetin(&stream, &packet);
        while (ogg_stream_pageout(&stream, &page) != 0)
        {
          append(out, page.header, page.header_len);
          append(out, page.body, page.body_len);
          if (ogg_page_eos(&page))
            ended = 1;
        }
      }
    }
  }
  printf("encode %s: %d channels at %ld, mode %d: %ld packets, %ld bytes, nominal %ld, %016llx; decoded %ld samples, %016llx\n",
         name, sound->channels, sound->rate, setting->mode, packets, out->size, info.bitrate_nominal, hash, decodedSamples, decoded);
  if (decoding)
  {
    vorbis_block_clear(&decodeBlock);
    vorbis_dsp_clear(&decodeDsp);
  }
  vorbis_comment_clear(&decodeComment);
  vorbis_info_clear(&decodeInfo);
  ogg_stream_clear(&stream);
  vorbis_block_clear(&block);
  vorbis_dsp_clear(&dsp);
  vorbis_comment_clear(&comment);
  vorbis_info_clear(&info);
  return 0;
}

/* Every setting encodes a sound; the streams, chained into one file, are read back through
   vorbisfile, seekable and not, seeked across their links, and crosslapped. */
static void encoder(void)
{
  Bytes chain = {NULL, 0, 0};
  Memory memory;
  OggVorbis_File file, other;
  Reading reading;
  unsigned long long hash = 0xCBF29CE484222325ull;
  int i, result;
  printf("%s\n", vorbis_version_string());
  for (i = 0; i < (int)(sizeof(settings) / sizeof(settings[0])); ++i)
  {
    Sound sound;
    Bytes stream = {NULL, 0, 0};
    char name[32];
    long samples = settings[i].rate / 2 + (long)(nextRandom() % (unsigned int)settings[i].rate);
    sprintf(name, "setting %d", i);
    makeSound(&sound, settings[i].channels, settings[i].rate, samples);
    if (encode(name, &settings[i], &sound, 1000 + i, &stream) == 0 && i % 3 != 2)
      append(&chain, stream.data, stream.size);
    freeSound(&sound);
    free(stream.data);
  }
  openMemory(&memory, chain.data, chain.size, 0);
  result = ov_open_callbacks(&memory, &file, NULL, 0, seekableMemory);
  printf("chain: %ld bytes, open %d\n", chain.size, result);
  if (result == 0)
  {
    hash = describe(&file, hash);
    startReading(&reading);
    readSamples(&file, &reading, -1, -1);
    printf("chain: %ld links, %lld samples, %ld reads, error %d, %016llx, %016llx\n", ov_streams(&file), reading.samples, reading.reads,
           reading.error, hash, reading.hash);
    hash = seeks(&file, hash, 40, -1);
    hash = seeks(&file, hash, 20, 2 | 4);
    printf("chain seeks: %016llx\n", hash);
    for (i = 0; i < 6; ++i)
    {
      Memory otherMemory;
      ogg_int64_t at = (ov_pcm_total(&file, -1) * (ogg_int64_t)(nextRandom() % 1000)) / 1000;
      openMemory(&otherMemory, chain.data, chain.size, 0);
      if (ov_open_callbacks(&otherMemory, &other, NULL, 0, seekableMemory) != 0)
        continue;
      result = ov_pcm_seek(&other, at);
      hash = hashValue(hash, result);
      startReading(&reading);
      readSamples(&file, &reading, -1, 1 + (long long)(nextRandom() % 5000));
      result = lapClear(&file, ov_pcm_tell(&file)) && lapClear(&other, at) ? ov_crosslap(&file, &other) : 1;
      hash = hashValue(hash, result);
      readSamples(&other, &reading, -1, 1 + (long long)(nextRandom() % 5000));
      hash = hashValue(hash, (long long)reading.hash);
      ov_clear(&other);
      printf("chain crosslap %d: %d at %lld, %016llx\n", i, result, (long long)at, hash);
    }
    ov_clear(&file);
  }
  openMemory(&memory, chain.data, chain.size, 1);
  result = ov_open_callbacks(&memory, &file, NULL, 0, streamedMemory);
  if (result == 0)
  {
    int seek;
    hash = describe(&file, 0xCBF29CE484222325ull);
    startReading(&reading);
    readSamples(&file, &reading, 2 | 4, -1);
    seek = ov_pcm_seek(&file, 10);
    printf("chain streamed: %lld samples, %ld reads, error %d, seek %d, %016llx, %016llx\n", reading.samples, reading.reads, reading.error,
           seek, hash, reading.hash);
    ov_clear(&file);
  }
  printf("chain streamed: open %d, %d closes\n", result, memory.closes);
  free(chain.data);
}

/* Reads a whole file into memory. */
static int readFile(const char* path, Bytes* bytes)
{
  FILE* f = fopen(path, "rb");
  unsigned char buffer[65536];
  size_t n;
  if (!f)
    return 0;
  while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0)
    append(bytes, buffer, (long)n);
  fclose(f);
  return 1;
}

/* One file as the game reads it (ov_test_callbacks, then ov_open_callbacks, ov_read_float), with
   what its index adds (the comment at the top). */
static void file(const char* path, long index)
{
  Bytes bytes = {NULL, 0, 0};
  Memory memory;
  OggVorbis_File vf;
  Reading reading;
  unsigned long long hash = 0xCBF29CE484222325ull;
  int format = index % 3 == 1 ? (int)(nextRandom() % 8) : -1;
  int streamed = index % 5 == 2;
  int result;
  int channels;
  long rate;
  if (!readFile(path, &bytes))
  {
    printf("%s: cannot open\n", path);
    return;
  }
  openMemory(&memory, bytes.data, bytes.size, index % 2);
  result = ov_test_callbacks(&memory, &vf, NULL, 0, streamed ? streamedMemory : seekableMemory);
  hash = hashValue(hash, result);
  if (result == 0)
    ov_clear(&vf);
  openMemory(&memory, bytes.data, bytes.size, index % 2);
  if (index % 6 == 0)
  {
    result = ov_test_callbacks(&memory, &vf, NULL, 0, streamed ? streamedMemory : seekableMemory);
    if (result == 0)
      result = ov_test_open(&vf);
  }
  else
    result = ov_open_callbacks(&memory, &vf, NULL, 0, streamed ? streamedMemory : seekableMemory);
  if (result != 0)
  {
    printf("%s: %ld bytes, open %d\n", path, bytes.size, result);
    free(bytes.data);
    return;
  }
  hash = describe(&vf, hash);
  channels = ov_info(&vf, -1)->channels;
  rate = ov_info(&vf, -1)->rate;
  if (index % 8 == 5)
  {
    hash = hashValue(hash, ov_halfrate(&vf, 1));
    hash = hashValue(hash, ov_halfrate_p(&vf));
  }
  /* (as SDL_mixer's VORBIS_init_audio: a seek to the start, then the length) */
  if (!streamed)
    hash = hashValue(hash, ov_raw_seek(&vf, 0));
  startReading(&reading);
  readSamples(&vf, &reading, format, -1);
  hash = hashValue(hash, ov_pcm_tell(&vf));
  hash = hashValue(hash, ov_raw_tell(&vf));
  if (index % 4 == 3)
    hash = seeks(&vf, hash, streamed ? 2 : 12, format);
  if (index % 100 == 50 && !streamed)
  {
    Sound sound;
    Bytes encoded = {NULL, 0, 0};
    Setting setting = {0, 0, 0, 0.3f, 0, 0, 0};
    hash = hashValue(hash, ov_pcm_seek(&vf, 0));
    decodeStart(&vf, &sound, 3 * rate / 2);
    if (sound.samples > 0)
      encode(path, &setting, &sound, (int)index, &encoded);
    freeSound(&sound);
    free(encoded.data);
  }
  ov_clear(&vf);
  printf("%s: %ld bytes, %d channels at %ld, %lld samples, %ld holes, error %d, format %d, %d closes, %016llx, %016llx\n", path, bytes.size,
         channels, rate, reading.samples, reading.holes, reading.error, format, memory.closes, hash, reading.hash);
  if (index % 16 == 9)
  {
    /* Damaged: bytes changed past the headers' first page, then the file cut short. */
    long changes = 1 + (long)(nextRandom() % 12);
    long c;
    for (c = 0; c < changes && bytes.size > 64; ++c)
    {
      long at = 58 + (long)(nextRandom() % (unsigned int)(bytes.size - 58));
      bytes.data[at] ^= (unsigned char)(1 + nextRandom() % 255);
    }
    for (c = 0; c < 2; ++c)
    {
      long size = c == 0 ? bytes.size : (long)(nextRandom() % (unsigned int)bytes.size);
      openMemory(&memory, bytes.data, size, 0);
      result = ov_open_callbacks(&memory, &vf, NULL, 0, seekableMemory);
      startReading(&reading);
      if (result == 0)
      {
        hash = describe(&vf, 0xCBF29CE484222325ull);
        readSamples(&vf, &reading, -1, -1);
        ov_clear(&vf);
      }
      printf("%s damaged %ld, %ld bytes: open %d, %lld samples, %ld holes, error %d, %016llx\n", path, c, size, result, reading.samples,
             reading.holes, reading.error, reading.hash);
    }
  }
  free(bytes.data);
}

/* Every 7th file opened from its file: ov_fopen, ov_open with a FILE*, ov_open_callbacks with the
   header's OV_CALLBACKS_NOCLOSE, ov_test with a FILE*. */
static void fromFile(const char* path, long index)
{
  OggVorbis_File vf;
  Reading reading;
  int way = (int)((index / 7) % 4);
  int result;
  FILE* f = NULL;
  if (way == 0)
    result = ov_fopen(path, &vf);
  else
  {
    f = fopen(path, "rb");
    if (!f)
      return;
    if (way == 1)
      result = ov_open(f, &vf, NULL, 0);
    else if (way == 2)
      result = ov_open_callbacks(f, &vf, NULL, 0, OV_CALLBACKS_NOCLOSE);
    else
    {
      result = ov_test(f, &vf, NULL, 0);
      if (result == 0)
        result = ov_test_open(&vf);
    }
  }
  startReading(&reading);
  if (result == 0)
  {
    readSamples(&vf, &reading, -1, 1 + (long long)(nextRandom() % 100000));
    reading.hash = seeks(&vf, reading.hash, 3, -1);
    ov_clear(&vf);
  }
  else if (way == 1 || way == 3)
    fclose(f);
  if (way == 2)
    fclose(f);
  printf("%s from its file, way %d: open %d, %lld samples, error %d, %016llx\n", path, way, result, reading.samples, reading.error, reading.hash);
}

int main(int argc, char** argv)
{
  char line[4096];
  long index = 0;
  FILE* list;
  encoder();
  if (argc < 2)
    return 0;
  list = fopen(argv[1], "r");
  if (!list)
  {
    printf("cannot open %s\n", argv[1]);
    return 1;
  }
  while (fgets(line, sizeof(line), list))
  {
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
      line[--n] = 0;
    if (n == 0)
      continue;
    file(line, index);
    if (index % 7 == 4)
      fromFile(line, index);
    ++index;
  }
  fclose(list);
  return 0;
}
