/* sdl-mixer's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once
   with the C library and once converted with it, it must print the same bytes. SDL_mixer turns the game's
   .ogg files into what the player hears: it loads them (predecoded, as the game's samples are, or read as
   they play, as its music is), mixes them on tracks and groups, and decodes queued sounds. It runs:
   - the library's own data: its version, its decoders and its parameter checks;
   - generated files of each format SDL_mixer reads, from memory: WAV (8-, 16-, 24- and 32-bit PCM, 32- and
     64-bit float, A-law, mu-law, MS and IMA ADPCM, WAVE_FORMAT_EXTENSIBLE with channel masks it remaps;
     smpl loops, LIST INFO and id3 chunks, odd chunks, damaged headers), Ogg Vorbis (vorbisenc: 1 to 8
     channels, loop comments in each form, metadata, chained links of other channels and rates) and Ogg
     Opus (1, 2 and 6 channels, loops, chained links), and files wrapped in the tags MIX_ReadMetadataTags
     reads (ID3v2.2, 2.3 and 2.4 in each text encoding, with extended headers, footers and padding; APEv1
     and APEv2 at either end; ID3v1 and 1.1, Lyrics3 v1 and v2, MusicMatch; also read as the bytes between
     them, so that each tag's length shows): each loaded, predecoded, played, decoded by a MIX_AudioDecoder
     to other formats, streamed and seeked: from memory, and from a stream of the game's kind (SDL_OpenIO's
     size, seek and read, as SDLIOStreamToPackagePathAdapter streams its music);
   - raw PCM in each SDL format (MIX_LoadRawAudio, its NoCopy and IO forms, MIX_SetTrackRawIOStream) and
     sine waves;
   - mixers of 1 to 8 channels at several rates and formats, with tracks of each kind of input and each
     option of MIX_PlayTrack, gains, frequency ratios, channel maps, stereo gains, 3D positions around the
     listener (each speaker layout), tags, groups, every callback (one restarts its track, one destroys it),
     fades, pauses, loops and positions, the output of each step hashed;
   - the edges: MIX_LoadAudioNoCopy, MIX_SetTrackAudioStream, options out of range (negative times, a fade-in
     from a gain above 1), tags no track has, decoders and groups destroyed in the order they were made, and
     fades in and out of each layout of 3 to 8 channels;
   - every .ogg file the list file names (one path per line), as the game plays it (SampleSDL:
     MIX_LoadAudio_IO, predecoded; SoundInstanceSDL: a track with the game's options, gains and speeds;
     QueuedSoundInstanceSDL: MIX_CreateAudioDecoder_IO and MIX_DecodeAudio into the audio stream a track
     plays; StreamInstanceSDL: MIX_SetTrackIOStream), its properties, duration, positions and a hash of what
     it plays.
   Where C reads memory it never wrote, the harness keeps away (the outputs could not match): SDL_mixer's sine
   decoder hands on 256 samples when fewer are left (the finite sines here end on a whole block), its A-law and
   mu-law reader writes past its stack buffer when it reads more than a byte at once (these files are read a
   byte at a time, through a smpl loop of each frame), its tag readers copy text that has no end inside its
   field (each field here has one), its Vorbis reader at a loop's end in a chained file hands on the samples
   ov_read_float gave it before it seeked back, which a seek into another link has freed (the chained files
   have no loop comments), a stereo track on a mono mixer writes a sample past the mix buffer (stereo gains go
   to mixers of two channels and more), and SDL3's audio queue converts what it read with the channel map of
   the track it read from, which reading past that track's end has freed when the queue already keeps 8 spare
   tracks (SDL_ReadFromAudioQueue): a Vorbis link gets a map when it changes the format to 3, 5, 6, 7 or 8
   channels, and each such link here is 64 frames, one block of VORBIS_decode, so that no read goes past it
   (the WAV files' tracks with a map are read past too, and each went to the spares). Nor does it trip an
   SDL_assert, which the C build at -O0 checks and the kpp build checks as kpp's assert: OPUS_decode's counts
   the frames of a loop back with the channels of the link before (a chained Opus file of fewer channels after
   more is streamed without a loop), and a track's output stream takes no more than 8 channels.

     sdl-mixer LISTFILE > output.txt (harness.cmd sdl-mixer builds and compares both) */
#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>
#include <opus_multistream.h>
#include <ogg/ogg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long long state = 0x9E3779B97F4A7C15ull;

static unsigned long long nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return state;
}

static unsigned int below(unsigned int n) { return (unsigned int)(nextRandom() % n); }

#define FNV 0xCBF29CE484222325ull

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

/* A float's bits, which print the same from any printf. */
static unsigned int floatBits(float value)
{
  unsigned int bits;
  memcpy(&bits, &value, 4);
  return bits;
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

static void append16be(Buffer* buffer, int value)
{
  appendByte(buffer, (value >> 8) & 0xFF);
  appendByte(buffer, value & 0xFF);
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

static void appendRepeated(Buffer* buffer, int value, long count)
{
  long i;
  for (i = 0; i < count; i++)
    appendByte(buffer, value);
}

static void appendBuffer(Buffer* buffer, const Buffer* other) { append(buffer, other->data, other->size); }

/* Writes a little-endian 32-bit value over the bytes at offset. */
static void put32(Buffer* buffer, long offset, unsigned long value)
{
  int i;
  for (i = 0; i < 4; i++)
    buffer->data[offset + i] = (unsigned char)((value >> (8 * i)) & 0xFF);
}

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

/* One channel's sound, 16-bit: silence, a tone, a sweep, noise, a tone in noise, clicks, a square or a faint hum. */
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

#define MOST_CHANNELS 8

/* Voices for each channel, of kinds that start from first. */
static void startVoices(Voice* voices, int channels, int first)
{
  int c;
  for (c = 0; c < channels; c++)
    startVoice(&voices[c], 1 + (first + c * 3) % 7);
}

/* ---- What it prints ---- */

/* A text with its bytes outside printable ASCII escaped, at most 120 of them. */
static void printEscaped(const char* text)
{
  int i;
  if (text == NULL)
  {
    printf("(null)");
    return;
  }
  putchar('"');
  for (i = 0; text[i] != 0 && i < 120; i++)
  {
    unsigned char c = (unsigned char)text[i];
    if (c < 32 || c > 126 || c == '"' || c == '\\')
      printf("\\x%02x", (unsigned int)c);
    else
      putchar(c);
  }
  if (text[i] != 0)
    printf("...");
  putchar('"');
}

static void printError(void)
{
  printf(" error ");
  printEscaped(SDL_GetError());
  printf("\n");
}

static void printSpec(const SDL_AudioSpec* spec) { printf("format 0x%x, %d channels, %d Hz", (unsigned int)spec->format, spec->channels, spec->freq); }

/* A set of properties, by name in byte order: printed, or only hashed. Pointers print whether they are set. */
#define MOST_PROPERTIES 64

typedef struct
{
  char* names[MOST_PROPERTIES];
  int count;
} Names;

static void SDLCALL collectName(void* userdata, SDL_PropertiesID props, const char* name)
{
  Names* names = (Names*)userdata;
  (void)props;
  if (names->count < MOST_PROPERTIES)
    names->names[names->count++] = SDL_strdup(name);
}

static unsigned long long propertiesHash(SDL_PropertiesID props, int print, const char* indent)
{
  Names names;
  unsigned long long hash = FNV;
  int i, j;
  names.count = 0;
  if (props == 0)
  {
    if (print)
      printf("%sno properties\n", indent);
    return hashValue(hash, 0);
  }
  SDL_EnumerateProperties(props, collectName, &names);
  for (i = 1; i < names.count; i++)
    for (j = i; j > 0 && strcmp(names.names[j - 1], names.names[j]) > 0; j--)
    {
      char* swap = names.names[j];
      names.names[j] = names.names[j - 1];
      names.names[j - 1] = swap;
    }
  for (i = 0; i < names.count; i++)
  {
    const char* name = names.names[i];
    SDL_PropertyType type = SDL_GetPropertyType(props, name);
    hash = hashText(hash, name);
    hash = hashValue(hash, (long long)type);
    if (print)
      printf("%s%s = ", indent, name);
    switch (type)
    {
    case SDL_PROPERTY_TYPE_STRING:
    {
      const char* value = SDL_GetStringProperty(props, name, NULL);
      hash = hashText(hash, value);
      if (print)
        printEscaped(value);
      break;
    }
    case SDL_PROPERTY_TYPE_NUMBER:
    {
      long long value = (long long)SDL_GetNumberProperty(props, name, 0);
      hash = hashValue(hash, value);
      if (print)
        printf("%lld", value);
      break;
    }
    case SDL_PROPERTY_TYPE_FLOAT:
    {
      unsigned int bits = floatBits(SDL_GetFloatProperty(props, name, 0.0f));
      hash = hashValue(hash, (long long)bits);
      if (print)
        printf("float 0x%08x", bits);
      break;
    }
    case SDL_PROPERTY_TYPE_BOOLEAN:
    {
      int value = SDL_GetBooleanProperty(props, name, false) ? 1 : 0;
      hash = hashValue(hash, value);
      if (print)
        printf("%s", value ? "true" : "false");
      break;
    }
    case SDL_PROPERTY_TYPE_POINTER:
    {
      int set = SDL_GetPointerProperty(props, name, NULL) != NULL;
      hash = hashValue(hash, set);
      if (print)
        printf("pointer %s", set ? "set" : "null");
      break;
    }
    default:
      if (print)
        printf("type %d", (int)type);
      break;
    }
    if (print)
      printf("\n");
    SDL_free(names.names[i]);
  }
  return hash;
}

/* ---- Files it makes ---- */

/* A WAV file: RIFF, its chunks, and the RIFF length written at the end. */
static void wavBegin(Buffer* file)
{
  appendText(file, "RIFF");
  append32(file, 0);
  appendText(file, "WAVE");
}

static void wavChunk(Buffer* file, const char* id, const Buffer* data)
{
  appendText(file, id);
  append32(file, (unsigned long)data->size);
  appendBuffer(file, data);
  if (data->size & 1)
    appendByte(file, 0);
}

static void wavEnd(Buffer* file) { put32(file, 4, (unsigned long)(file->size - 8)); }

/* The fmt chunk's 16 bytes. */
static void fmtBase(Buffer* fmt, int encoding, int channels, long rate, int blockAlign, int bits)
{
  append16(fmt, encoding);
  append16(fmt, channels);
  append32(fmt, (unsigned long)rate);
  append32(fmt, (unsigned long)(rate * blockAlign));
  append16(fmt, blockAlign);
  append16(fmt, bits);
}

/* WAVE_FORMAT_EXTENSIBLE's 40 bytes: the subformat's code in a KSDATAFORMAT GUID. */
static void fmtExtensible(Buffer* fmt, int code, int channels, long rate, int blockAlign, int bits, unsigned long mask)
{
  static const unsigned char guidTail[12] = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
  fmtBase(fmt, 0xFFFE, channels, rate, blockAlign, bits);
  append16(fmt, 22);
  append16(fmt, bits);
  append32(fmt, mask);
  append32(fmt, (unsigned long)code);
  append(fmt, guidTail, 12);
}

enum
{
  SAMPLE_U8,
  SAMPLE_S16,
  SAMPLE_S24,
  SAMPLE_S32,
  SAMPLE_F32,
  SAMPLE_F64,
  SAMPLE_BYTE
};

/* Frames of sound in a sample format, little-endian: the voices' 16-bit values widened (with random low
   bits) or narrowed, exactly; SAMPLE_BYTE is any byte (A-law, mu-law). */
static void appendFrames(Buffer* data, int format, int channels, long frames, int kind)
{
  Voice voices[MOST_CHANNELS];
  long i;
  int c;
  startVoices(voices, channels, kind);
  for (i = 0; i < frames; i++)
    for (c = 0; c < channels; c++)
    {
      long value = voiceSample(&voices[c]);
      switch (format)
      {
      case SAMPLE_U8:
        appendByte(data, (int)((value >> 8) + 128));
        break;
      case SAMPLE_S16:
        append16(data, (int)(value & 0xFFFF));
        break;
      case SAMPLE_S24:
      {
        unsigned long bits = ((unsigned long)value << 8) | (unsigned long)below(256);
        appendByte(data, (int)(bits & 0xFF));
        appendByte(data, (int)((bits >> 8) & 0xFF));
        appendByte(data, (int)((bits >> 16) & 0xFF));
        break;
      }
      case SAMPLE_S32:
        append32(data, ((unsigned long)value << 16) | (unsigned long)below(65536));
        break;
      case SAMPLE_F32:
      {
        float f = (float)value / 32768.0f;
        unsigned int bits;
        memcpy(&bits, &f, 4);
        append32(data, bits);
        break;
      }
      case SAMPLE_F64:
      {
        double d = (double)value / 32768.0;
        unsigned long long bits;
        memcpy(&bits, &d, 8);
        append32(data, (unsigned long)(bits & 0xFFFFFFFFu));
        append32(data, (unsigned long)(bits >> 32));
        break;
      }
      default:
        appendByte(data, (int)below(256));
        break;
      }
    }
}

/* A PCM WAV of the sample format's bits. */
static void pcmWav(Buffer* file, int encoding, int format, int bits, int channels, long rate, long frames, int kind)
{
  Buffer fmt = {NULL, 0, 0}, data = {NULL, 0, 0};
  fmtBase(&fmt, encoding, channels, rate, channels * bits / 8, bits);
  appendFrames(&data, format, channels, frames, kind);
  wavBegin(file);
  wavChunk(file, "fmt ", &fmt);
  wavChunk(file, "data", &data);
  wavEnd(file);
  release(&fmt);
  release(&data);
}

/* MS ADPCM blocks: each a valid header (a predictor below the coefficients' count, a delta, two samples)
   and random nibbles; the last block shortened by cut bytes. */
static void msAdpcmData(Buffer* data, int channels, int blockAlign, int blocks, int predictors, int cut)
{
  int b, c, i;
  for (b = 0; b < blocks; b++)
  {
    long start = data->size;
    for (c = 0; c < channels; c++)
      appendByte(data, (int)below((unsigned int)predictors));
    for (c = 0; c < channels; c++)
      append16(data, 16 + (int)below(3000));
    for (c = 0; c < channels; c++)
      append16(data, (int)(below(65536) & 0xFFFF));
    for (c = 0; c < channels; c++)
      append16(data, (int)(below(65536) & 0xFFFF));
    for (i = channels * 7; i < blockAlign; i++)
      appendByte(data, (int)below(256));
    if (b == blocks - 1 && cut > 0)
      data->size = start + blockAlign - cut;
  }
}

/* The MS ADPCM fmt chunk: the seven preset coefficient pairs, and more of the writer's own. */
static void msAdpcmFmt(Buffer* fmt, int channels, long rate, int blockAlign, int samplesPerBlock, int coefficients)
{
  static const int presets[14] = {256, 0, 512, -256, 0, 0, 192, 64, 240, 0, 460, -208, 392, -232};
  int i;
  fmtBase(fmt, 2, channels, rate, blockAlign, 4);
  append16(fmt, 4 + coefficients * 4);
  append16(fmt, samplesPerBlock);
  append16(fmt, coefficients);
  for (i = 0; i < coefficients * 2; i++)
    append16(fmt, (i < 14 ? presets[i] : (int)below(1024) - 512) & 0xFFFF);
}

/* IMA ADPCM blocks: a header for each channel (a sample, a step index, a zero), random nibbles. */
static void imaAdpcmData(Buffer* data, int channels, int blockAlign, int blocks, int cut)
{
  int b, c, i;
  for (b = 0; b < blocks; b++)
  {
    long start = data->size;
    for (c = 0; c < channels; c++)
    {
      append16(data, (int)(below(65536) & 0xFFFF));
      appendByte(data, (int)below(89));
      appendByte(data, 0);
    }
    for (i = channels * 4; i < blockAlign; i++)
      appendByte(data, (int)below(256));
    if (b == blocks - 1 && cut > 0)
      data->size = start + blockAlign - cut;
  }
}

static void imaAdpcmFmt(Buffer* fmt, int channels, long rate, int blockAlign, int samplesPerBlock)
{
  fmtBase(fmt, 0x11, channels, rate, blockAlign, 4);
  append16(fmt, 2);
  append16(fmt, samplesPerBlock);
}

/* A smpl chunk with these loops: (type, start, end inclusive, play count) each. */
static void smplChunk(Buffer* file, const long* loops, int count)
{
  Buffer smpl = {NULL, 0, 0};
  int i;
  for (i = 0; i < 7; i++)
    append32(&smpl, (unsigned long)(i == 2 ? 22675 : 0));
  append32(&smpl, (unsigned long)count);
  append32(&smpl, 0);
  for (i = 0; i < count; i++)
  {
    append32(&smpl, (unsigned long)i);
    append32(&smpl, (unsigned long)loops[i * 4]);
    append32(&smpl, (unsigned long)loops[i * 4 + 1]);
    append32(&smpl, (unsigned long)loops[i * 4 + 2]);
    append32(&smpl, 0);
    append32(&smpl, (unsigned long)loops[i * 4 + 3]);
  }
  wavChunk(file, "smpl", &smpl);
  release(&smpl);
}

/* A LIST chunk's INFO field, its text ended by a zero inside it; padded to an even length or not. */
static void infoField(Buffer* list, const char* id, const char* text, int pad)
{
  long length = (long)strlen(text) + 1;
  appendText(list, id);
  append32(list, (unsigned long)length);
  append(list, text, length);
  if (pad && (length & 1))
    appendByte(list, 0);
}

/* ---- Tags ---- */

static void appendSynchsafe(Buffer* buffer, unsigned long value)
{
  appendByte(buffer, (int)((value >> 21) & 0x7F));
  appendByte(buffer, (int)((value >> 14) & 0x7F));
  appendByte(buffer, (int)((value >> 7) & 0x7F));
  appendByte(buffer, (int)(value & 0x7F));
}

/* An ID3v2 text frame's data in an encoding: 0 Latin-1, 1 UTF-16 with a little-endian byte order mark, 4 the same
   big-endian, 2 UTF-16BE without one, 3 UTF-8; text is Latin-1 (UTF-8 written from it), ended by a zero. */
static void id3Text(Buffer* frame, int encoding, const char* text)
{
  const unsigned char* t = (const unsigned char*)text;
  int i;
  appendByte(frame, encoding == 4 ? 1 : encoding);
  if (encoding == 1)
  {
    appendByte(frame, 0xFF);
    appendByte(frame, 0xFE);
  }
  if (encoding == 4)
  {
    appendByte(frame, 0xFE);
    appendByte(frame, 0xFF);
  }
  for (i = 0; t[i] != 0; i++)
    switch (encoding)
    {
    case 0:
      appendByte(frame, t[i]);
      break;
    case 1:
      append16(frame, t[i]);
      break;
    case 2:
    case 4:
      append16be(frame, t[i]);
      break;
    default:
      if (t[i] < 0x80)
        appendByte(frame, t[i]);
      else
      {
        appendByte(frame, 0xC0 | (t[i] >> 6));
        appendByte(frame, 0x80 | (t[i] & 0x3F));
      }
      break;
    }
  if (encoding == 0 || encoding == 3)
    appendByte(frame, 0);
  else
    append16(frame, 0);
}

/* An ID3v2 frame: version 2's three-letter ids and 24-bit sizes, 3's 32-bit sizes, 4's synchsafe ones. */
static void id3Frame(Buffer* tag, int version, const char* id, const Buffer* data)
{
  appendText(tag, id);
  if (version == 2)
  {
    appendByte(tag, (int)((data->size >> 16) & 0xFF));
    appendByte(tag, (int)((data->size >> 8) & 0xFF));
    appendByte(tag, (int)(data->size & 0xFF));
  }
  else
  {
    if (version == 4)
      appendSynchsafe(tag, (unsigned long)data->size);
    else
      append32be(tag, (unsigned long)data->size);
    append16(tag, 0);
  }
  appendBuffer(tag, data);
}

static void id3TextFrame(Buffer* tag, int version, const char* id, int encoding, const char* text)
{
  Buffer data = {NULL, 0, 0};
  id3Text(&data, encoding, text);
  id3Frame(tag, version, id, &data);
  release(&data);
}

/* An ID3v2 tag around its frames: the header (flags: 0x40 an extended header, 0x10 a footer), the frames, padding,
   the footer. */
static void id3Tag(Buffer* out, int version, int flags, const Buffer* frames, int padding)
{
  long size = frames->size + padding + ((flags & 0x40) ? 6 : 0);
  appendText(out, "ID3");
  appendByte(out, version);
  appendByte(out, 0);
  appendByte(out, flags);
  appendSynchsafe(out, (unsigned long)size);
  if (flags & 0x40)
  {
    appendSynchsafe(out, 6);
    appendByte(out, 1);
    appendByte(out, 0);
  }
  appendBuffer(out, frames);
  appendRepeated(out, 0, padding);
  if (flags & 0x10)
  {
    appendText(out, "3DI");
    appendByte(out, version);
    appendByte(out, 0);
    appendByte(out, flags);
    appendSynchsafe(out, (unsigned long)size);
  }
}

/* An APE tag's item: its value's size, flags, the key and its zero, the value. */
static void apeItem(Buffer* items, const char* key, const char* value, long valueLength)
{
  append32(items, (unsigned long)valueLength);
  append32(items, 0);
  append(items, key, (long)strlen(key) + 1);
  append(items, value, valueLength);
}

/* An APE header or footer: version 1000 or 2000, the size of the items and the footer, flags. */
static void apeHeader(Buffer* out, unsigned long version, long itemsSize, int count, unsigned long flags)
{
  appendText(out, "APETAGEX");
  append32(out, version);
  append32(out, (unsigned long)(itemsSize + 32));
  append32(out, (unsigned long)count);
  append32(out, flags);
  appendRepeated(out, 0, 8);
}

/* The APE items the tags carry: a list of values with zeros between them, the standard keys, odd ones. */
static int apeItems(Buffer* items, int variant)
{
  static const char list[] = "first\0second\0third";
  char year[8];
  int count = 0;
  apeItem(items, "Title", variant ? "Title from APE, second" : "Title from APE", variant ? 22 : 14);
  count++;
  apeItem(items, "Artist", "APE artist", 10);
  count++;
  apeItem(items, "ALBUM", list, (long)sizeof(list) - 1);
  count++;
  sprintf(year, "%d", 1990 + variant);
  apeItem(items, "Year", year, (long)strlen(year));
  count++;
  apeItem(items, "Track", variant ? "7/9" : "12", variant ? 3 : 2);
  count++;
  apeItem(items, "Copyright", "(c) nobody", 10);
  count++;
  apeItem(items, "Empty", "", 0);
  count++;
  return count;
}

/* An ID3v1 tag: 128 bytes; v1.1 has the track in the comment's last byte. */
static void id3v1Tag(Buffer* out, const char* title, const char* artist, int track, int spaces)
{
  unsigned char tag[128];
  memset(tag, spaces ? ' ' : 0, sizeof(tag));
  memcpy(tag, "TAG", 3);
  memcpy(tag + 3, title, strlen(title));
  memcpy(tag + 33, artist, strlen(artist));
  memcpy(tag + 63, "Album \xE9t\xE9", 10);
  memcpy(tag + 93, "2001", 4);
  memcpy(tag + 97, "a comment", 9);
  if (track >= 0)
  {
    tag[125] = 0;
    tag[126] = (unsigned char)track;
  }
  tag[127] = 17;
  append(out, tag, 128);
}

static void lyrics3v2(Buffer* out)
{
  Buffer body = {NULL, 0, 0};
  char size[8];
  appendText(&body, "LYRICSBEGIN");
  appendText(&body, "IND00002");
  appendText(&body, "10");
  appendText(&body, "LYR00023[00:01]la la la\r\nla la");
  appendText(&body, "ETT00006A song");
  sprintf(size, "%06ld", body.size);
  appendBuffer(out, &body);
  appendText(out, size);
  appendText(out, "LYRICS200");
  release(&body);
}

static void lyrics3v1(Buffer* out)
{
  appendText(out, "LYRICSBEGIN");
  appendText(out, "Some words\r\nmore words");
  appendText(out, "LYRICSEND");
}

/* A MusicMatch tag (id3lib's musicmatch.txt), as SDL_mixer measures it: an optional header, the image's extension,
   size and bytes, four zeros, the version information, the metadata, the offsets and the footer. */
static void musicMatch(Buffer* out, int header)
{
  static const char sync[10] = {'1', '8', '2', '7', '3', '6', '4', '5', 0, 0};
  int i;
  if (header)
  {
    append(out, sync, 10);
    appendRepeated(out, 'x', 20);
    appendRepeated(out, ' ', 226);
  }
  appendText(out, "jpg ");
  append32(out, 8);
  for (i = 0; i < 8; i++)
    appendByte(out, i * 31);
  append32(out, 0);
  append(out, sync, 10);
  appendText(out, "3.00 version info...");
  appendRepeated(out, ' ', 226);
  for (i = 0; i < 7868; i++)
    appendByte(out, 'a' + i % 26);
  append32(out, 100);
  append32(out, 0);
  append32(out, 0);
  append32(out, 120);
  append32(out, 0);
  appendText(out, "Brava Software Inc.             3.00            ");
}

/* ---- Ogg files ---- */

static void appendPage(Buffer* out, const ogg_page* page)
{
  append(out, page->header, page->header_len);
  append(out, page->body, page->body_len);
}

/* An Ogg Vorbis stream (vorbisenc's VBR mode) of the voices, with these comments. */
static void vorbisStream(Buffer* out, int channels, long rate, long frames, float quality, const char* const* comments, int count,
                         int serial, int kind)
{
  vorbis_info info;
  vorbis_comment comment;
  vorbis_dsp_state dsp;
  vorbis_block block;
  ogg_stream_state stream;
  ogg_packet header, commentHeader, codeHeader, packet;
  ogg_page page;
  Voice voices[MOST_CHANNELS];
  long done = 0;
  int i, c, error;
  vorbis_info_init(&info);
  error = vorbis_encode_init_vbr(&info, channels, rate, quality);
  if (error != 0)
    fail("vorbis_encode_init_vbr", error);
  vorbis_comment_init(&comment);
  for (i = 0; i < count; i++)
    vorbis_comment_add(&comment, comments[i]);
  vorbis_analysis_init(&dsp, &info);
  vorbis_block_init(&dsp, &block);
  ogg_stream_init(&stream, serial);
  vorbis_analysis_headerout(&dsp, &comment, &header, &commentHeader, &codeHeader);
  ogg_stream_packetin(&stream, &header);
  ogg_stream_packetin(&stream, &commentHeader);
  ogg_stream_packetin(&stream, &codeHeader);
  while (ogg_stream_flush(&stream, &page))
    appendPage(out, &page);
  startVoices(voices, channels, kind);
  for (;;)
  {
    long n = frames - done < 1024 ? frames - done : 1024;
    if (n > 0)
    {
      float** buffers = vorbis_analysis_buffer(&dsp, (int)n);
      long k;
      for (k = 0; k < n; k++)
        for (c = 0; c < channels; c++)
          buffers[c][k] = (float)voiceSample(&voices[c]) / 32768.0f;
    }
    vorbis_analysis_wrote(&dsp, (int)n);
    done += n;
    while (vorbis_analysis_blockout(&dsp, &block) == 1)
    {
      vorbis_analysis(&block, NULL);
      vorbis_bitrate_addblock(&block);
      while (vorbis_bitrate_flushpacket(&dsp, &packet))
      {
        ogg_stream_packetin(&stream, &packet);
        while (ogg_stream_pageout(&stream, &page))
          appendPage(out, &page);
      }
    }
    if (n == 0)
      break;
  }
  while (ogg_stream_flush(&stream, &page))
    appendPage(out, &page);
  ogg_stream_clear(&stream);
  vorbis_block_clear(&block);
  vorbis_dsp_clear(&dsp);
  vorbis_comment_clear(&comment);
  vorbis_info_clear(&info);
}

static void packetIn(ogg_stream_state* stream, unsigned char* data, long bytes, int eos, long long granule, long long number)
{
  ogg_packet packet;
  packet.packet = data;
  packet.bytes = bytes;
  packet.b_o_s = number == 0;
  packet.e_o_s = eos;
  packet.granulepos = granule;
  packet.packetno = number;
  if (ogg_stream_packetin(stream, &packet) != 0)
    fail("ogg_stream_packetin", 0);
}

/* An Ogg Opus stream (RFC 7845) of the voices: mapping family 0 for one or two channels, 1 (the surround
   encoder's) for more, with these comments. */
static void opusStream(Buffer* out, int channels, long frames, const char* const* comments, int count, int serial, int kind)
{
  static unsigned char packet[4000 * MOST_CHANNELS];
  static float pcm[960 * MOST_CHANNELS];
  OpusMSEncoder* encoder;
  unsigned char mapping[256];
  Voice voices[MOST_CHANNELS];
  Buffer head = {NULL, 0, 0}, tags = {NULL, 0, 0};
  ogg_stream_state stream;
  ogg_page page;
  int streams = 0, coupled = 0, error = 0, i, c;
  opus_int32 lookahead = 0;
  long packets, k, preSkip;
  long long number = 0;
  if (channels > 2)
    encoder = opus_multistream_surround_encoder_create(48000, channels, 1, &streams, &coupled, mapping, OPUS_APPLICATION_AUDIO, &error);
  else
  {
    coupled = channels / 2;
    streams = channels - coupled;
    for (c = 0; c < channels; c++)
      mapping[c] = (unsigned char)c;
    encoder = opus_multistream_encoder_create(48000, channels, streams, coupled, mapping, OPUS_APPLICATION_AUDIO, &error);
  }
  if (encoder == NULL || error != OPUS_OK)
    fail("opus_multistream_encoder_create", error);
  opus_multistream_encoder_ctl(encoder, OPUS_SET_BITRATE_REQUEST, (opus_int32)(48000 * channels));
  opus_multistream_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD_REQUEST, &lookahead);
  preSkip = lookahead;
  appendText(&head, "OpusHead");
  appendByte(&head, 1);
  appendByte(&head, channels);
  append16(&head, (int)preSkip);
  append32(&head, 44100);
  append16(&head, 0);
  appendByte(&head, channels > 2 ? 1 : 0);
  if (channels > 2)
  {
    appendByte(&head, streams);
    appendByte(&head, coupled);
    append(&head, mapping, channels);
  }
  appendText(&tags, "OpusTags");
  append32(&tags, 15);
  appendText(&tags, "harness encoder");
  append32(&tags, (unsigned long)count);
  for (i = 0; i < count; i++)
  {
    append32(&tags, (unsigned long)strlen(comments[i]));
    appendText(&tags, comments[i]);
  }
  ogg_stream_init(&stream, serial);
  packetIn(&stream, head.data, head.size, 0, 0, number++);
  while (ogg_stream_flush(&stream, &page))
    appendPage(out, &page);
  packetIn(&stream, tags.data, tags.size, 0, 0, number++);
  while (ogg_stream_flush(&stream, &page))
    appendPage(out, &page);
  release(&head);
  release(&tags);
  startVoices(voices, channels, kind);
  packets = (lookahead + frames + 959) / 960;
  for (k = 0; k < packets; k++)
  {
    int bytes;
    long long granule = (k + 1) * 960LL;
    for (i = 0; i < 960; i++)
      for (c = 0; c < channels; c++)
      {
        long at = k * 960 + i;
        pcm[i * channels + c] = at < frames ? (float)voiceSample(&voices[c]) / 32768.0f : 0.0f;
      }
    bytes = opus_multistream_encode_float(encoder, pcm, 960, packet, (opus_int32)sizeof(packet));
    if (bytes < 0)
      fail("opus_multistream_encode_float", bytes);
    if (k == packets - 1)
      granule = preSkip + frames;
    packetIn(&stream, packet, bytes, k == packets - 1, granule, number++);
    while (ogg_stream_pageout(&stream, &page))
      appendPage(out, &page);
  }
  while (ogg_stream_flush(&stream, &page))
    appendPage(out, &page);
  ogg_stream_clear(&stream);
  opus_multistream_encoder_destroy(encoder);
}

/* ---- The files ---- */

#define FILES 128
#define NO_DECODE 1 /* loaded alone: A-law and mu-law that cannot be read a byte at a time */
#define NO_LOOP_BACK 2 /* streamed without a loop: looping back from an Opus link of more channels to one of fewer trips
                          OPUS_decode's SDL_assert, which counts the frames with the channels of the link before */

static Buffer files[FILES];
static const char* fileNames[FILES];
static int fileFlags[FILES];
static int fileCount;

static Buffer* newFile(const char* name, int flags)
{
  if (fileCount == FILES)
    fail("too many files", fileCount);
  fileNames[fileCount] = name;
  fileFlags[fileCount] = flags;
  memset(&files[fileCount], 0, sizeof(Buffer));
  return &files[fileCount++];
}

static int findFile(const char* name)
{
  int f;
  for (f = 0; f < fileCount; f++)
    if (strcmp(fileNames[f], name) == 0)
      return f;
  fail(name, 0);
  return 0;
}

/* A file of A-law or mu-law bytes, mono, with a smpl loop of each frame (play count one), so that the decoder reads
   a byte at a time. */
static void xlawWav(Buffer* file, int encoding, long frames, int infiniteLast)
{
  Buffer fmt = {NULL, 0, 0}, data = {NULL, 0, 0};
  long* loops = (long*)malloc(sizeof(long) * 4 * (size_t)frames);
  long i;
  fmtBase(&fmt, encoding, 1, 8000, 1, 8);
  appendFrames(&data, SAMPLE_BYTE, 1, frames, 0);
  for (i = 0; i < frames; i++)
  {
    loops[i * 4] = 0;
    loops[i * 4 + 1] = i;
    loops[i * 4 + 2] = i;
    loops[i * 4 + 3] = infiniteLast && i == frames - 1 ? 0 : 1;
  }
  wavBegin(file);
  wavChunk(file, "fmt ", &fmt);
  wavChunk(file, "data", &data);
  smplChunk(file, loops, (int)frames);
  wavEnd(file);
  free(loops);
  release(&fmt);
  release(&data);
}

static void fmtDataWav(Buffer* file, const Buffer* fmt, const Buffer* data)
{
  wavBegin(file);
  wavChunk(file, "fmt ", fmt);
  wavChunk(file, "data", data);
  wavEnd(file);
}

/* A WAV whose fmt chunk is these bytes, with a little data. */
static void fmtWav(const char* name, const Buffer* fmt, long dataBytes)
{
  Buffer data = {NULL, 0, 0};
  appendFrames(&data, SAMPLE_BYTE, 1, dataBytes, 0);
  fmtDataWav(newFile(name, 0), fmt, &data);
  release(&data);
}

static void extensibleWav(const char* name, int code, int format, int bits, int channels, long rate, unsigned long mask, long frames)
{
  Buffer fmt = {NULL, 0, 0}, data = {NULL, 0, 0};
  fmtExtensible(&fmt, code, channels, rate, channels * bits / 8, bits, mask);
  appendFrames(&data, format, channels, frames, channels);
  fmtDataWav(newFile(name, 0), &fmt, &data);
  release(&fmt);
  release(&data);
}

static void wavFiles(void)
{
  Buffer fmt = {NULL, 0, 0}, data = {NULL, 0, 0}, list = {NULL, 0, 0}, chunk = {NULL, 0, 0}, frames = {NULL, 0, 0};
  Buffer* file;
  pcmWav(newFile("wav u8 mono 8000", 0), 1, SAMPLE_U8, 8, 1, 8000, 3000, 1);
  pcmWav(newFile("wav s16 stereo 44100", 0), 1, SAMPLE_S16, 16, 2, 44100, 9000, 2);
  pcmWav(newFile("wav s24 stereo 48000", 0), 1, SAMPLE_S24, 24, 2, 48000, 5000, 3);
  pcmWav(newFile("wav s32 3 channels 32000", 0), 1, SAMPLE_S32, 32, 3, 32000, 4000, 4);
  pcmWav(newFile("wav f32 4 channels 44100", 0), 3, SAMPLE_F32, 32, 4, 44100, 4000, 5);
  pcmWav(newFile("wav f64 stereo 44100", 0), 3, SAMPLE_F64, 64, 2, 44100, 4000, 6);
  pcmWav(newFile("wav f32 5 channels 96000", 0), 3, SAMPLE_F32, 32, 5, 96000, 6000, 7);
  pcmWav(newFile("wav s16 7 channels 22050", 0), 1, SAMPLE_S16, 16, 7, 22050, 3000, 1);
  pcmWav(newFile("wav s16 8 channels 48000", 0), 1, SAMPLE_S16, 16, 8, 48000, 3000, 2);
  pcmWav(newFile("wav s16 mono 11025 short", 0), 1, SAMPLE_S16, 16, 1, 11025, 7, 3);

  /* LIST INFO: the four fields SDL_mixer reads (one twice), others, padded and not */
  appendText(&list, "INFO");
  infoField(&list, "ISFT", "harness", 1);
  infoField(&list, "INAM", "A title", 1);
  infoField(&list, "IART", "An artist, odd", 0);
  infoField(&list, "ICMT", "a comment", 1);
  infoField(&list, "IALB", "The album", 1);
  infoField(&list, "BCPR", "Copyright line", 1);
  infoField(&list, "INAM", "A second title", 1);
  appendFrames(&data, SAMPLE_S16, 1, 2500, 4);
  fmtBase(&fmt, 1, 1, 22050, 2, 16);
  file = newFile("wav s16 mono 22050 list info", 0);
  wavBegin(file);
  wavChunk(file, "fmt ", &fmt);
  wavChunk(file, "LIST", &list);
  wavChunk(file, "data", &data);
  wavEnd(file);
  /* the same after the data, a LIST of another type, an odd chunk before fmt and a fact chunk */
  file = newFile("wav s16 mono 22050 chunks", 0);
  wavBegin(file);
  appendText(&chunk, "abc");
  wavChunk(file, "junk", &chunk);
  wavChunk(file, "fmt ", &fmt);
  release(&chunk);
  append32(&chunk, 2500);
  wavChunk(file, "fact", &chunk);
  release(&chunk);
  appendText(&chunk, "adtl");
  appendText(&chunk, "labl");
  append32(&chunk, 8);
  append32(&chunk, 1);
  appendText(&chunk, "cue");
  appendByte(&chunk, 0);
  wavChunk(file, "LIST", &chunk);
  release(&chunk);
  wavChunk(file, "data", &data);
  wavChunk(file, "LIST", &list);
  wavEnd(file);
  release(&list);

  /* A-law and mu-law, a byte at a time; and in stereo, loaded alone */
  xlawWav(newFile("wav a-law mono, a loop of each frame", 0), 6, 700, 0);
  xlawWav(newFile("wav mu-law mono, a loop of each frame", 0), 7, 700, 0);
  xlawWav(newFile("wav mu-law mono, the last frame's loop endless", 0), 7, 300, 1);
  release(&fmt);
  release(&data);
  fmtBase(&fmt, 6, 2, 8000, 2, 8);
  appendFrames(&data, SAMPLE_BYTE, 2, 500, 0);
  fmtDataWav(newFile("wav a-law stereo", NO_DECODE), &fmt, &data);
  release(&fmt);
  release(&data);
  fmtBase(&fmt, 7, 1, 16000, 1, 8);
  appendFrames(&data, SAMPLE_BYTE, 1, 500, 0);
  fmtDataWav(newFile("wav mu-law mono", NO_DECODE), &fmt, &data);
  release(&fmt);
  release(&data);

  /* MS ADPCM: mono with the preset coefficients, stereo with two more and a computed block length and a short last
     block */
  msAdpcmFmt(&fmt, 1, 22050, 256, 500, 7);
  msAdpcmData(&data, 1, 256, 6, 7, 0);
  fmtDataWav(newFile("wav ms adpcm mono", 0), &fmt, &data);
  release(&fmt);
  release(&data);
  msAdpcmFmt(&fmt, 2, 44100, 512, 0, 9);
  msAdpcmData(&data, 2, 512, 5, 9, 100);
  fmtDataWav(newFile("wav ms adpcm stereo, short last block", 0), &fmt, &data);
  release(&fmt);
  release(&data);
  msAdpcmFmt(&fmt, 2, 32000, 140, 100, 7);
  msAdpcmData(&data, 2, 140, 9, 7, 0);
  fmtDataWav(newFile("wav ms adpcm stereo, fewer samples than the block holds", 0), &fmt, &data);
  release(&fmt);
  release(&data);

  /* IMA ADPCM: mono, stereo with a short last block, four channels, a computed block length */
  imaAdpcmFmt(&fmt, 1, 22050, 256, 505);
  imaAdpcmData(&data, 1, 256, 5, 0);
  fmtDataWav(newFile("wav ima adpcm mono", 0), &fmt, &data);
  release(&fmt);
  release(&data);
  imaAdpcmFmt(&fmt, 2, 44100, 512, 505);
  imaAdpcmData(&data, 2, 512, 4, 200);
  fmtDataWav(newFile("wav ima adpcm stereo, short last block", 0), &fmt, &data);
  release(&fmt);
  release(&data);
  imaAdpcmFmt(&fmt, 4, 48000, 1024, 0);
  imaAdpcmData(&data, 4, 1024, 3, 0);
  fmtDataWav(newFile("wav ima adpcm 4 channels", 0), &fmt, &data);
  release(&fmt);
  release(&data);
  fmtExtensible(&fmt, 0x11, 2, 22050, 256, 4, 3);
  imaAdpcmData(&data, 2, 256, 4, 0);
  fmtDataWav(newFile("wav ima adpcm extensible", 0), &fmt, &data);
  release(&fmt);
  release(&data);

  /* WAVE_FORMAT_EXTENSIBLE: the standard masks, and masks SDL_mixer remaps or drops channels of */
  extensibleWav("wav extensible s16 5.1", 1, SAMPLE_S16, 16, 6, 44100, 0x3F, 2000);
  extensibleWav("wav extensible s16 5.1 side", 1, SAMPLE_S16, 16, 6, 44100, 0x60F, 2000);
  extensibleWav("wav extensible s16 quad", 1, SAMPLE_S16, 16, 4, 44100, 0x33, 2000);
  extensibleWav("wav extensible s16 quad side", 1, SAMPLE_S16, 16, 4, 44100, 0x603, 2000);
  extensibleWav("wav extensible f32 7.1", 3, SAMPLE_F32, 32, 8, 48000, 0x63F, 2000);
  extensibleWav("wav extensible f32 7.1 back center", 3, SAMPLE_F32, 32, 8, 48000, 0x73B, 2000);
  extensibleWav("wav extensible s16 stereo, three speakers", 1, SAMPLE_S16, 16, 2, 22050, 0x7, 2000);
  extensibleWav("wav extensible s16 3 channels, centers", 1, SAMPLE_S16, 16, 3, 22050, 0xC1, 2000);
  extensibleWav("wav extensible s24 stereo", 1, SAMPLE_S24, 24, 2, 44100, 0x3, 2000);
  extensibleWav("wav extensible s16 5 channels", 1, SAMPLE_S16, 16, 5, 44100, 0x80000017ul, 2000);
  fmtExtensible(&fmt, 2, 2, 22050, 512, 4, 3);
  msAdpcmData(&data, 2, 512, 2, 7, 0);
  fmtDataWav(newFile("wav extensible ms adpcm, no coefficients", 0), &fmt, &data);
  release(&fmt);
  release(&data);

  /* smpl loops: an endless one, two played once, ones of another type or backwards, which count for nothing; and
     a loop played twice (SDL_mixer seeks out of its block and ends there) */
  {
    static const long endless[] = {0, 500, 999, 0};
    static const long twoLoops[] = {0, 100, 199, 1, 1, 900, 1000, 0, 0, 2000, 2499, 1, 0, 3000, 2900, 1};
    static const long twice[] = {0, 1000, 1499, 2};
    fmtBase(&fmt, 1, 1, 16000, 2, 16);
    appendFrames(&frames, SAMPLE_S16, 1, 4000, 5);
    file = newFile("wav smpl endless loop", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "data", &frames);
    smplChunk(file, endless, 1);
    wavEnd(file);
    file = newFile("wav smpl two loops", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    smplChunk(file, twoLoops, 4);
    wavChunk(file, "data", &frames);
    wavEnd(file);
    file = newFile("wav smpl loop twice", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "data", &frames);
    smplChunk(file, twice, 1);
    wavEnd(file);
    release(&fmt);
    release(&frames);
    msAdpcmFmt(&fmt, 1, 22050, 256, 500, 7);
    msAdpcmData(&data, 1, 256, 8, 7, 0);
    file = newFile("wav ms adpcm smpl loop", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "data", &data);
    {
      static const long adpcmLoop[] = {0, 700, 1799, 1};
      smplChunk(file, adpcmLoop, 1);
    }
    wavEnd(file);
    release(&fmt);
    release(&data);
    imaAdpcmFmt(&fmt, 2, 22050, 512, 505);
    imaAdpcmData(&data, 2, 512, 6, 0);
    file = newFile("wav ima adpcm smpl endless loop", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "data", &data);
    {
      static const long adpcmLoop[] = {0, 1000, 2009, 0};
      smplChunk(file, adpcmLoop, 1);
    }
    wavEnd(file);
    release(&fmt);
    release(&data);
  }

  /* an id3 chunk: an ID3v2.3 tag inside the WAV */
  {
    Buffer tag = {NULL, 0, 0}, frameList = {NULL, 0, 0};
    id3TextFrame(&frameList, 3, "TIT2", 0, "Chunk title");
    id3TextFrame(&frameList, 3, "TPE1", 3, "Chunk artist \xE9");
    id3TextFrame(&frameList, 3, "TYER", 0, "1977");
    id3Tag(&tag, 3, 0, &frameList, 10);
    fmtBase(&fmt, 1, 2, 44100, 4, 16);
    appendFrames(&data, SAMPLE_S16, 2, 2000, 6);
    file = newFile("wav id3 chunk", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "id3 ", &tag);
    wavChunk(file, "data", &data);
    wavEnd(file);
    file = newFile("wav ID3 chunk after the data", 0);
    wavBegin(file);
    wavChunk(file, "fmt ", &fmt);
    wavChunk(file, "data", &data);
    wavChunk(file, "ID3 ", &tag);
    wavEnd(file);
    release(&tag);
    release(&frameList);
  }

  /* WAVE without RIFF, which SDL_mixer takes too */
  file = newFile("wav without riff", 0);
  appendText(file, "WAVE");
  append32(file, 0);
  appendText(file, "fmt ");
  append32(file, (unsigned long)fmt.size);
  appendBuffer(file, &fmt);
  appendText(file, "data");
  append32(file, (unsigned long)data.size);
  appendBuffer(file, &data);
  put32(file, 4, (unsigned long)(file->size - 8));
  release(&fmt);
  release(&data);

  /* broken ones */
  fmtBase(&fmt, 0x55, 2, 44100, 4, 16);
  fmtWav("wav broken: mp3 inside", &fmt, 400);
  release(&fmt);
  fmtBase(&fmt, 1, 1, 44100, 2, 12);
  fmtWav("wav broken: 12 bits", &fmt, 400);
  release(&fmt);
  fmtBase(&fmt, 3, 1, 44100, 2, 16);
  fmtWav("wav broken: 16-bit float", &fmt, 400);
  release(&fmt);
  fmtBase(&fmt, 1, 1, 44100, 2, 16);
  fmt.size = 14;
  fmtWav("wav broken: fmt too small", &fmt, 400);
  release(&fmt);
  fmtExtensible(&fmt, 1, 2, 44100, 4, 16, 3);
  fmt.size = 18;
  fmtWav("wav broken: extensible fmt too small", &fmt, 400);
  release(&fmt);
  msAdpcmFmt(&fmt, 3, 22050, 256, 0, 7);
  fmtWav("wav broken: ms adpcm 3 channels", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 1, 22050, 256, 0, 7);
  fmt.data[14] = 3;
  fmtWav("wav broken: ms adpcm 3 bits", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 1, 22050, 256, 0, 7);
  fmt.data[20] = 6;
  fmtWav("wav broken: ms adpcm 6 coefficients", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 1, 22050, 256, 0, 7);
  fmt.data[24] = 1;
  fmtWav("wav broken: ms adpcm wrong preset", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 1, 22050, 256, 0, 7);
  fmt.data[16] = 8;
  fmtWav("wav broken: ms adpcm extension too small", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 1, 22050, 256, 1, 7);
  fmtWav("wav broken: ms adpcm 1 sample a block", &fmt, 512);
  release(&fmt);
  msAdpcmFmt(&fmt, 2, 22050, 10, 0, 7);
  fmtWav("wav broken: ms adpcm block below its header", &fmt, 512);
  release(&fmt);
  imaAdpcmFmt(&fmt, 1, 22050, 256, 0);
  fmt.data[14] = 3;
  fmtWav("wav broken: ima adpcm 3 bits", &fmt, 512);
  release(&fmt);
  imaAdpcmFmt(&fmt, 1, 22050, 250, 0);
  fmtWav("wav broken: ima adpcm block of 250", &fmt, 512);
  release(&fmt);
  imaAdpcmFmt(&fmt, 1, 22050, 256, 2000);
  fmtWav("wav broken: ima adpcm too many samples a block", &fmt, 512);
  release(&fmt);
  fmtBase(&fmt, 1, 1, 8000, 1, 8);
  appendFrames(&data, SAMPLE_U8, 1, 100, 1);
  file = newFile("wav broken: riff longer than the file", 0);
  fmtDataWav(file, &fmt, &data);
  put32(file, 4, (unsigned long)file->size);
  file = newFile("wav broken: data past the end", 0);
  fmtDataWav(file, &fmt, &data);
  file->size -= 10;
  put32(file, 4, (unsigned long)(file->size - 8));
  file = newFile("wav broken: no data", 0);
  wavBegin(file);
  wavChunk(file, "fmt ", &fmt);
  wavEnd(file);
  file = newFile("wav broken: no fmt", 0);
  wavBegin(file);
  wavChunk(file, "data", &data);
  wavEnd(file);
  file = newFile("wav broken: empty data first", 0);
  wavBegin(file);
  appendText(file, "data");
  append32(file, 0);
  wavChunk(file, "fmt ", &fmt);
  wavChunk(file, "data", &data);
  wavEnd(file);
  file = newFile("wav broken: avi", 0);
  appendText(file, "RIFF");
  append32(file, 4 + 8 + (unsigned long)data.size);
  appendText(file, "AVI ");
  wavChunk(file, "data", &data);
  file = newFile("broken: three bytes", 0);
  appendText(file, "RIF");
  file = newFile("broken: noise", 0);
  appendFrames(file, SAMPLE_BYTE, 1, 3000, 0);
  release(&fmt);
  release(&data);
}

/* Ogg Vorbis and Opus files: comments of each kind SDL_mixer reads, loops in each form, chained links. */
static void oggFiles(void)
{
  static const char* const metadata[] = {"TITLE=Vorbis title", "ARTIST=Vorbis artist", "ALBUM=An album", "COPYRIGHT=(c) 2026",
                                         "TRACKNUMBER=3/12", "DATE=1991-09-24", "Custom-Key=custom value", "NOEQUALSIGN", "=empty key"};
  static const char* const loopCount[] = {"LOOPSTART=4410", "LOOPLENGTH=8820", "LOOPCOUNT=2", "TITLE=looped twice"};
  static const char* const loopTimes[] = {"LOOP-START=0:00.1", "LOOP_END=00:00:00.3", "ARTIST=endless"};
  static const char* const loopPast[] = {"LOOPSTART=0", "LOOPEND=10000000"};
  static const char* const loopZero[] = {"loopstart=1000", "looplength=3000", "loopcount=0", "tracknumber=x"};
  static const char* const loopBackwards[] = {"LOOPSTART=5000", "LOOPEND=1000"};
  static const char* const loopStartOnly[] = {"LOOPSTART=2000", "DATE=garbage"};
  static const char* const loopSeconds[] = {"LOOPSTART=0:01", "LOOPLENGTH=6000", "LOOPCOUNT=1", "DATE=2003"};
  static const char* const loopMinutes[] = {"LOOPSTART=1:00.5", "LOOPEND=0:01:01.25", "LOOPCOUNT=2"};
  static const char* const opusTags[] = {"TITLE=Opus title", "ARTIST=Opus artist", "TRACKNUMBER=5/7", "DATE=2020-01-02"};
  static const char* const opusLoop[] = {"LOOPSTART=4800", "LOOPLENGTH=9600", "LOOPCOUNT=3"};
  static const char* const opusEndless[] = {"LOOP_START=2400", "LOOP_LENGTH=12000"};
  Buffer* file;
  vorbisStream(newFile("vorbis mono 22050, metadata", 0), 1, 22050, 11025, 0.1f, metadata, 9, 1, 1);
  vorbisStream(newFile("vorbis stereo 44100, looped twice", 0), 2, 44100, 22050, 0.3f, loopCount, 4, 2, 2);
  vorbisStream(newFile("vorbis stereo 44100, endless loop in times", 0), 2, 44100, 22050, 0.0f, loopTimes, 3, 3, 3);
  vorbisStream(newFile("vorbis mono 44100, loop past the end", 0), 1, 44100, 8000, 0.0f, loopPast, 2, 4, 4);
  vorbisStream(newFile("vorbis mono 32000, loop count 0", 0), 1, 32000, 9000, 0.0f, loopZero, 4, 5, 5);
  vorbisStream(newFile("vorbis mono 32000, loop backwards", 0), 1, 32000, 9000, 0.0f, loopBackwards, 2, 6, 6);
  vorbisStream(newFile("vorbis mono 32000, loop start alone", 0), 1, 32000, 9000, 0.0f, loopStartOnly, 2, 7, 7);
  vorbisStream(newFile("vorbis stereo 8000, loop in seconds", 0), 2, 8000, 20000, 0.0f, loopSeconds, 4, 8, 1);
  /* minutes and hours (a time's parts before its seconds count only from a minute on), at 4000 Hz to keep the file small */
  vorbisStream(newFile("vorbis mono 4000, loop in minutes", 0), 1, 4000, 248000, 0.0f, loopMinutes, 3, 32, 2);
  vorbisStream(newFile("vorbis 3 channels 32000", 0), 3, 32000, 6400, 0.2f, NULL, 0, 9, 2);
  vorbisStream(newFile("vorbis 5 channels 32000", 0), 5, 32000, 6400, 0.2f, NULL, 0, 10, 3);
  vorbisStream(newFile("vorbis 6 channels 48000", 0), 6, 48000, 9600, 0.2f, NULL, 0, 11, 4);
  vorbisStream(newFile("vorbis 7 channels 48000", 0), 7, 48000, 9600, 0.2f, NULL, 0, 12, 5);
  vorbisStream(newFile("vorbis 8 channels 48000", 0), 8, 48000, 9600, 0.2f, NULL, 0, 13, 6);
  file = newFile("vorbis chained: mono 22050, stereo 44100, 6 channels 48000", 0);
  vorbisStream(file, 1, 22050, 6000, 0.0f, metadata, 3, 14, 7);
  vorbisStream(file, 2, 44100, 9000, 0.0f, NULL, 0, 15, 1);
  vorbisStream(file, 6, 48000, 64, 0.0f, NULL, 0, 16, 2);
  /* no loop comments in a chained file: at a loop's end VORBIS_decode seeks back and then hands on the frames that
     ov_read_float gave it before the seek, which a seek into another link has freed, and after a seek past the loop
     it counts the loop from the frame it seeked to, so that a loop of the first link can end in the second */
  file = newFile("vorbis chained: stereo 44100 twice", 0);
  vorbisStream(file, 2, 44100, 7000, 0.4f, metadata, 2, 17, 3);
  vorbisStream(file, 2, 44100, 7000, 0.4f, NULL, 0, 18, 4);
  /* SDL_mixer maps Vorbis's channel order to SDL's only when a link changes the format (VORBIS_init_track takes the
     first link's as the stream's), so these links are what reaches each map: 3 and 5 channels widened to 5.1, each
     link 64 frames so that SDL3 reads no map it has freed (above) */
  file = newFile("vorbis chained: stereo, 3, 5, 7 and 8 channels", 0);
  vorbisStream(file, 2, 32000, 3000, 0.2f, NULL, 0, 19, 5);
  vorbisStream(file, 3, 32000, 64, 0.2f, NULL, 0, 20, 6);
  vorbisStream(file, 5, 32000, 64, 0.2f, NULL, 0, 29, 7);
  vorbisStream(file, 7, 32000, 64, 0.2f, NULL, 0, 30, 1);
  vorbisStream(file, 8, 32000, 64, 0.2f, NULL, 0, 31, 2);
  opusStream(newFile("opus mono, metadata", 0), 1, 24000, opusTags, 4, 21, 1);
  opusStream(newFile("opus stereo, looped three times", 0), 2, 24000, opusLoop, 3, 22, 2);
  opusStream(newFile("opus stereo, endless loop", 0), 2, 20000, opusEndless, 2, 23, 3);
  opusStream(newFile("opus 6 channels", 0), 6, 12000, NULL, 0, 24, 4);
  file = newFile("opus chained: mono, stereo", NO_LOOP_BACK);
  opusStream(file, 1, 9600, opusTags, 2, 25, 5);
  opusStream(file, 2, 14400, NULL, 0, 26, 6);
  file = newFile("opus chained: stereo twice", 0);
  opusStream(file, 2, 9600, NULL, 0, 27, 7);
  opusStream(file, 2, 9600, opusLoop, 1, 28, 1);
}

/* The tags around a file (a short WAV, or an Ogg Vorbis one). */
static void id3v23Frames(Buffer* frames)
{
  Buffer data = {NULL, 0, 0};
  int i;
  id3TextFrame(frames, 3, "TIT2", 0, "Caf\xE9 title");
  id3TextFrame(frames, 3, "TPE1", 1, "Artist in UTF-16");
  id3TextFrame(frames, 3, "TALB", 4, "Album in UTF-16BE");
  id3TextFrame(frames, 3, "TCOP", 2, "Copyright without BOM");
  id3TextFrame(frames, 3, "TYER", 0, "1999");
  id3TextFrame(frames, 3, "TRCK", 0, "4/9");
  id3TextFrame(frames, 3, "TXXX", 0, "user\0text");
  id3TextFrame(frames, 3, "TCON", 3, "Rock \xE9\xE8");
  appendText(&data, "http://example.com/");
  id3Frame(frames, 3, "WOAR", &data);
  release(&data);
  appendText(&data, "\x00" "desc");
  appendByte(&data, 0);
  appendText(&data, "http://example.com/2");
  id3Frame(frames, 3, "WXXX", &data);
  release(&data);
  appendByte(&data, 0);
  for (i = 0; i < 1500; i++)
    appendByte(&data, 'a' + i % 26);
  appendByte(&data, 0);
  id3Frame(frames, 3, "TCOM", &data);
  release(&data);
  appendByte(&data, 3);
  appendByte(&data, 0);
  id3Frame(frames, 3, "TEXT", &data);
  release(&data);
  appendByte(&data, 1);
  appendByte(&data, 0xFF);
  appendByte(&data, 0xFE);
  id3Frame(frames, 3, "TOPE", &data);
  release(&data);
  id3TextFrame(frames, 3, "TPE2", 1, "x");
}

static void tagFiles(void)
{
  Buffer wav = {NULL, 0, 0}, ogg = {NULL, 0, 0}, frames = {NULL, 0, 0}, items = {NULL, 0, 0};
  Buffer* file;
  int count;
  pcmWav(&wav, 1, SAMPLE_S16, 16, 1, 22050, 2000, 2);
  vorbisStream(&ogg, 1, 22050, 4000, 0.0f, NULL, 0, 40, 3);

  id3v23Frames(&frames);
  file = newFile("tags: id3v2.3, padding", 0);
  id3Tag(file, 3, 0, &frames, 64);
  appendBuffer(file, &wav);
  file = newFile("tags: id3v2.3 before ogg vorbis", 0);
  id3Tag(file, 3, 0, &frames, 0);
  appendBuffer(file, &ogg);
  release(&frames);

  id3TextFrame(&frames, 4, "TIT2", 3, "Title in UTF-8 \xE9");
  id3TextFrame(&frames, 4, "TDRC", 0, "2024");
  id3TextFrame(&frames, 4, "TPE1", 0, "v2.4 artist");
  id3TextFrame(&frames, 4, "TRCK", 0, "0");
  file = newFile("tags: id3v2.4, extended header, footer", 0);
  id3Tag(file, 4, 0x50, &frames, 0);
  appendBuffer(file, &wav);
  file = newFile("tags: id3v2.4, footer, padding", 0);
  id3Tag(file, 4, 0x10, &frames, 20);
  appendBuffer(file, &wav);
  release(&frames);

  id3TextFrame(&frames, 2, "TT2", 3, "Title v2.2 \xE9");
  id3TextFrame(&frames, 2, "TP1", 0, "Artist v2.2");
  id3TextFrame(&frames, 2, "TAL", 1, "Album v2.2");
  id3TextFrame(&frames, 2, "TCR", 4, "Copyright v2.2");
  id3TextFrame(&frames, 2, "TYE", 0, "1987");
  id3TextFrame(&frames, 2, "TRK", 0, "2/3");
  id3TextFrame(&frames, 2, "TXX", 0, "skipped");
  appendText(&items, "http://example.com/v22");
  appendByte(&items, 0);
  id3Frame(&frames, 2, "WAR", &items);
  release(&items);
  file = newFile("tags: id3v2.2", 0);
  id3Tag(file, 2, 0, &frames, 8);
  appendBuffer(file, &wav);
  release(&frames);

  /* APE: version 2 at the start and at the end, version 1 at the end */
  count = apeItems(&items, 0);
  file = newFile("tags: apev2 at the start", 0);
  apeHeader(file, 2000, items.size, count, 0xA0000000ul);
  appendBuffer(file, &items);
  apeHeader(file, 2000, items.size, count, 0x80000000ul);
  appendBuffer(file, &wav);
  file = newFile("tags: apev2 at the end", 0);
  appendBuffer(file, &wav);
  apeHeader(file, 2000, items.size, count, 0xA0000000ul);
  appendBuffer(file, &items);
  apeHeader(file, 2000, items.size, count, 0x80000000ul);
  file = newFile("tags: apev1 at the end", 0);
  appendBuffer(file, &wav);
  appendBuffer(file, &items);
  apeHeader(file, 1000, items.size, count, 0);
  release(&items);

  /* ID3v1 and v1.1, Lyrics3, MusicMatch, all of them */
  file = newFile("tags: id3v1", 0);
  appendBuffer(file, &wav);
  id3v1Tag(file, "Title v1", "Artist v1", -1, 0);
  file = newFile("tags: id3v1.1, spaces", 0);
  appendBuffer(file, &wav);
  id3v1Tag(file, "Title v1.1", "Artist v1.1", 9, 1);
  file = newFile("tags: id3v1 twice", 0);
  appendBuffer(file, &wav);
  id3v1Tag(file, "First", "One", 1, 0);
  id3v1Tag(file, "Second", "Two", 2, 0);
  file = newFile("tags: lyrics3v2, id3v1", 0);
  appendBuffer(file, &wav);
  lyrics3v2(file);
  id3v1Tag(file, "With lyrics", "Singer", 3, 0);
  file = newFile("tags: lyrics3v1, id3v1", 0);
  appendBuffer(file, &wav);
  lyrics3v1(file);
  id3v1Tag(file, "Old lyrics", "Singer", -1, 1);
  file = newFile("tags: musicmatch with its header, id3v1", 0);
  appendBuffer(file, &wav);
  musicMatch(file, 1);
  id3v1Tag(file, "After musicmatch", "Someone", 4, 0);
  file = newFile("tags: musicmatch", 0);
  appendBuffer(file, &wav);
  musicMatch(file, 0);
  id3v23Frames(&frames);
  count = apeItems(&items, 1);
  file = newFile("tags: id3v2.3, apev2, lyrics3v2, id3v1", 0);
  id3Tag(file, 3, 0, &frames, 0);
  appendBuffer(file, &wav);
  apeHeader(file, 2000, items.size, count, 0xA0000000ul);
  appendBuffer(file, &items);
  apeHeader(file, 2000, items.size, count, 0x80000000ul);
  lyrics3v2(file);
  id3v1Tag(file, "Everything", "Everyone", 5, 0);
  release(&frames);
  release(&items);
  release(&wav);
  release(&ogg);
}

/* ---- Mixing ---- */

#define MOST_OUTPUT 65536

static unsigned char output[MOST_OUTPUT];
static int generating; /* inside MIX_Generate, where a stopped callback may destroy its track */

static int sampleBytes(SDL_AudioFormat format) { return (int)(format & 0xFF) / 8; }

static SDL_AudioSpec makeSpec(SDL_AudioFormat format, int channels, int freq)
{
  SDL_AudioSpec spec;
  spec.format = format;
  spec.channels = channels;
  spec.freq = freq;
  return spec;
}

/* Mixes up to most frames (all of them when track is NULL, else while it plays), a random number at a time; hashes each buffer
   whole (bytes MIX_Generate leaves alone keep their 0xA5) and what MIX_Generate returned. */
static unsigned long long mix(MIX_Mixer* mixer, const SDL_AudioSpec* spec, MIX_Track* track, long most, long* framesOut, long* returnedOut)
{
  unsigned long long hash = FNV;
  long frameSize = sampleBytes(spec->format) * spec->channels;
  long frames = 0, returned = 0;
  while (frames < most && (track == NULL || MIX_TrackPlaying(track)))
  {
    long n = 1 + (long)below((unsigned int)(MOST_OUTPUT / frameSize));
    int result;
    if (n > most - frames)
      n = most - frames;
    memset(output, 0xA5, (size_t)(n * frameSize));
    generating = 1;
    result = MIX_Generate(mixer, output, (int)(n * frameSize));
    generating = 0;
    hash = hashValue(hash, result);
    hash = hashBytes(hash, output, n * frameSize);
    frames += n;
    returned += result;
  }
  *framesOut = frames;
  *returnedOut = returned;
  return hash;
}

/* Mixes and prints what came out. */
static void mixStep(MIX_Mixer* mixer, const SDL_AudioSpec* spec, long frames, const char* what)
{
  long done = 0, returned = 0;
  unsigned long long hash = mix(mixer, spec, NULL, frames, &done, &returned);
  printf("    %s: %ld frames, %ld returned, %016llx\n", what, done, returned, hash);
}

/* What a track's callbacks saw, and what its stopped callback does: restart the track, or destroy it (only inside MIX_Generate,
   where SDL_mixer defers it). */
typedef struct
{
  int index;
  MIX_Track* track;
  int stops;
  int restarts;
  int destroy;
  unsigned long long rawHash;
  long rawCalls;
  long rawSamples;
  unsigned long long cookedHash;
  long cookedCalls;
  long cookedSamples;
} Watch;

static void startWatch(Watch* watch, int index, MIX_Track* track)
{
  memset(watch, 0, sizeof(Watch));
  watch->index = index;
  watch->track = track;
  watch->rawHash = FNV;
  watch->cookedHash = FNV;
}

static void SDLCALL onStopped(void* userdata, MIX_Track* track)
{
  Watch* watch = (Watch*)userdata;
  watch->stops++;
  printf("      track %d stopped (%d)", watch->index, watch->stops);
  if (watch->restarts > 0)
  {
    watch->restarts--;
    printf(", restarted %d", MIX_PlayTrack(track, 0) ? 1 : 0);
  }
  else if (watch->destroy && generating)
  {
    watch->destroy = 0;
    MIX_DestroyTrack(track);
    watch->track = NULL;
    printf(", destroyed");
  }
  printf("\n");
}

/* The raw callback hashes the track's input and changes it: every other sample negated and halved. */
static void SDLCALL onRaw(void* userdata, MIX_Track* track, const SDL_AudioSpec* spec, float* pcm, int samples)
{
  Watch* watch = (Watch*)userdata;
  int i;
  (void)track;
  watch->rawHash = hashValue(watch->rawHash, (long long)spec->format);
  watch->rawHash = hashValue(watch->rawHash, spec->channels);
  watch->rawHash = hashValue(watch->rawHash, spec->freq);
  watch->rawHash = hashBytes(watch->rawHash, pcm, (long)samples * 4);
  watch->rawCalls++;
  watch->rawSamples += samples;
  for (i = 0; i < samples; i += 2)
    pcm[i] = -pcm[i] * 0.5f;
}

/* The cooked callback hashes the track's output and scales it by three quarters. */
static void SDLCALL onCooked(void* userdata, MIX_Track* track, const SDL_AudioSpec* spec, float* pcm, int samples)
{
  Watch* watch = (Watch*)userdata;
  int i;
  (void)track;
  watch->cookedHash = hashValue(watch->cookedHash, (long long)spec->format);
  watch->cookedHash = hashValue(watch->cookedHash, spec->channels);
  watch->cookedHash = hashValue(watch->cookedHash, spec->freq);
  watch->cookedHash = hashBytes(watch->cookedHash, pcm, (long)samples * 4);
  watch->cookedCalls++;
  watch->cookedSamples += samples;
  for (i = 0; i < samples; i++)
    pcm[i] *= 0.75f;
}

static void printWatch(const Watch* watch)
{
  printf("    track %d: %d stops, raw %ld calls %ld samples %016llx, cooked %ld calls %ld samples %016llx\n", watch->index, watch->stops,
         watch->rawCalls, watch->rawSamples, watch->rawHash, watch->cookedCalls, watch->cookedSamples, watch->cookedHash);
}

/* What a group's or the mixer's post-mix callback saw; a limit clamps the samples, as the game's limiter does (0 leaves them). */
typedef struct
{
  float limit;
  unsigned long long hash;
  long calls;
  long samples;
} MixWatch;

static void startMixWatch(MixWatch* watch, float limit)
{
  watch->limit = limit;
  watch->hash = FNV;
  watch->calls = 0;
  watch->samples = 0;
}

static void watchMix(MixWatch* watch, const SDL_AudioSpec* spec, float* pcm, int samples)
{
  int i;
  watch->hash = hashValue(watch->hash, (long long)spec->format);
  watch->hash = hashValue(watch->hash, spec->channels);
  watch->hash = hashValue(watch->hash, spec->freq);
  watch->hash = hashBytes(watch->hash, pcm, (long)samples * 4);
  watch->calls++;
  watch->samples += samples;
  if (watch->limit > 0.0f)
    for (i = 0; i < samples; i++)
      pcm[i] = pcm[i] > watch->limit ? watch->limit : pcm[i] < -watch->limit ? -watch->limit : pcm[i];
}

static void SDLCALL onGroupMix(void* userdata, MIX_Group* group, const SDL_AudioSpec* spec, float* pcm, int samples)
{
  (void)group;
  watchMix((MixWatch*)userdata, spec, pcm, samples);
}

static void SDLCALL onPostMix(void* userdata, MIX_Mixer* mixer, const SDL_AudioSpec* spec, float* pcm, int samples)
{
  (void)mixer;
  watchMix((MixWatch*)userdata, spec, pcm, samples);
}

static void printMixWatch(const char* what, const MixWatch* watch)
{
  printf("    %s: %ld calls, %ld samples, %016llx\n", what, watch->calls, watch->samples, watch->hash);
}

/* An SDL_AudioStream a track plays, fed by its get callback from a MIX_AudioDecoder, as the game's queued sounds are, until frames
   run out or the decoder ends. */
typedef struct
{
  SDL_AudioStream* stream;
  MIX_AudioDecoder* decoder;
  long frames;
  long fed;
  int calls;
  unsigned long long hash;
} Feed;

static void SDLCALL feedStream(void* userdata, SDL_AudioStream* stream, int additional, int total)
{
  static float data[4096];
  Feed* feed = (Feed*)userdata;
  SDL_AudioSpec spec;
  int frameSize;
  (void)total;
  feed->calls++;
  if (!SDL_GetAudioStreamFormat(stream, &spec, NULL))
    return;
  frameSize = (int)sizeof(float) * spec.channels;
  while (additional > 0 && feed->decoder != NULL && feed->frames > 0)
  {
    int bytes = additional < (int)sizeof(data) ? additional : (int)sizeof(data);
    int got;
    bytes -= bytes % frameSize;
    if (bytes < frameSize)
      bytes = frameSize;
    if (bytes > feed->frames * frameSize)
      bytes = (int)feed->frames * frameSize;
    got = MIX_DecodeAudio(feed->decoder, data, bytes, &spec);
    feed->hash = hashValue(feed->hash, got);
    if (got <= 0)
    {
      MIX_DestroyAudioDecoder(feed->decoder);
      feed->decoder = NULL;
      break;
    }
    feed->hash = hashBytes(feed->hash, data, got);
    SDL_PutAudioStreamData(stream, data, got);
    additional -= got;
    feed->frames -= got / frameSize;
    feed->fed += got / frameSize;
  }
}

/* A feed of frames from a file, into a stream of 32-bit floats in this many channels at this rate; 0 when the decoder fails. */
static int startFeed(Feed* feed, SDL_IOStream* io, int channels, int freq, long frames)
{
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, channels, freq);
  memset(feed, 0, sizeof(Feed));
  feed->hash = FNV;
  feed->frames = frames;
  feed->decoder = MIX_CreateAudioDecoder_IO(io, true, 0);
  if (feed->decoder == NULL)
    return 0;
  feed->stream = SDL_CreateAudioStream(&spec, &spec);
  if (feed->stream == NULL)
    fail("SDL_CreateAudioStream", 0);
  SDL_SetAudioStreamGetCallback(feed->stream, feedStream, feed);
  return 1;
}

static void endFeed(Feed* feed)
{
  printf("    feed: %d calls, %ld frames, %016llx\n", feed->calls, feed->fed, feed->hash);
  if (feed->decoder != NULL)
    MIX_DestroyAudioDecoder(feed->decoder);
  SDL_DestroyAudioStream(feed->stream);
  feed->decoder = NULL;
  feed->stream = NULL;
}

/* ---- The library on its own ---- */

static MIX_Mixer* gameMixer;
static SDL_AudioSpec gameSpec;
static MIX_Track* gameTrack;
static SDL_PropertiesID noLoops;
static SDL_PropertiesID endlessLoops;

static SDL_IOStream* memoryStream(int f)
{
  SDL_IOStream* io = SDL_IOFromConstMem(files[f].data, (size_t)files[f].size);
  if (io == NULL)
    fail("SDL_IOFromConstMem", f);
  return io;
}

/* A stream of the kind the game plays its music from when it streams it from disk (SDLIOStreamToPackagePathAdapter):
   SDL_OpenIO with size, seek and read, no memory SDL_mixer can see, so each decoder reads it a piece at a time. */
typedef struct
{
  const Buffer* bytes;
  Sint64 position;
} Cursor;

static Sint64 SDLCALL cursorSize(void* userdata)
{
  return (Sint64)((Cursor*)userdata)->bytes->size;
}

static Sint64 SDLCALL cursorSeek(void* userdata, Sint64 offset, SDL_IOWhence whence)
{
  Cursor* cursor = (Cursor*)userdata;
  Sint64 position = offset;
  if (whence == SDL_IO_SEEK_CUR)
    position = cursor->position + offset;
  else if (whence == SDL_IO_SEEK_END)
    position = (Sint64)cursor->bytes->size + offset;
  if (position < 0)
  {
    SDL_SetError("seek before the start");
    return -1;
  }
  cursor->position = position;
  return position;
}

static size_t SDLCALL cursorRead(void* userdata, void* to, size_t size, SDL_IOStatus* status)
{
  Cursor* cursor = (Cursor*)userdata;
  Sint64 left = (Sint64)cursor->bytes->size - cursor->position;
  size_t count = size;
  if (left <= 0)
    count = 0;
  else if ((Sint64)size > left)
    count = (size_t)left;
  if (count < size)
    *status = SDL_IO_STATUS_EOF;
  if (count > 0)
    memcpy(to, cursor->bytes->data + cursor->position, count);
  cursor->position += (Sint64)count;
  return count;
}

static bool SDLCALL cursorClose(void* userdata)
{
  free(userdata);
  return true;
}

static SDL_IOStream* diskStream(const Buffer* bytes)
{
  SDL_IOStreamInterface methods;
  Cursor* cursor = (Cursor*)malloc(sizeof(Cursor));
  SDL_IOStream* io;
  if (cursor == NULL)
    fail("malloc", 0);
  memset(&methods, 0, sizeof(methods));
  methods.version = sizeof(methods);
  methods.size = cursorSize;
  methods.seek = cursorSeek;
  methods.read = cursorRead;
  methods.close = cursorClose;
  cursor->bytes = bytes;
  cursor->position = 0;
  io = SDL_OpenIO(&methods, cursor);
  if (io == NULL)
    fail("SDL_OpenIO", 0);
  return io;
}

/* An audio's format, duration and properties (each printed, or their hash). */
static void describe(MIX_Audio* audio, int printProperties, const char* indent)
{
  SDL_AudioSpec spec;
  Sint64 duration = MIX_GetAudioDuration(audio);
  unsigned long long hash;
  memset(&spec, 0, sizeof(spec));
  printf("%s", indent);
  if (!MIX_GetAudioFormat(audio, &spec))
    printf("no format, ");
  printSpec(&spec);
  printf(", duration %lld\n", (long long)duration);
  hash = propertiesHash(MIX_GetAudioProperties(audio), printProperties, printProperties ? "      " : "");
  printf("%sproperties %016llx\n", indent, hash);
}

/* Plays a track on the game's mixer until it stops or most frames are mixed, and stops it. */
static void playTrack(MIX_Track* track, SDL_PropertiesID options, long most, const char* what)
{
  long frames = 0, returned = 0;
  unsigned long long hash;
  Sint64 position, remaining;
  printf("    %s:", what);
  if (!MIX_PlayTrack(track, options))
  {
    printError();
    return;
  }
  hash = mix(gameMixer, &gameSpec, track, most, &frames, &returned);
  position = MIX_GetTrackPlaybackPosition(track);
  remaining = MIX_GetTrackRemaining(track);
  printf(" %ld frames, %ld returned, position %lld, remaining %lld, %016llx\n", frames, returned, (long long)position, (long long)remaining,
         hash);
  MIX_StopTrack(track, 0);
}

/* Plays an audio from the start, seeking ahead four times while it plays. */
static void seeks(MIX_Audio* audio)
{
  static const long endless[4] = {100, 1000, 3000, 50000};
  Sint64 duration = MIX_GetAudioDuration(audio);
  unsigned long long hash = FNV;
  long frames = 0, returned = 0;
  int k;
  if (!MIX_SetTrackAudio(gameTrack, audio) || !MIX_PlayTrack(gameTrack, noLoops))
  {
    printf("    seeks:");
    printError();
    return;
  }
  printf("    seeks:");
  for (k = 0; k < 4; k++)
  {
    Sint64 to = duration > 0 ? duration * (k + 1) / 4 : endless[k];
    int done = MIX_SetTrackPlaybackPosition(gameTrack, to) ? 1 : 0;
    Sint64 position = MIX_GetTrackPlaybackPosition(gameTrack);
    printf(" %lld %d %lld", (long long)to, done, (long long)position);
    hash = hashValue(hash, mix(gameMixer, &gameSpec, gameTrack, 3000, &frames, &returned));
    hash = hashValue(hash, frames);
    hash = hashValue(hash, returned);
  }
  printf(", %016llx\n", hash);
  MIX_StopTrack(gameTrack, 0);
  MIX_SetTrackAudio(gameTrack, NULL);
}

/* Decodes a file with a MIX_AudioDecoder to a format (its own when to is NULL), in requests of random length. */
static void decodeWith(int f, const SDL_AudioSpec* to, const char* what)
{
  MIX_AudioDecoder* decoder = MIX_CreateAudioDecoder_IO(memoryStream(f), true, 0);
  SDL_AudioSpec spec;
  unsigned long long hash = FNV, properties;
  long total = 0;
  int calls = 0;
  if (decoder == NULL)
  {
    printf("    decoder %s:", what);
    printError();
    return;
  }
  memset(&spec, 0, sizeof(spec));
  MIX_GetAudioDecoderFormat(decoder, &spec);
  properties = propertiesHash(MIX_GetAudioDecoderProperties(decoder), 0, "");
  if (to == NULL)
    to = &spec;
  while (total < 600000)
  {
    int frameSize = sampleBytes(to->format) * to->channels;
    int request = (1 + (int)below(1500)) * frameSize;
    int got;
    memset(output, 0xA5, (size_t)request);
    got = MIX_DecodeAudio(decoder, output, request, to);
    hash = hashValue(hash, got);
    if (got <= 0)
      break;
    hash = hashBytes(hash, output, request);
    total += got;
    calls++;
  }
  printf("    decoded %s: ", what);
  printSpec(&spec);
  printf(" to ");
  printSpec(to);
  printf(", %ld bytes in %d calls, properties %016llx, %016llx\n", total, calls, properties, hash);
  MIX_DestroyAudioDecoder(decoder);
}

/* One generated file: loaded, played as the game plays a sound, seeked, predecoded and played, decoded to three formats, and
   streamed from its SDL_IOStream (a loop, from a third of the way in). */
static void testFile(int f)
{
  SDL_AudioSpec s16 = makeSpec(SDL_AUDIO_S16, 1, 22050);
  SDL_AudioSpec f32 = makeSpec(SDL_AUDIO_F32, 2, 48000);
  MIX_Audio* audio;
  MIX_Audio* predecoded;
  SDL_PropertiesID options;
  Sint64 duration;
  printf("file %d, %s: %ld bytes\n", f, fileNames[f], files[f].size);
  audio = MIX_LoadAudio_IO(gameMixer, memoryStream(f), false, true);
  if (audio == NULL)
  {
    printf("  load:");
    printError();
    return;
  }
  describe(audio, 1, "  ");
  if (fileFlags[f] & NO_DECODE)
  {
    MIX_DestroyAudio(audio);
    return;
  }
  duration = MIX_GetAudioDuration(audio);
  if (!MIX_SetTrackAudio(gameTrack, audio))
  {
    printf("    track:");
    printError();
  }
  else
    playTrack(gameTrack, noLoops, 120000, "played");
  seeks(audio);
  MIX_DestroyAudio(audio);

  predecoded = MIX_LoadAudio_IO(gameMixer, memoryStream(f), true, true);
  if (predecoded == NULL)
  {
    printf("  predecoded:");
    printError();
  }
  else
  {
    describe(predecoded, 0, "  predecoded: ");
    if (MIX_SetTrackAudio(gameTrack, predecoded))
      playTrack(gameTrack, noLoops, 120000, "played");
    MIX_SetTrackAudio(gameTrack, NULL);
    MIX_DestroyAudio(predecoded);
  }

  decodeWith(f, NULL, "as it is");
  decodeWith(f, &s16, "to s16");
  decodeWith(f, &f32, "to f32");

  options = SDL_CreateProperties();
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, (fileFlags[f] & NO_LOOP_BACK) ? 0 : 1);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_FRAME_NUMBER, duration > 0 ? duration / 3 : 0);
  if (!MIX_SetTrackIOStream(gameTrack, memoryStream(f), true))
  {
    printf("    streamed:");
    printError();
  }
  else
    playTrack(gameTrack, options, 150000, "streamed");
  MIX_SetTrackAudio(gameTrack, NULL);
  SDL_DestroyProperties(options);

  /* as the game streams its music from disk: no loop, from half way */
  options = SDL_CreateProperties();
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, 0);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_FRAME_NUMBER, duration > 0 ? duration / 2 : 0);
  if (!MIX_SetTrackIOStream(gameTrack, diskStream(&files[f]), true))
  {
    printf("    streamed from disk:");
    printError();
  }
  else
    playTrack(gameTrack, options, 100000, "streamed from disk");
  MIX_SetTrackAudio(gameTrack, NULL);
  SDL_DestroyProperties(options);
}

/* Frames of the voices in an SDL format, floats up to 1.25 (above full scale). */
static void rawFrames(Buffer* data, SDL_AudioFormat format, int channels, long frames, int kind)
{
  Voice voices[MOST_CHANNELS];
  long i;
  int c;
  startVoices(voices, channels, kind);
  for (i = 0; i < frames; i++)
    for (c = 0; c < channels; c++)
    {
      long value = voiceSample(&voices[c]);
      unsigned long wide = ((unsigned long)value << 16) | (unsigned long)below(65536);
      float f = (float)value / 26214.4f;
      unsigned int bits;
      memcpy(&bits, &f, 4);
      switch (format)
      {
      case SDL_AUDIO_U8:
        appendByte(data, (int)((value >> 8) + 128));
        break;
      case SDL_AUDIO_S8:
        appendByte(data, (int)((value >> 8) & 0xFF));
        break;
      case SDL_AUDIO_S16LE:
        append16(data, (int)(value & 0xFFFF));
        break;
      case SDL_AUDIO_S16BE:
        append16be(data, (int)(value & 0xFFFF));
        break;
      case SDL_AUDIO_S32LE:
        append32(data, wide);
        break;
      case SDL_AUDIO_S32BE:
        append32be(data, wide);
        break;
      case SDL_AUDIO_F32LE:
        append32(data, bits);
        break;
      default:
        append32be(data, bits);
        break;
      }
    }
}

/* Raw PCM in each SDL format: copied, not copied, from an SDL_IOStream, and played from one; then what it refuses. */
static void rawAudio(void)
{
  static const SDL_AudioFormat formats[8] = {SDL_AUDIO_U8,    SDL_AUDIO_S8,    SDL_AUDIO_S16LE, SDL_AUDIO_S16BE,
                                             SDL_AUDIO_S32LE, SDL_AUDIO_S32BE, SDL_AUDIO_F32LE, SDL_AUDIO_F32BE};
  static const int rates[8] = {8000, 11025, 16000, 22050, 32000, 44100, 48000, 96000};
  SDL_PropertiesID options = SDL_CreateProperties();
  SDL_AudioSpec spec;
  Buffer data = {NULL, 0, 0};
  MIX_Audio* audio;
  int i, k;
  printf("raw audio\n");
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, 1);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_FRAME_NUMBER, 100);
  for (i = 0; i < 16; i++)
  {
    int channels = i < 8 ? 1 + (i * 3) % 8 : 1 + i % 8;
    void* copy;
    spec = makeSpec(formats[i % 8], channels, rates[(i * 5) % 8]);
    rawFrames(&data, spec.format, channels, 1500 + (long)below(4000), i);
    if (i >= 8)
      data.size -= (long)below((unsigned int)(sampleBytes(spec.format) * channels));
    printf("  raw ");
    printSpec(&spec);
    printf(", %ld bytes\n", data.size);
    audio = MIX_LoadRawAudio(gameMixer, data.data, (size_t)data.size, &spec);
    if (audio == NULL)
    {
      printf("    copied:");
      printError();
    }
    else
    {
      describe(audio, i == 0, "    copied: ");
      if (MIX_SetTrackAudio(gameTrack, audio))
        playTrack(gameTrack, noLoops, 100000, "played");
      MIX_SetTrackAudio(gameTrack, NULL);
      MIX_DestroyAudio(audio);
    }
    copy = SDL_malloc((size_t)data.size);
    memcpy(copy, data.data, (size_t)data.size);
    audio = MIX_LoadRawAudioNoCopy(gameMixer, copy, (size_t)data.size, &spec, true);
    if (audio == NULL)
    {
      printf("    not copied:");
      printError();
      SDL_free(copy);
    }
    else
    {
      describe(audio, 0, "    not copied: ");
      if (MIX_SetTrackAudio(gameTrack, audio))
        playTrack(gameTrack, options, 100000, "looped once from frame 100");
      MIX_SetTrackAudio(gameTrack, NULL);
      MIX_DestroyAudio(audio);
    }
    audio = MIX_LoadRawAudio_IO(gameMixer, SDL_IOFromConstMem(data.data, (size_t)data.size), &spec, true);
    if (audio == NULL)
    {
      printf("    from a stream:");
      printError();
    }
    else
    {
      describe(audio, 0, "    from a stream: ");
      MIX_DestroyAudio(audio);
    }
    if (!MIX_SetTrackRawIOStream(gameTrack, diskStream(&data), &spec, true))
    {
      printf("    track stream:");
      printError();
    }
    else
      playTrack(gameTrack, options, 100000, "track stream, looped once from frame 100");
    MIX_SetTrackAudio(gameTrack, NULL);
    release(&data);
  }

  /* what it refuses, and formats it takes but cannot play */
  rawFrames(&data, SDL_AUDIO_S16, 2, 1000, 3);
  for (k = 0; k < 6; k++)
  {
    switch (k)
    {
    case 0:
      spec = makeSpec(SDL_AUDIO_S16, 0, 44100);
      break;
    case 1:
      spec = makeSpec(SDL_AUDIO_S16, 2, 0);
      break;
    case 2:
      spec = makeSpec(0, 2, 44100);
      break;
    case 3:
      spec = makeSpec((SDL_AudioFormat)0x8018, 2, 44100);
      break;
    case 4:
      spec = makeSpec(SDL_AUDIO_S16, 9, 44100);
      break;
    default:
      spec = makeSpec(SDL_AUDIO_S16, 2, -8000);
      break;
    }
    printf("  raw ");
    printSpec(&spec);
    printf(":");
    audio = MIX_LoadRawAudio(gameMixer, data.data, (size_t)data.size, &spec);
    if (audio == NULL)
    {
      printError();
      continue;
    }
    printf(" loaded, duration %lld", (long long)MIX_GetAudioDuration(audio));
    /* (a track's output stream cannot take 9 channels, which SDL_mixer asserts) */
    if (k == 3)
      printf(", on a track %d", MIX_SetTrackAudio(gameTrack, audio) ? 1 : 0);
    printf("\n");
    MIX_SetTrackAudio(gameTrack, NULL);
    MIX_DestroyAudio(audio);
  }
  printf("  no spec:");
  if (MIX_LoadRawAudio(gameMixer, data.data, (size_t)data.size, NULL) == NULL)
    printError();
  printf("  no data:");
  spec = makeSpec(SDL_AUDIO_S16, 2, 44100);
  if (MIX_LoadRawAudioNoCopy(gameMixer, NULL, 10, &spec, false) == NULL)
    printError();
  printf("  no stream:");
  if (MIX_LoadRawAudio_IO(gameMixer, NULL, &spec, true) == NULL)
    printError();
  printf("  track, no spec:");
  if (!MIX_SetTrackRawIOStream(gameTrack, SDL_IOFromConstMem(data.data, (size_t)data.size), NULL, true))
    printError();
  release(&data);
  SDL_DestroyProperties(options);
}

/* Sine waves: endless on the game's mixer, finite ones (a whole number of the decoder's 256-frame blocks, which it always hands
   on whole) at the rates where 160 ms is one, predecoded, and what MIX_CreateSineWaveAudio refuses. */
static void sines(void)
{
  static const int rates[5] = {48000, 32000, 16000, 8000, 44100};
  SDL_PropertiesID options = SDL_CreateProperties();
  SDL_PropertiesID props;
  MIX_Audio* audio;
  int i;
  printf("sines\n");
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_MAX_FRAME_NUMBER, 30000);
  audio = MIX_CreateSineWaveAudio(gameMixer, 440, 0.5f, -1);
  describe(audio, 1, "  endless 440 Hz: ");
  MIX_SetTrackAudio(gameTrack, audio);
  playTrack(gameTrack, options, 100000, "to frame 30000");
  seeks(audio);
  MIX_DestroyAudio(audio);
  for (i = 0; i < 5; i++)
  {
    SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 1 + i % 2, rates[i]);
    MIX_Mixer* mixer = MIX_CreateMixer(&spec);
    MIX_Track* track = MIX_CreateTrack(mixer);
    int hz = i == 4 ? 20000 : 100 + 1700 * i;
    Sint64 ms = i == 4 ? 2560 : 160;
    long frames = 0, returned = 0;
    unsigned long long hash;
    audio = MIX_CreateSineWaveAudio(mixer, hz, 0.25f + 0.125f * (float)i, ms);
    printf("  %d Hz for %lld ms at %d Hz\n", hz, (long long)ms, rates[i]);
    describe(audio, 0, "    ");
    MIX_SetTrackAudio(track, audio);
    MIX_PlayTrack(track, 0);
    hash = mix(mixer, &spec, track, 200000, &frames, &returned);
    printf("    played: %ld frames, %ld returned, %016llx\n", frames, returned, hash);
    MIX_SetTrackFrequencyRatio(track, 1.5f);
    MIX_PlayTrack(track, 0);
    MIX_SetTrackPlaybackPosition(track, 2560);
    hash = mix(mixer, &spec, track, 200000, &frames, &returned);
    printf("    faster from frame 2560: %ld frames, %ld returned, %016llx\n", frames, returned, hash);
    MIX_DestroyAudio(audio);
    props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, MIX_PROP_AUDIO_LOAD_PREFERRED_MIXER_POINTER, mixer);
    SDL_SetStringProperty(props, MIX_PROP_AUDIO_DECODER_STRING, "sinewave");
    SDL_SetNumberProperty(props, "SDL_mixer.decoder.sinewave.hz", hz);
    SDL_SetFloatProperty(props, "SDL_mixer.decoder.sinewave.amplitude", 0.75f);
    SDL_SetNumberProperty(props, "SDL_mixer.decoder.sinewave.ms", ms);
    SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_PREDECODE_BOOLEAN, true);
    audio = MIX_LoadAudioWithProperties(props);
    SDL_DestroyProperties(props);
    if (audio == NULL)
    {
      printf("    predecoded:");
      printError();
    }
    else
    {
      describe(audio, 0, "    predecoded: ");
      MIX_SetTrackFrequencyRatio(track, 1.0f);
      MIX_SetTrackAudio(track, audio);
      MIX_PlayTrack(track, 0);
      hash = mix(mixer, &spec, track, 200000, &frames, &returned);
      printf("    played: %ld frames, %ld returned, %016llx\n", frames, returned, hash);
      MIX_DestroyAudio(audio);
    }
    MIX_DestroyMixer(mixer);
  }
  audio = MIX_CreateSineWaveAudio(NULL, 300, 0.3f, 160);
  describe(audio, 1, "  without a mixer: ");
  MIX_DestroyAudio(audio);
  for (i = 0; i < 5; i++)
  {
    static const int hz[5] = {0, -5, 440, 440, 440};
    static const float amplitude[5] = {0.5f, 0.5f, -0.1f, 1.5f, 0.0f};
    printf("  %d Hz at amplitude 0x%08x:", hz[i], floatBits(amplitude[i]));
    audio = MIX_CreateSineWaveAudio(gameMixer, hz[i], amplitude[i], 100);
    if (audio == NULL)
      printError();
    else
    {
      printf(" made\n");
      MIX_DestroyAudio(audio);
    }
  }
  SDL_DestroyProperties(options);
}

/* What MIX_ReadMetadataTags leaves of each tagged file between its tags: the file read as bytes by SDL_mixer's RAW decoder,
   named with the format as MIX_LoadRawAudio_IO names them but with metadata tags read, so that the audio's duration is the
   span's length in bytes and its sound is the bytes: a tag's length misjudged by a byte shows, where the WAV decoder reads its
   data chunk alone. */
static void tagSpans(void)
{
  int f;
  printf("tag spans\n");
  for (f = 0; f < fileCount; f++)
  {
    SDL_PropertiesID props;
    MIX_Audio* audio;
    if (strncmp(fileNames[f], "tags:", 5) != 0)
      continue;
    props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, MIX_PROP_AUDIO_LOAD_IOSTREAM_POINTER, memoryStream(f));
    SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_CLOSEIO_BOOLEAN, true);
    SDL_SetPointerProperty(props, MIX_PROP_AUDIO_LOAD_PREFERRED_MIXER_POINTER, gameMixer);
    SDL_SetStringProperty(props, MIX_PROP_AUDIO_DECODER_STRING, "RAW");
    SDL_SetNumberProperty(props, "SDL_mixer.decoder.format", SDL_AUDIO_U8);
    SDL_SetNumberProperty(props, "SDL_mixer.decoder.channels", 1);
    SDL_SetNumberProperty(props, "SDL_mixer.decoder.freq", 8000);
    audio = MIX_LoadAudioWithProperties(props);
    SDL_DestroyProperties(props);
    printf("  %s:", fileNames[f]);
    if (audio == NULL)
    {
      printError();
      continue;
    }
    printf(" %lld bytes between the tags\n", (long long)MIX_GetAudioDuration(audio));
    if (MIX_SetTrackAudio(gameTrack, audio))
      playTrack(gameTrack, noLoops, 20000, "played");
    MIX_SetTrackAudio(gameTrack, NULL);
    MIX_DestroyAudio(audio);
  }
}

/* MIX_LoadAudioWithProperties: a decoder named (in either case, the wrong one, none), metadata tags skipped, loops ignored, no
   mixer, the stream left open, predecoding what has no end. */
static void loadOptions(void)
{
  static const char* const names[11] = {"vorbis mono 22050, metadata",
                                        "vorbis mono 22050, metadata",
                                        "vorbis mono 22050, metadata",
                                        "vorbis mono 22050, metadata",
                                        "tags: id3v2.3, padding",
                                        "tags: apev2 at the end",
                                        "vorbis stereo 44100, looped twice",
                                        "wav smpl endless loop",
                                        "opus stereo, looped three times",
                                        "wav s16 stereo 44100",
                                        "vorbis stereo 44100, endless loop in times"};
  static const char* const decoders[11] = {"VORBIS", "vorbis", "WAV", "NOSUCH", NULL, NULL, NULL, NULL, NULL, NULL, NULL};
  SDL_PropertiesID options = SDL_CreateProperties();
  int i;
  printf("load options\n");
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_MAX_FRAME_NUMBER, 60000);
  for (i = 0; i < 11; i++)
  {
    int f = findFile(names[i]);
    SDL_IOStream* io = memoryStream(f);
    SDL_PropertiesID props = SDL_CreateProperties();
    MIX_Audio* audio;
    SDL_SetPointerProperty(props, MIX_PROP_AUDIO_LOAD_IOSTREAM_POINTER, io);
    SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_CLOSEIO_BOOLEAN, i != 9);
    if (i != 9)
      SDL_SetPointerProperty(props, MIX_PROP_AUDIO_LOAD_PREFERRED_MIXER_POINTER, gameMixer);
    if (decoders[i] != NULL)
      SDL_SetStringProperty(props, MIX_PROP_AUDIO_DECODER_STRING, decoders[i]);
    if (i == 4 || i == 5)
      SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_SKIP_METADATA_TAGS_BOOLEAN, true);
    if (i >= 6 && i <= 8)
      SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_IGNORE_LOOPS_BOOLEAN, true);
    if (i >= 9)
      SDL_SetBooleanProperty(props, MIX_PROP_AUDIO_LOAD_PREDECODE_BOOLEAN, true);
    SDL_SetStringProperty(props, "harness.own", "kept");
    printf("  %s, option %d:", names[i], i);
    audio = MIX_LoadAudioWithProperties(props);
    SDL_DestroyProperties(props);
    if (audio == NULL)
      printError();
    else
    {
      printf("\n");
      describe(audio, 1, "    ");
      if (MIX_SetTrackAudio(gameTrack, audio))
        playTrack(gameTrack, options, 100000, "played");
      MIX_SetTrackAudio(gameTrack, NULL);
      MIX_DestroyAudio(audio);
    }
    if (i == 9)
      SDL_CloseIO(io);
  }
  SDL_DestroyProperties(options);
}

/* ---- Mixers ---- */

#define TRACKS 7

static MIX_Audio* wavAudio;    /* predecoded */
static MIX_Audio* vorbisAudio; /* loops twice */
static MIX_Audio* opusAudio;   /* loops endlessly */

static void printStates(const Watch* watches)
{
  char states[TRACKS + 1];
  int i;
  for (i = 0; i < TRACKS; i++)
  {
    MIX_Track* track = watches[i].track;
    states[i] = track == NULL ? '-' : MIX_TrackPlaying(track) ? 'P' : MIX_TrackPaused(track) ? 'p' : 's';
  }
  states[TRACKS] = 0;
  printf("    states %s\n", states);
}

static void printGains(MIX_Mixer* mixer, const Watch* watches)
{
  int i;
  printf("    gains 0x%08x:", floatBits(MIX_GetMixerGain(mixer)));
  for (i = 0; i < TRACKS; i++)
    printf(" 0x%08x", floatBits(MIX_GetTrackGain(watches[i].track)));
  printf(", ratios 0x%08x:", floatBits(MIX_GetMixerFrequencyRatio(mixer)));
  for (i = 0; i < TRACKS; i++)
    printf(" 0x%08x", floatBits(MIX_GetTrackFrequencyRatio(watches[i].track)));
  printf("\n");
}

static void printPositions(const Watch* watches)
{
  int i;
  printf("    positions:");
  for (i = 0; i < TRACKS; i++)
  {
    MIX_Track* track = watches[i].track;
    Sint64 position = MIX_GetTrackPlaybackPosition(track);
    Sint64 remaining = MIX_GetTrackRemaining(track);
    Sint64 fade = MIX_GetTrackFadeFrames(track);
    int loops = MIX_GetTrackLoops(track);
    printf(" %lld/%lld/%lld/%d", (long long)position, (long long)remaining, (long long)fade, loops);
  }
  printf("\n");
}

static void printTags(const Watch* watches, int i)
{
  int count = 0, k;
  char** tags = MIX_GetTrackTags(watches[i].track, &count);
  const char* sorted[16];
  printf("    track %d tags:", i);
  for (k = 0; k < count && k < 16; k++)
  {
    int j;
    sorted[k] = tags[k];
    for (j = k; j > 0 && strcmp(sorted[j - 1], sorted[j]) > 0; j--)
    {
      const char* swap = sorted[j];
      sorted[j] = sorted[j - 1];
      sorted[j - 1] = swap;
    }
  }
  for (k = 0; k < count && k < 16; k++)
    printf(" %s", sorted[k]);
  printf(" (%d)\n", count);
  SDL_free(tags);
}

static void printTagged(MIX_Mixer* mixer, const Watch* watches, const char* tag)
{
  int count = -1, k, i;
  MIX_Track** tracks = MIX_GetTaggedTracks(mixer, tag, &count);
  printf("    tagged %s:", tag);
  for (k = 0; k < count; k++)
  {
    int found = -1;
    for (i = 0; i < TRACKS; i++)
      if (watches[i].track == tracks[k])
        found = i;
    printf(" %d", found);
  }
  printf(" (%d, %s)\n", count, tracks != NULL && tracks[count < 0 ? 0 : count] == NULL ? "ended" : "not ended");
  SDL_free(tracks);
}

/* A mixer of this format with a track of each kind of input (a predecoded WAV, an Ogg Vorbis and an Ogg Opus played from their
   files, a stream fed by a MIX_AudioDecoder, raw PCM read from an SDL_IOStream, an MS ADPCM WAV read from one, a sine), in groups,
   tagged, with every callback, through each step of what SDL_mixer offers. */
static void scenario(SDL_AudioFormat format, int channels, int freq)
{
  SDL_AudioSpec spec = makeSpec(format, channels, freq);
  SDL_AudioSpec rawSpec = makeSpec(SDL_AUDIO_S16, 1, 16000);
  SDL_AudioSpec got;
  MIX_Mixer* mixer = MIX_CreateMixer(&spec);
  MIX_Mixer* other;
  MIX_Group* groupA;
  MIX_Group* groupB;
  MIX_Group* foreign;
  MIX_Audio* sine;
  Watch watches[TRACKS];
  MixWatch groupWatch, postWatch;
  Feed feed;
  Buffer raw = {NULL, 0, 0};
  SDL_PropertiesID options[TRACKS];
  SDL_PropertiesID tagOptions;
  MIX_StereoGains gains;
  MIX_Point3D point;
  int map[MOST_CHANNELS + 1];
  long tenth = freq / 10;
  int i;
  printf("mixer ");
  printSpec(&spec);
  if (mixer == NULL)
  {
    printError();
    return;
  }
  printf("\n");
  memset(&got, 0, sizeof(got));
  MIX_GetMixerFormat(mixer, &got);
  printf("    format ");
  printSpec(&got);
  printf(", properties %016llx\n", propertiesHash(MIX_GetMixerProperties(mixer), 0, ""));
  for (i = 0; i < TRACKS; i++)
  {
    startWatch(&watches[i], i, MIX_CreateTrack(mixer));
    MIX_SetTrackStoppedCallback(watches[i].track, onStopped, &watches[i]);
    MIX_TagTrack(watches[i].track, "all");
    MIX_TagTrack(watches[i].track, i % 2 ? "odd" : "even");
    options[i] = SDL_CreateProperties();
  }
  watches[0].restarts = 1;
  watches[4].destroy = 1;

  /* the inputs */
  MIX_SetTrackAudio(watches[0].track, wavAudio);
  MIX_SetTrackAudio(watches[1].track, vorbisAudio);
  MIX_SetTrackAudio(watches[2].track, opusAudio);
  if (!startFeed(&feed, memoryStream(findFile("vorbis mono 22050, metadata")), 1 + channels % 2, 22050 + 1000 * channels, 30000))
    fail("startFeed", 0);
  MIX_SetTrackAudioStream(watches[3].track, feed.stream);
  rawFrames(&raw, SDL_AUDIO_S16, 1, 8000, channels);
  if (!MIX_SetTrackRawIOStream(watches[4].track, SDL_IOFromConstMem(raw.data, (size_t)raw.size), &rawSpec, true))
    fail("MIX_SetTrackRawIOStream", 0);
  if (!MIX_SetTrackIOStream(watches[5].track, memoryStream(findFile("wav ms adpcm stereo, short last block")), true))
    fail("MIX_SetTrackIOStream", 0);
  sine = MIX_CreateSineWaveAudio(mixer, 250 * channels, 0.3f, -1);
  MIX_SetTrackAudio(watches[6].track, sine);
  MIX_TagTrack(watches[1].track, "music");
  MIX_TagTrack(watches[2].track, "music");
  MIX_TagTrack(watches[3].track, "queued");

  /* groups and callbacks */
  groupA = MIX_CreateGroup(mixer);
  groupB = MIX_CreateGroup(mixer);
  MIX_SetTrackGroup(watches[0].track, groupA);
  MIX_SetTrackGroup(watches[1].track, groupA);
  MIX_SetTrackGroup(watches[2].track, groupB);
  MIX_SetTrackGroup(watches[3].track, groupB);
  startMixWatch(&groupWatch, 0.5f);
  startMixWatch(&postWatch, 0.0f);
  MIX_SetGroupPostMixCallback(groupA, onGroupMix, &groupWatch);
  MIX_SetPostMixCallback(mixer, onPostMix, &postWatch);
  MIX_SetTrackRawCallback(watches[1].track, onRaw, &watches[1]);
  MIX_SetTrackRawCallback(watches[3].track, onRaw, &watches[3]);
  MIX_SetTrackCookedCallback(watches[2].track, onCooked, &watches[2]);
  MIX_SetTrackCookedCallback(watches[6].track, onCooked, &watches[6]);

  /* each option of MIX_PlayTrack */
  SDL_SetNumberProperty(options[0], MIX_PROP_PLAY_LOOPS_NUMBER, 1);
  SDL_SetNumberProperty(options[0], MIX_PROP_PLAY_START_FRAME_NUMBER, 1000);
  SDL_SetNumberProperty(options[1], MIX_PROP_PLAY_FADE_IN_MILLISECONDS_NUMBER, 40);
  SDL_SetNumberProperty(options[1], MIX_PROP_PLAY_MAX_MILLISECONDS_NUMBER, 700);
  SDL_SetNumberProperty(options[2], MIX_PROP_PLAY_LOOPS_NUMBER, -1);
  SDL_SetNumberProperty(options[2], MIX_PROP_PLAY_LOOP_START_MILLISECOND_NUMBER, 100);
  SDL_SetNumberProperty(options[4], MIX_PROP_PLAY_FADE_IN_FRAMES_NUMBER, 1500);
  SDL_SetFloatProperty(options[4], MIX_PROP_PLAY_FADE_IN_START_GAIN_FLOAT, 0.25f);
  SDL_SetNumberProperty(options[4], MIX_PROP_PLAY_APPEND_SILENCE_MILLISECONDS_NUMBER, 60);
  SDL_SetBooleanProperty(options[5], MIX_PROP_PLAY_HALT_WHEN_EXHAUSTED_BOOLEAN, false);
  SDL_SetNumberProperty(options[5], MIX_PROP_PLAY_START_MILLISECOND_NUMBER, 20);
  SDL_SetNumberProperty(options[6], MIX_PROP_PLAY_LOOPS_NUMBER, 2);
  SDL_SetNumberProperty(options[6], MIX_PROP_PLAY_MAX_FRAME_NUMBER, freq / 2);
  SDL_SetNumberProperty(options[6], MIX_PROP_PLAY_LOOP_START_FRAME_NUMBER, 2560);
  printf("    played:");
  for (i = 0; i < TRACKS; i++)
    printf(" %d", MIX_PlayTrack(watches[i].track, i == 3 ? 0 : options[i]) ? 1 : 0);
  printf("\n");
  mixStep(mixer, &spec, 2 * tenth, "started");
  printPositions(watches);

  /* gains, frequency ratios */
  MIX_SetMixerGain(mixer, 0.8f);
  MIX_SetTrackGain(watches[0].track, 0.5f);
  MIX_SetTrackGain(watches[1].track, 1.25f);
  MIX_SetTrackGain(watches[2].track, 0.0f);
  MIX_SetTrackGain(watches[3].track, -2.0f);
  MIX_SetTagGain(mixer, "odd", 0.6f);
  MIX_SetTagGain(mixer, "nobody", 0.1f);
  mixStep(mixer, &spec, tenth, "gains");
  MIX_SetTrackFrequencyRatio(watches[0].track, 1.5f);
  MIX_SetTrackFrequencyRatio(watches[1].track, 0.5f);
  MIX_SetTrackFrequencyRatio(watches[6].track, 1000.0f);
  MIX_SetMixerFrequencyRatio(mixer, 1.25f);
  printGains(mixer, watches);
  mixStep(mixer, &spec, tenth, "frequency ratios");
  MIX_SetMixerFrequencyRatio(mixer, 1.0f);
  MIX_SetTrackFrequencyRatio(watches[6].track, 0.75f);
  MIX_SetTrackGain(watches[2].track, 0.9f);
  printGains(mixer, watches);

  /* pauses */
  MIX_PauseTrack(watches[0].track);
  MIX_PauseTag(mixer, "music");
  MIX_PauseTag(mixer, "nobody");
  printStates(watches);
  mixStep(mixer, &spec, tenth / 2, "some paused");
  MIX_ResumeTrack(watches[0].track);
  MIX_ResumeTag(mixer, "music");
  MIX_PauseAllTracks(mixer);
  printStates(watches);
  mixStep(mixer, &spec, tenth / 4, "all paused");
  MIX_ResumeAllTracks(mixer);
  printStates(watches);
  mixStep(mixer, &spec, tenth / 2, "resumed");

  /* channel maps, stereo gains (SDL_mixer writes a sample past its buffer for a stereo track on a mono mixer), 3D positions */
  for (i = 0; i <= channels; i++)
    map[i] = i < channels ? channels - 1 - i : 0;
  printf("    channel map %d", MIX_SetTrackOutputChannelMap(watches[0].track, map, channels) ? 1 : 0);
  if (!MIX_SetTrackOutputChannelMap(watches[1].track, map, channels + 1))
    printError();
  else
    printf("\n");
  mixStep(mixer, &spec, tenth / 2, "channel map");
  MIX_SetTrackOutputChannelMap(watches[0].track, NULL, 0);
  if (channels > 1)
  {
    gains.left = 0.2f;
    gains.right = 1.0f;
    MIX_SetTrackStereo(watches[1].track, &gains);
    gains.left = 1.5f;
    gains.right = -1.0f;
    MIX_SetTrackStereo(watches[3].track, &gains);
    mixStep(mixer, &spec, tenth / 2, "stereo");
    MIX_SetTrackStereo(watches[1].track, NULL);
  }
  point.x = 1.5f;
  point.y = 0.5f;
  point.z = -2.0f;
  MIX_SetTrack3DPosition(watches[6].track, &point);
  point.x = -1.0f;
  point.y = 0.0f;
  point.z = 1.0f;
  MIX_SetTrack3DPosition(watches[2].track, &point);
  memset(&point, 0, sizeof(point));
  MIX_GetTrack3DPosition(watches[6].track, &point);
  printf("    position 0x%08x 0x%08x 0x%08x\n", floatBits(point.x), floatBits(point.y), floatBits(point.z));
  mixStep(mixer, &spec, tenth / 2, "3d");
  memset(&point, 0, sizeof(point));
  MIX_SetTrack3DPosition(watches[6].track, &point);
  mixStep(mixer, &spec, tenth / 2, "3d at the listener");
  MIX_SetTrack3DPosition(watches[2].track, NULL);
  MIX_GetTrack3DPosition(watches[2].track, &point);
  printf("    position 0x%08x 0x%08x 0x%08x\n", floatBits(point.x), floatBits(point.y), floatBits(point.z));

  /* positions, loops, fades */
  printPositions(watches);
  printf("    seeks %d", MIX_SetTrackPlaybackPosition(watches[0].track, 500) ? 1 : 0);
  if (!MIX_SetTrackPlaybackPosition(watches[3].track, 10))
    printError();
  printf("    past the end:");
  if (!MIX_SetTrackPlaybackPosition(watches[1].track, 1000000000))
    printError();
  else
    printf(" seeked\n");
  printf("    loops %d", MIX_SetTrackLoops(watches[1].track, 3) ? 1 : 0);
  printf(" %d", MIX_SetTrackLoops(watches[0].track, -5) ? 1 : 0);
  printf(" %d %d\n", MIX_GetTrackLoops(watches[1].track), MIX_GetTrackLoops(watches[0].track));
  MIX_StopTrack(watches[2].track, tenth);
  printPositions(watches);
  mixStep(mixer, &spec, tenth / 2, "fading");
  printPositions(watches);
  mixStep(mixer, &spec, tenth, "faded");
  printStates(watches);

  /* tags */
  printTags(watches, 1);
  printTags(watches, 3);
  printTagged(mixer, watches, "odd");
  printTagged(mixer, watches, "all");
  printTagged(mixer, watches, "nobody");
  MIX_UntagTrack(watches[1].track, "music");
  MIX_UntagTrack(watches[1].track, "never");
  MIX_UntagTrack(watches[3].track, NULL);
  MIX_TagTrack(watches[3].track, "again");
  printTags(watches, 1);
  printTags(watches, 3);
  printTagged(mixer, watches, "music");
  MIX_StopTag(mixer, "even", 20);
  MIX_StopTag(mixer, "nobody", 20);
  mixStep(mixer, &spec, tenth / 2, "even ones stopped");
  printStates(watches);
  tagOptions = SDL_CreateProperties();
  SDL_SetNumberProperty(tagOptions, MIX_PROP_PLAY_MAX_MILLISECONDS_NUMBER, 200);
  printf("    tag played %d\n", MIX_PlayTag(mixer, "even", tagOptions) ? 1 : 0);
  printStates(watches);
  mixStep(mixer, &spec, tenth, "even ones played");
  SDL_DestroyProperties(tagOptions);

  /* fire and forget */
  printf("    audio played %d", MIX_PlayAudio(mixer, wavAudio) ? 1 : 0);
  printf(" %d\n", MIX_PlayAudio(mixer, vorbisAudio) ? 1 : 0);
  mixStep(mixer, &spec, 3 * tenth, "audio played");
  printf("    audio played again %d\n", MIX_PlayAudio(mixer, wavAudio) ? 1 : 0);
  mixStep(mixer, &spec, 3 * tenth, "audio played again");

  /* groups: tracks moved, one to another mixer's group, a group destroyed with its tracks */
  other = MIX_CreateMixer(&spec);
  foreign = MIX_CreateGroup(other);
  printf("    groups %d", MIX_SetTrackGroup(watches[5].track, groupA) ? 1 : 0);
  printf(" %d", MIX_GetGroupMixer(groupA) == mixer ? 1 : 0);
  printf(" %d", MIX_SetTrackGroup(watches[0].track, NULL) ? 1 : 0);
  if (!MIX_SetTrackGroup(watches[1].track, foreign))
    printError();
  else
    printf("\n");
  MIX_DestroyGroup(groupB);
  MIX_DestroyMixer(other);
  printf("    playing again %d\n", MIX_PlayTrack(watches[2].track, 0) ? 1 : 0);
  mixStep(mixer, &spec, tenth, "groups");

  /* identities, conversions, properties, the lock */
  printf("    identities %d %d %d %d %d %d\n", MIX_GetTrackMixer(watches[0].track) == mixer ? 1 : 0,
         MIX_GetTrackAudio(watches[0].track) == wavAudio ? 1 : 0, MIX_GetTrackAudio(watches[5].track) == NULL ? 1 : 0,
         MIX_GetTrackAudioStream(watches[3].track) == feed.stream ? 1 : 0, MIX_GetTrackAudioStream(watches[0].track) == NULL ? 1 : 0,
         MIX_GetTrackAudio(watches[6].track) == NULL ? 1 : 0);
  printf("    conversions %lld %lld %lld %lld %lld %lld %lld %lld\n", (long long)MIX_TrackMSToFrames(watches[0].track, 1000),
         (long long)MIX_TrackFramesToMS(watches[0].track, 44100), (long long)MIX_TrackMSToFrames(watches[3].track, 333),
         (long long)MIX_TrackFramesToMS(watches[6].track, 12345), (long long)MIX_AudioMSToFrames(vorbisAudio, 250),
         (long long)MIX_AudioFramesToMS(opusAudio, 7777), (long long)MIX_MSToFrames(48000, 333), (long long)MIX_FramesToMS(22050, 7777));
  SDL_SetNumberProperty(MIX_GetTrackProperties(watches[0].track), "harness.number", 7);
  SDL_SetStringProperty(MIX_GetGroupProperties(groupA), "harness.text", "group");
  printf("    properties %016llx %016llx\n", propertiesHash(MIX_GetTrackProperties(watches[0].track), 0, ""),
         propertiesHash(MIX_GetGroupProperties(groupA), 0, ""));
  MIX_LockMixer(mixer);
  MIX_SetTrackGain(watches[0].track, 0.9f);
  MIX_UnlockMixer(mixer);

  /* everything stopped, fading */
  MIX_StopAllTracks(mixer, 30);
  printPositions(watches);
  mixStep(mixer, &spec, tenth, "all stopped");
  printStates(watches);
  for (i = 0; i < TRACKS; i++)
    printWatch(&watches[i]);
  printMixWatch("group", &groupWatch);
  printMixWatch("post mix", &postWatch);
  printf("    feed tracks %d\n", MIX_GetTrackAudioStream(watches[3].track) == feed.stream ? 1 : 0);

  /* destroyed: a track, then the mixer with the rest */
  MIX_DestroyTrack(watches[1].track);
  watches[1].track = NULL;
  MIX_DestroyMixer(mixer);
  endFeed(&feed);
  MIX_DestroyAudio(sine);
  for (i = 0; i < TRACKS; i++)
    SDL_DestroyProperties(options[i]);
  release(&raw);
}

/* 3D positions around the listener on mixers of 1 to 8 channels (each of SDL_mixer's speaker layouts): a mono sine and a stereo
   WAV on the other side; then stereo gains (not on the mono mixer, where SDL_mixer writes past its buffer). */
static void spatialization(void)
{
  static const float points[12][3] = {{0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f},    {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                                      {0.5f, 0.5f, -0.5f}, {-3.0f, 1.0f, 2.0f},   {2.0f, -1.0f, -2.0f}, {0.0f, 5.0f, 0.0f},
                                      {0.0f, 0.0f, 0.0f},  {10.0f, 0.0f, -10.0f}, {-0.1f, 0.0f, 0.1f},  {100.0f, 0.0f, 0.0f}};
  static const float stereo[4][2] = {{1.0f, 0.0f}, {0.0f, 1.0f}, {0.3f, 0.7f}, {2.0f, 2.0f}};
  int channels, p;
  printf("spatialization\n");
  for (channels = 1; channels <= MOST_CHANNELS; channels++)
  {
    SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, channels, 48000);
    MIX_Mixer* mixer = MIX_CreateMixer(&spec);
    MIX_Track* track = MIX_CreateTrack(mixer);
    MIX_Track* wav = MIX_CreateTrack(mixer);
    MIX_Audio* sine = MIX_CreateSineWaveAudio(mixer, 1000, 0.5f, -1);
    unsigned long long hash = FNV;
    long frames = 0, returned = 0;
    MIX_SetTrackAudio(track, sine);
    MIX_SetTrackAudio(wav, wavAudio);
    MIX_PlayTrack(track, 0);
    MIX_PlayTrack(wav, endlessLoops);
    for (p = 0; p < 12; p++)
    {
      MIX_Point3D point;
      point.x = points[p][0];
      point.y = points[p][1];
      point.z = points[p][2];
      MIX_SetTrack3DPosition(track, &point);
      point.x = -point.x;
      point.z = -point.z;
      MIX_SetTrack3DPosition(wav, &point);
      memset(&point, 0, sizeof(point));
      MIX_GetTrack3DPosition(wav, &point);
      hash = hashValue(hash, (long long)floatBits(point.x));
      hash = hashValue(hash, (long long)floatBits(point.y));
      hash = hashValue(hash, (long long)floatBits(point.z));
      hash = hashValue(hash, (long long)mix(mixer, &spec, NULL, 480, &frames, &returned));
      hash = hashValue(hash, returned);
    }
    MIX_SetTrack3DPosition(track, NULL);
    MIX_SetTrack3DPosition(wav, NULL);
    hash = hashValue(hash, (long long)mix(mixer, &spec, NULL, 480, &frames, &returned));
    for (p = 0; p < 4 && channels > 1; p++)
    {
      MIX_StereoGains gains;
      gains.left = stereo[p][0];
      gains.right = stereo[p][1];
      MIX_SetTrackStereo(track, &gains);
      MIX_SetTrackStereo(wav, &gains);
      hash = hashValue(hash, (long long)mix(mixer, &spec, NULL, 480, &frames, &returned));
    }
    MIX_SetTrackStereo(track, NULL);
    MIX_SetTrackStereo(wav, NULL);
    hash = hashValue(hash, (long long)mix(mixer, &spec, NULL, 480, &frames, &returned));
    printf("  %d channels: %016llx\n", channels, hash);
    MIX_DestroyMixer(mixer);
    MIX_DestroyAudio(sine);
  }
}

/* What SDL_mixer refuses before MIX_Init. */
static void beforeInit(void)
{
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  SDL_IOStream* io = SDL_IOFromConstMem("RIFF", 4);
  printf("before MIX_Init\n");
  printf("  decoders %d", MIX_GetNumAudioDecoders());
  printError();
  printf("  decoder %d", MIX_GetAudioDecoder(0) != NULL ? 1 : 0);
  printError();
  printf("  mixer %d", MIX_CreateMixer(&spec) != NULL ? 1 : 0);
  printError();
  printf("  audio %d", MIX_LoadAudio_IO(NULL, io, false, false) != NULL ? 1 : 0);
  printError();
  printf("  sine %d", MIX_CreateSineWaveAudio(NULL, 440, 0.5f, 100) != NULL ? 1 : 0);
  printError();
  printf("  track %d", MIX_CreateTrack(NULL) != NULL ? 1 : 0);
  printError();
  printf("  generated %d", MIX_Generate(NULL, output, 16));
  printError();
  MIX_Quit();
  SDL_CloseIO(io);
}

/* What SDL_mixer refuses after it: missing parameters, nothing to play, out of range. */
static void errors(void)
{
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  MIX_Track* empty = MIX_CreateTrack(gameMixer);
  int count = MIX_GetNumAudioDecoders();
  printf("errors\n");
  printf("  mixer without a spec %d", MIX_CreateMixer(NULL) != NULL ? 1 : 0);
  printError();
  printf("  audio without a stream %d", MIX_LoadAudio_IO(gameMixer, NULL, false, false) != NULL ? 1 : 0);
  printError();
  printf("  audio without a path %d", MIX_LoadAudio(gameMixer, NULL, false) != NULL ? 1 : 0);
  printError();
  printf("  audio without data %d", MIX_LoadAudioNoCopy(gameMixer, NULL, 0, false) != NULL ? 1 : 0);
  printError();
  printf("  audio of no bytes %d", MIX_LoadAudioNoCopy(gameMixer, "", 0, false) != NULL ? 1 : 0);
  printError();
  printf("  track without a mixer %d", MIX_CreateTrack(NULL) != NULL ? 1 : 0);
  printError();
  printf("  group without a mixer %d", MIX_CreateGroup(NULL) != NULL ? 1 : 0);
  printError();
  printf("  played without audio %d", MIX_PlayTrack(empty, 0) ? 1 : 0);
  printError();
  printf("  seeked without audio %d", MIX_SetTrackPlaybackPosition(empty, 0) ? 1 : 0);
  printError();
  printf("  seeked before the start %d", MIX_SetTrackPlaybackPosition(empty, -1) ? 1 : 0);
  printError();
  printf("  negative mixer gain %d", MIX_SetMixerGain(gameMixer, -1.0f) ? 1 : 0);
  printError();
  printf("  no position %d", MIX_GetTrack3DPosition(empty, NULL) ? 1 : 0);
  printError();
  printf("  no tag %d", MIX_TagTrack(empty, NULL) ? 1 : 0);
  printError();
  printf("  no tag to play %d", MIX_PlayTag(gameMixer, NULL, 0) ? 1 : 0);
  printError();
  printf("  no tag to stop %d", MIX_StopTag(gameMixer, NULL, 0) ? 1 : 0);
  printError();
  printf("  decoder -1 %d", MIX_GetAudioDecoder(-1) != NULL ? 1 : 0);
  printError();
  printf("  decoder %d %d", count, MIX_GetAudioDecoder(count) != NULL ? 1 : 0);
  printError();
  printf("  decoder without a path %d", MIX_CreateAudioDecoder(NULL, 0) != NULL ? 1 : 0);
  printError();
  printf("  decoder without a stream %d", MIX_CreateAudioDecoder_IO(NULL, false, 0) != NULL ? 1 : 0);
  printError();
  printf("  decoder of noise %d", MIX_CreateAudioDecoder_IO(memoryStream(findFile("broken: noise")), true, 0) != NULL ? 1 : 0);
  printError();
  printf("  decoded nothing %d", MIX_DecodeAudio(NULL, output, 16, &spec));
  printError();
  printf("  generated nothing %d", MIX_Generate(NULL, output, 16));
  printError();
  printf("  format of nothing %d", MIX_GetMixerFormat(NULL, &spec) ? 1 : 0);
  printf(", ");
  printSpec(&spec);
  printError();
  printf("  stream on nothing %d", MIX_SetTrackAudioStream(NULL, NULL) ? 1 : 0);
  printError();
  printf("  file stream on nothing %d", MIX_SetTrackIOStream(NULL, memoryStream(findFile("wav u8 mono 8000")), true) ? 1 : 0);
  printError();
  printf("  file stream of noise %d", MIX_SetTrackIOStream(empty, memoryStream(findFile("broken: noise")), true) ? 1 : 0);
  printError();
  printf("  milliseconds at 0 Hz %lld", (long long)MIX_MSToFrames(0, 10));
  printError();
  printf("  frames before the start %lld", (long long)MIX_FramesToMS(44100, -1));
  printError();
  printf("  milliseconds without input %lld\n", (long long)MIX_TrackMSToFrames(empty, 100));
  printf("  of nothing: gain 0x%08x", floatBits(MIX_GetMixerGain(NULL)));
  printf(" 0x%08x", floatBits(MIX_GetTrackGain(NULL)));
  printf(", ratio 0x%08x", floatBits(MIX_GetTrackFrequencyRatio(NULL)));
  printf(", loops %d", MIX_GetTrackLoops(NULL));
  printf(", remaining %lld", (long long)MIX_GetTrackRemaining(NULL));
  printf(", position %lld", (long long)MIX_GetTrackPlaybackPosition(NULL));
  printf(", playing %d", MIX_TrackPlaying(NULL) ? 1 : 0);
  printf(", duration %lld", (long long)MIX_GetAudioDuration(NULL));
  printf(", properties %d\n", (int)MIX_GetAudioProperties(NULL));
  MIX_DestroyAudio(NULL);
  MIX_DestroyTrack(NULL);
  MIX_DestroyGroup(NULL);
  MIX_DestroyMixer(NULL);
  MIX_DestroyAudioDecoder(NULL);
  MIX_LockMixer(NULL);
  MIX_UnlockMixer(NULL);
  MIX_DestroyTrack(empty);
}

/* What the sections above leave out: audio loaded without a copy, a track's audio replaced by an audio stream (played
   from its start only), play options below zero or meaningful only to module decoders, tags nobody has and a tag
   stopped with a fade below zero, two decoders and two groups ended in the order they were made, fades in and out of
   3 to 8 channels, and stereo gains of exactly 1, which SDL_mixer mixes without multiplying. */
static void edges(void)
{
  static const char* const faded[6] = {"vorbis 3 channels 32000", "wav ima adpcm 4 channels", "vorbis 5 channels 32000",
                                       "vorbis 6 channels 48000", "vorbis 7 channels 48000", "vorbis 8 channels 48000"};
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  SDL_PropertiesID options = SDL_CreateProperties();
  MIX_Track* track = MIX_CreateTrack(gameMixer);
  MIX_StereoGains unity;
  int f = findFile("wav s16 stereo 44100");
  Buffer data = {NULL, 0, 0};
  SDL_AudioStream* stream;
  MIX_Audio* audio;
  MIX_AudioDecoder* first;
  MIX_AudioDecoder* second;
  MIX_Group* groups[2];
  MIX_Track** tagged;
  char** tags;
  void* copy;
  int i;
  printf("edges\n");

  /* MIX_LoadAudioNoCopy: the caller's bytes, which it keeps, and a copy SDL_mixer frees */
  audio = MIX_LoadAudioNoCopy(gameMixer, files[f].data, (size_t)files[f].size, false);
  if (audio == NULL)
  {
    printf("  no copy:");
    printError();
  }
  else
  {
    describe(audio, 0, "  no copy: ");
    MIX_SetTrackAudio(track, audio);
    playTrack(track, noLoops, 30000, "played");
    MIX_SetTrackAudio(track, NULL);
    MIX_DestroyAudio(audio);
  }
  copy = SDL_malloc((size_t)files[f].size);
  if (copy == NULL)
    fail("SDL_malloc", 0);
  memcpy(copy, files[f].data, (size_t)files[f].size);
  audio = MIX_LoadAudioNoCopy(gameMixer, copy, (size_t)files[f].size, true);
  if (audio == NULL)
  {
    printf("  no copy, freed when done:");
    printError();
    SDL_free(copy);
  }
  else
  {
    describe(audio, 0, "  no copy, freed when done: ");
    MIX_SetTrackAudio(track, audio);
  }

  /* the track's audio replaced by an audio stream, which it refuses to play from a position */
  rawFrames(&data, SDL_AUDIO_F32, 2, 6000, 4);
  stream = SDL_CreateAudioStream(&spec, &spec);
  if (stream == NULL || !SDL_PutAudioStreamData(stream, data.data, (int)data.size) || !SDL_FlushAudioStream(stream))
    fail("an audio stream", 0);
  printf("  a stream for its audio %d\n", MIX_SetTrackAudioStream(track, stream) ? 1 : 0);
  if (audio != NULL)
    MIX_DestroyAudio(audio);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_FRAME_NUMBER, 100);
  printf("  the stream from frame 100 %d", MIX_PlayTrack(track, options) ? 1 : 0);
  printError();
  SDL_DestroyProperties(options);
  printf("  frames to milliseconds %lld\n", (long long)MIX_TrackFramesToMS(track, 4410));
  playTrack(track, 0, 30000, "the stream played");
  MIX_SetTrackAudioStream(track, NULL);
  printf("  frames to milliseconds without input %lld\n", (long long)MIX_TrackFramesToMS(track, 4410));
  SDL_DestroyAudioStream(stream);
  release(&data);

  /* play options below zero, taken as 0, a start order, which only module decoders have, and a start gain above 1 */
  options = SDL_CreateProperties();
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_MILLISECOND_NUMBER, -5);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, 1);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOP_START_MILLISECOND_NUMBER, -5);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_APPEND_SILENCE_MILLISECONDS_NUMBER, -5);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_ORDER_NUMBER, 2);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_FADE_IN_FRAMES_NUMBER, 3000);
  SDL_SetFloatProperty(options, MIX_PROP_PLAY_FADE_IN_START_GAIN_FLOAT, 2.0f);
  MIX_SetTrackAudio(track, wavAudio);
  playTrack(track, options, 100000, "from -5 ms, looped once from -5 ms, faded in from gain 2");
  SDL_DestroyProperties(options);

  /* tags nobody has, a tag of one track, and that tag stopped with a fade below zero */
  MIX_TagTrack(track, "edge");
  MIX_TagTrack(track, "edge");
  MIX_UntagTrack(track, "never");
  printf("  tags: nobody's played %d", MIX_PlayTag(gameMixer, "nobody", 0) ? 1 : 0);
  printf(", resumed %d", MIX_ResumeTag(gameMixer, "nobody") ? 1 : 0);
  printf(", paused %d", MIX_PauseTag(gameMixer, "nobody") ? 1 : 0);
  printf(", a gain below zero %d", MIX_SetTagGain(gameMixer, "edge", -1.0f) ? 1 : 0);
  printf(", the track's gain 0x%08x", floatBits(MIX_GetTrackGain(track)));
  tags = MIX_GetTrackTags(track, NULL);
  printf(", its tags:");
  for (i = 0; tags != NULL && tags[i] != NULL; i++)
    printf(" %s", tags[i]);
  SDL_free(tags);
  tagged = MIX_GetTaggedTracks(gameMixer, "edge", NULL);
  printf(", tracks of edge %d", tagged != NULL && tagged[0] == track && tagged[1] == NULL ? 1 : 0);
  SDL_free(tagged);
  printf("\n");
  MIX_SetTagGain(gameMixer, "edge", 1.0f);
  if (!MIX_PlayTrack(track, noLoops))
    fail("MIX_PlayTrack", 0);
  mixStep(gameMixer, &gameSpec, 2000, "tagged, playing");
  printf("  stopped by its tag with a fade of -10 ms %d", MIX_StopTag(gameMixer, "edge", -10) ? 1 : 0);
  printf(", playing %d\n", MIX_TrackPlaying(track) ? 1 : 0);
  MIX_UntagTrack(track, "edge");
  MIX_SetTrackAudio(track, NULL);

  /* two decoders and two groups, each first one ended first */
  first = MIX_CreateAudioDecoder_IO(memoryStream(findFile("wav u8 mono 8000")), true, 0);
  second = MIX_CreateAudioDecoder_IO(memoryStream(findFile("vorbis mono 22050, metadata")), true, 0);
  printf("  two decoders %d %d", first != NULL ? 1 : 0, second != NULL ? 1 : 0);
  MIX_DestroyAudioDecoder(first);
  MIX_DestroyAudioDecoder(second);
  groups[0] = MIX_CreateGroup(gameMixer);
  groups[1] = MIX_CreateGroup(gameMixer);
  printf(", two groups %d %d", groups[0] != NULL ? 1 : 0, groups[1] != NULL ? 1 : 0);
  MIX_SetTrackGroup(track, groups[1]);
  MIX_DestroyGroup(groups[0]);
  MIX_DestroyGroup(groups[1]);
  printf(", properties of no group %d", (int)MIX_GetGroupProperties(NULL));
  printf(", frequency ratio of no mixer 0x%08x\n", floatBits(MIX_GetMixerFrequencyRatio(NULL)));

  /* fades in and out of 3 to 8 channels (SDL_mixer fades the audio's own channels) */
  options = SDL_CreateProperties();
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_FADE_IN_FRAMES_NUMBER, 2000);
  for (i = 0; i < 6; i++)
  {
    long frames = 0, returned = 0, total = 0, totalReturned = 0;
    unsigned long long hash;
    audio = MIX_LoadAudio_IO(gameMixer, memoryStream(findFile(faded[i])), false, true);
    if (audio == NULL || !MIX_SetTrackAudio(track, audio) || !MIX_PlayTrack(track, options))
    {
      printf("  %s, faded:", faded[i]);
      printError();
      MIX_SetTrackAudio(track, NULL);
      MIX_DestroyAudio(audio);
      continue;
    }
    hash = mix(gameMixer, &gameSpec, track, 3000, &frames, &returned);
    total += frames;
    totalReturned += returned;
    MIX_StopTrack(track, 2500);
    hash = hashValue(hash, mix(gameMixer, &gameSpec, track, 20000, &frames, &returned));
    total += frames;
    totalReturned += returned;
    printf("  %s, faded in and out: %ld frames, %ld returned, %016llx\n", faded[i], total, totalReturned, hash);
    MIX_SetTrackAudio(track, NULL);
    MIX_DestroyAudio(audio);
  }
  SDL_DestroyProperties(options);

  /* stereo gains of exactly 1 on a mixer of gain 1 */
  unity.left = 1.0f;
  unity.right = 1.0f;
  MIX_SetMixerGain(gameMixer, 1.0f);
  MIX_SetTrackAudio(track, wavAudio);
  MIX_SetTrackStereo(track, &unity);
  playTrack(track, noLoops, 20000, "stereo gains of 1");
  MIX_SetTrackStereo(track, NULL);
  MIX_SetTrackAudio(track, NULL);
  MIX_DestroyTrack(track);
}

/* A mixer on an audio device (SDL's dummy driver): what MIX_Generate says of it. */
static void deviceMixer(void)
{
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  MIX_Mixer* mixer;
  printf("device mixer\n");
  SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
  mixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
  if (mixer == NULL)
  {
    printf("  created 0");
    printError();
    return;
  }
  printf("  created 1, device %d", SDL_GetNumberProperty(MIX_GetMixerProperties(mixer), MIX_PROP_MIXER_DEVICE_NUMBER, 0) != 0 ? 1 : 0);
  printf(", generated %d", MIX_Generate(mixer, output, 64));
  printError();
  MIX_DestroyMixer(mixer);
}

/* ---- The game's files ---- */

static MIX_Group* midMixGroup;
static MixWatch limiter;
static MIX_Track* soundTrack;

static int readFile(const char* path, Buffer* bytes)
{
  static unsigned char chunk[65536];
  FILE* f = fopen(path, "rb");
  size_t n;
  if (f == NULL)
    return 0;
  while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
    append(bytes, chunk, (long)n);
  fclose(f);
  return 1;
}

/* As the game's SoundInstanceSDL: its track in the mid-mix group (the limiter), looped or not, its gain and speed, panned, and
   sometimes started halfway (the game's delayed progress). */
static void playAsGame(MIX_Audio* audio, long index, Sint64 duration)
{
  MIX_StereoGains gains;
  float pan = (float)((int)(index % 11) - 5) / 5.0f;
  int looping = index % 7 == 0;
  long frames = 0, returned = 0;
  unsigned long long hash;
  Sint64 position;
  MIX_SetTrackAudio(soundTrack, audio);
  MIX_PlayTrack(soundTrack, looping ? endlessLoops : noLoops);
  MIX_SetTrackGain(soundTrack, 0.2f + 0.1f * (float)(index % 9));
  MIX_SetTrackFrequencyRatio(soundTrack, index % 5 == 0 ? 1.0f : 0.8f + 0.1f * (float)(index % 5));
  gains.left = 0.5f - pan * 0.5f;
  gains.right = 1.0f - gains.left;
  MIX_SetTrackStereo(soundTrack, &gains);
  if (index % 2 == 1 && duration > 0)
    MIX_SetTrackPlaybackPosition(soundTrack, duration / 2);
  hash = mix(gameMixer, &gameSpec, soundTrack, looping ? 3 * 44100 : 30 * 44100, &frames, &returned);
  position = MIX_GetTrackPlaybackPosition(soundTrack);
  printf("  played%s: %ld frames, %ld returned, position %lld, %016llx\n", looping ? " looping" : "", frames, returned,
         (long long)position, hash);
  MIX_StopTrack(soundTrack, 0);
  MIX_SetTrackAudio(soundTrack, NULL);
}

/* As the game's QueuedSoundInstanceSDL: a MIX_AudioDecoder decodes into an SDL_AudioStream of the mixer's format, fed from its get
   callback, which a tagged track plays (the game takes only files at the mixer's rate). */
static void playQueued(const Buffer* bytes)
{
  MIX_StereoGains center;
  MIX_Track* track = MIX_CreateTrack(gameMixer);
  SDL_AudioSpec raw;
  Feed feed;
  long frames = 0, returned = 0;
  unsigned long long hash;
  if (!startFeed(&feed, SDL_IOFromConstMem(bytes->data, (size_t)bytes->size), 2, 44100, 2000000))
  {
    printf("  queued:");
    printError();
    MIX_DestroyTrack(track);
    return;
  }
  memset(&raw, 0, sizeof(raw));
  MIX_GetAudioDecoderFormat(feed.decoder, &raw);
  if (raw.freq != 44100)
  {
    printf("  queued: %d Hz\n", raw.freq);
    endFeed(&feed);
    MIX_DestroyTrack(track);
    return;
  }
  center.left = 0.5f;
  center.right = 0.5f;
  MIX_TagTrack(track, "queued");
  MIX_SetTrackStereo(track, &center);
  MIX_SetTrackGroup(track, midMixGroup);
  MIX_SetTrackAudioStream(track, feed.stream);
  MIX_PlayTrack(track, 0);
  hash = mix(gameMixer, &gameSpec, track, 30 * 44100, &frames, &returned);
  printf("  queued: %ld frames, %ld returned, %016llx\n", frames, returned, hash);
  MIX_StopTrack(track, 0);
  MIX_UntagTrack(track, "queued");
  MIX_DestroyTrack(track);
  endFeed(&feed);
}

/* As the game's StreamInstanceSDL plays music: read from its SDL_IOStream, here from two fifths in, for half a second. */
static void playStreamed(const Buffer* bytes, Sint64 duration)
{
  SDL_IOStream* io = diskStream(bytes);
  SDL_PropertiesID options = SDL_CreateProperties();
  long frames = 0, returned = 0;
  unsigned long long hash;
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, 0);
  SDL_SetNumberProperty(options, MIX_PROP_PLAY_START_FRAME_NUMBER, duration > 0 ? duration * 2 / 5 : 0);
  if (!MIX_SetTrackIOStream(soundTrack, io, false))
  {
    printf("  streamed:");
    printError();
  }
  else if (!MIX_PlayTrack(soundTrack, options))
  {
    printf("  streamed, played:");
    printError();
  }
  else
  {
    MIX_SetTrackGain(soundTrack, 0.8f);
    MIX_SetTrackFrequencyRatio(soundTrack, 1.0f);
    MIX_SetTrackStereo(soundTrack, NULL);
    hash = mix(gameMixer, &gameSpec, soundTrack, 22050, &frames, &returned);
    printf("  streamed: %ld frames, %ld returned, position %lld, %016llx\n", frames, returned,
           (long long)MIX_GetTrackPlaybackPosition(soundTrack), hash);
  }
  MIX_StopTrack(soundTrack, 0);
  MIX_SetTrackAudio(soundTrack, NULL);
  SDL_CloseIO(io);
  SDL_DestroyProperties(options);
}

/* Loaded and decoded from its path. */
static void fromPath(const char* path)
{
  SDL_AudioSpec spec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  MIX_Audio* audio = MIX_LoadAudio(gameMixer, path, false);
  MIX_AudioDecoder* decoder;
  unsigned long long hash = FNV;
  long total = 0;
  if (audio == NULL)
  {
    printf("  from its path:");
    printError();
  }
  else
  {
    describe(audio, 1, "  from its path: ");
    MIX_DestroyAudio(audio);
  }
  decoder = MIX_CreateAudioDecoder(path, 0);
  if (decoder == NULL)
  {
    printf("  decoder from its path:");
    printError();
    return;
  }
  while (total < 44100 * 8)
  {
    int got = MIX_DecodeAudio(decoder, output, 8192, &spec);
    hash = hashValue(hash, got);
    if (got <= 0)
      break;
    hash = hashBytes(hash, output, got);
    total += got;
  }
  printf("  decoder from its path: %ld bytes, %016llx\n", total, hash);
  MIX_DestroyAudioDecoder(decoder);
}

/* One file of the game's: small ones loaded as the game loads its samples (predecoded), large ones (music) as they are read
   (their whole decoding is the vorbis harness's); some played as the game plays them. */
static void gameFile(const char* path, long index)
{
  Buffer bytes = {NULL, 0, 0};
  MIX_Audio* audio;
  SDL_AudioSpec spec;
  Sint64 duration;
  unsigned long long properties;
  int small;
  if (!readFile(path, &bytes))
  {
    printf("%s: cannot open\n", path);
    return;
  }
  small = bytes.size < 200000;
  printf("%s: %ld bytes", path, bytes.size);
  audio = MIX_LoadAudio_IO(gameMixer, SDL_IOFromConstMem(bytes.data, (size_t)bytes.size), small ? true : false, true);
  if (audio == NULL)
  {
    printError();
    release(&bytes);
    return;
  }
  memset(&spec, 0, sizeof(spec));
  MIX_GetAudioFormat(audio, &spec);
  duration = MIX_GetAudioDuration(audio);
  printf(", ");
  printSpec(&spec);
  printf(", duration %lld\n", (long long)duration);
  properties = propertiesHash(MIX_GetAudioProperties(audio), index % 40 == 0, "    ");
  printf("  properties %016llx\n", properties);
  if (small && index % 3 == 0)
    playAsGame(audio, index, duration);
  if (small && index % 16 == 5)
    playQueued(&bytes);
  if (!small && index % 25 == 0)
    playStreamed(&bytes, duration);
  if (index % 100 == 0)
    fromPath(path);
  MIX_DestroyAudio(audio);
  release(&bytes);
}

int main(int argc, char** argv)
{
  static const int mixers[8][3] = {{SDL_AUDIO_F32, 2, 44100}, {SDL_AUDIO_S16, 1, 22050}, {SDL_AUDIO_F32, 4, 48000},
                                   {SDL_AUDIO_S32, 6, 48000}, {SDL_AUDIO_F32, 8, 44100}, {SDL_AUDIO_U8, 2, 11025},
                                   {SDL_AUDIO_S16, 3, 32000}, {SDL_AUDIO_F32BE, 5, 22050}};
  int count, i;
  printf("sdl-mixer harness, version %d\n", MIX_Version());
  beforeInit();
  printf("init %d", MIX_Init() ? 1 : 0);
  printf(" %d\n", MIX_Init() ? 1 : 0);
  count = MIX_GetNumAudioDecoders();
  printf("decoders %d:", count);
  for (i = 0; i < count; i++)
    printf(" %s", MIX_GetAudioDecoder(i));
  printf("\n");

  wavFiles();
  oggFiles();
  tagFiles();
  gameSpec = makeSpec(SDL_AUDIO_F32, 2, 44100);
  gameMixer = MIX_CreateMixer(&gameSpec);
  if (gameMixer == NULL)
    fail("MIX_CreateMixer", 0);
  gameTrack = MIX_CreateTrack(gameMixer);
  noLoops = SDL_CreateProperties();
  SDL_SetNumberProperty(noLoops, MIX_PROP_PLAY_LOOPS_NUMBER, 0);
  endlessLoops = SDL_CreateProperties();
  SDL_SetNumberProperty(endlessLoops, MIX_PROP_PLAY_LOOPS_NUMBER, -1);
  for (i = 0; i < fileCount; i++)
    testFile(i);
  rawAudio();
  sines();
  loadOptions();
  tagSpans();

  wavAudio = MIX_LoadAudio_IO(gameMixer, memoryStream(findFile("wav s16 stereo 44100")), true, true);
  vorbisAudio = MIX_LoadAudio_IO(gameMixer, memoryStream(findFile("vorbis stereo 44100, looped twice")), false, true);
  opusAudio = MIX_LoadAudio_IO(gameMixer, memoryStream(findFile("opus stereo, endless loop")), false, true);
  if (wavAudio == NULL || vorbisAudio == NULL || opusAudio == NULL)
    fail("the scenarios' audio", 0);
  for (i = 0; i < 8; i++)
    scenario((SDL_AudioFormat)mixers[i][0], mixers[i][1], mixers[i][2]);
  spatialization();
  errors();
  edges();
  deviceMixer();

  midMixGroup = MIX_CreateGroup(gameMixer);
  startMixWatch(&limiter, 0.5f);
  MIX_SetGroupPostMixCallback(midMixGroup, onGroupMix, &limiter);
  soundTrack = MIX_CreateTrack(gameMixer);
  MIX_SetTrackGroup(soundTrack, midMixGroup);
  if (argc >= 2)
  {
    char line[4096];
    long index = 0;
    FILE* list = fopen(argv[1], "r");
    if (list == NULL)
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
      gameFile(line, index);
      ++index;
    }
    fclose(list);
    printf("%ld files\n", index);
  }
  printMixWatch("limiter", &limiter);

  MIX_DestroyAudio(wavAudio);
  MIX_DestroyAudio(vorbisAudio);
  MIX_DestroyAudio(opusAudio);
  SDL_DestroyProperties(noLoops);
  SDL_DestroyProperties(endlessLoops);
  MIX_Quit();
  MIX_Quit();
  printf("initialized after quitting %d\n", MIX_GetNumAudioDecoders());
  for (i = 0; i < fileCount; i++)
    release(&files[i]);
  return 0;
}
