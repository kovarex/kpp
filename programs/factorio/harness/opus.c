/* opus's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once
   with the C library and once converted with it, it must print the same bytes. The game decodes opus
   (SDL_mixer through opusfile), but its data has no .opus file, so the harness makes its own sound,
   with integers alone: tones, sweeps, noise, silence, clicks, voice-like pulses through two
   resonators, notes, a square louder than full scale and sound of a few steps; each channel after the
   first the same, its own, inverted or delayed. It runs:
   - the encoder: fixed and pseudo-random configurations (each rate, mono and stereo, the three
     applications, every frame duration from 2.5 to 120 ms, SILK, hybrid or CELT forced or chosen,
     bitrates from 500 b/s to the most, every complexity, VBR, constrained VBR and CBR, bandwidths,
     forced channels, signals, FEC (1, and 1.4's 2) with packet loss, DTX, LSB depths, prediction and
     phase inversion off, the expert frame duration with frames handed over two at a time, small
     packet buffers), by opus_encode or opus_encode_float, created or initialized in place, a setting
     changed or the state reset along the way; every packet hashed with what opus_packet_parse and the
     opus_packet_get_ functions say of it, and decoded twice: at its own rate and channels, losing
     packets (concealed, or recovered from the next packet's FEC), and at another rate and channel
     count with a gain, by the other API, where each packet's final range must be the encoder's;
   - bitrates and largest bandwidths that step up and down: SILK's bandwidth transitions, the mode
     switches and their frames of redundancy;
   - the repacketizer: SILK, hybrid and CELT packets joined up to 120 ms, taken out whole and in
     ranges, padded, unpadded and decoded;
   - multistream: opus_multistream_surround_encoder_create's families 0, 1, 2 and 255 at their channel
     counts (some at low bitrates, the surround masks reaching SILK and hybrid) and an encoder with its
     own mapping, settings changed along the way; decoded into every channel (with a gain, packets
     lost, concealed or recovered from FEC, damaged, the state reset: opusfile's ctls) and into two (one
     silent); each packet padded and unpadded; the streams' own encoder and decoder states;
   - projection: ambisonics of orders 1 to 3, with and without the two non-diegetic channels, the
     demixing matrix handed to the decoder, the ctls handed to the multistream ones;
   - damaged packets: real ones with bits flipped, cut short, another TOC or bytes added, and random
     bytes, each through opus_packet_parse and a decoder; the arguments the decoder refuses;
   - the rest: opus_strerror, the version, the states' sizes, the arguments the API refuses, ctls it
     does not know, opus_pcm_soft_clip.
   On Linux (clang 19) it runs 93.8% of opus's lines, and every function but six that opus's float build
   never calls.

     opus [LISTFILE] > output.txt (harness.cmd opus builds and compares both; the list file is not read) */
#include <opus.h>
#include <opus_multistream.h>
#include <opus_projection.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* opus_private.h's, which no public header has: the encoder's mode, forced as opus's own tests force it
   (OPUS_SET_FORCE_MODE: MODE_SILK_ONLY, MODE_HYBRID, MODE_CELT_ONLY, or OPUS_AUTO). */
#define FORCE_MODE_REQUEST 11002
#define MODE_SILK 1000
#define MODE_HYBRID 1001
#define MODE_CELT 1002

/* The most samples a packet holds (120 ms at 48 kHz), and the most bytes a packet of one stream has. */
#define MOST_SAMPLES 5760
#define MOST_BYTES 7662

static unsigned long long state = 0x9E3779B97F4A7C15ull;
static unsigned int nextRandom(void)
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (unsigned int)(state >> 16);
}

static unsigned int below(unsigned int count)
{
  return nextRandom() % count;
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

static unsigned long long hashValue(unsigned long long hash, long long value)
{
  unsigned char bytes[8];
  int i;
  for (i = 0; i < 8; ++i)
    bytes[i] = (unsigned char)(value >> (8 * i));
  return hashBytes(hash, bytes, 8);
}

/* Samples, by their bits: FNV-1a's steps over each 32-bit word. */
static unsigned long long hashFloats(unsigned long long hash, const float* samples, long count)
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

static unsigned long long hashShorts(unsigned long long hash, const opus_int16* samples, long count)
{
  long i;
  for (i = 0; i < count; ++i)
  {
    hash ^= (unsigned short)samples[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

/* ---- Sound ---- */

/* A sine of a 32-bit phase, with integers alone: a parabola for each half period, amplitude at its top. */
static long sine(unsigned int phase, long amplitude)
{
  long x = (long)((phase >> 16) & 0x7FFF);
  long parabola = (x * (32768 - x)) >> 13;
  long value = (parabola * amplitude) >> 15;
  return (phase & 0x80000000u) ? -value : value;
}

/* The phase step per sample of a frequency. */
static unsigned int stepOf(long frequency, opus_int32 rate)
{
  return (unsigned int)(((unsigned long long)frequency << 32) / (unsigned long long)rate);
}

/* A resonator's coefficients in Q14 for y = x + (a1 y1 - a2 y2) >> 14, its radius in Q14 below 1. */
static void resonator(long frequency, opus_int32 rate, long radius, long* a1, long* a2)
{
  long cosine = sine(stepOf(frequency, rate) + 0x40000000u, 32768);
  *a1 = (long)(((long long)2 * radius * cosine) >> 15);
  *a2 = (radius * radius) >> 14;
}

/* One kind of sound, for a part of a channel: 0 silence, 1 a tone, 2 a sweep, 3 noise, 4 low-passed noise,
   5 clicks, 6 a voice (pulses at a wandering pitch through two resonators), 7 notes (three harmonics
   that decay, a new note now and then), 8 a square at up to twice full scale, 9 a few steps of noise. */
typedef struct
{
  int kind;
  opus_int32 rate;
  long amplitude;
  unsigned int phase;
  unsigned int step;
  unsigned int sweep;
  long period;
  long count;
  long envelope;
  long low;
  int shift;
  long a1, a2, b1, b2;
  long long y1, y2, z1, z2;
} Generator;

static void startGenerator(Generator* generator, opus_int32 rate)
{
  long nyquist = rate / 2;
  memset(generator, 0, sizeof(Generator));
  generator->kind = (int)below(10);
  generator->rate = rate;
  generator->amplitude = 50 + (long)below(32000);
  generator->phase = nextRandom();
  generator->step = stepOf(30 + (long)below((unsigned int)(nyquist - 60)), rate);
  generator->sweep = (unsigned int)((int)below(2001) - 1000);
  generator->period = 2 + (long)below((unsigned int)(rate / 50));
  generator->envelope = generator->amplitude / 2;
  generator->shift = 1 + (int)below(6);
  if (generator->kind == 6)
  {
    generator->period = rate / (80 + (long)below(220));
    resonator(200 + (long)below(800), rate, 15000, &generator->a1, &generator->a2);
    resonator(800 + (long)below(2400), rate, 14000, &generator->b1, &generator->b2);
  }
  if (generator->kind == 7)
  {
    generator->step = stepOf(100 + (long)below(900), rate);
    generator->period = rate / 8 + (long)below((unsigned int)(rate / 2));
  }
}

static long generate(Generator* generator)
{
  long value = 0;
  switch (generator->kind)
  {
  case 1:
    value = sine(generator->phase, generator->amplitude);
    generator->phase += generator->step;
    break;
  case 2:
    value = sine(generator->phase, generator->amplitude);
    generator->phase += generator->step;
    generator->step += generator->sweep;
    break;
  case 3:
    value = ((long)(nextRandom() % 65536) - 32768) * generator->amplitude / 32768;
    break;
  case 4:
    value = ((long)(nextRandom() % 65536) - 32768) * generator->amplitude / 32768;
    generator->low += (value - generator->low) >> generator->shift;
    value = generator->low;
    break;
  case 5:
    value = generator->count % generator->period == 0 ? generator->amplitude : 0;
    break;
  case 6:
    {
      long long pulse = generator->count % generator->period == 0 ? generator->amplitude / 4 : 0;
      long long y = pulse + ((generator->a1 * generator->y1 - generator->a2 * generator->y2) >> 14);
      long long z = y + ((generator->b1 * generator->z1 - generator->b2 * generator->z2) >> 14);
      generator->y2 = generator->y1;
      generator->y1 = y;
      generator->z2 = generator->z1;
      generator->z1 = z;
      value = (long)(z >> 5);
      if (generator->count % 97 == 96 && generator->period > 20)
        generator->period += (long)below(3) - 1;
    }
    break;
  case 7:
    value = sine(generator->phase, generator->envelope) + sine(generator->phase * 2u, generator->envelope / 2) +
      sine(generator->phase * 3u, generator->envelope / 3);
    generator->phase += generator->step;
    generator->envelope -= generator->envelope >> 11;
    if (generator->count % generator->period == generator->period - 1)
    {
      generator->envelope = generator->amplitude / 2;
      generator->step = stepOf(100 + (long)below(900), generator->rate);
    }
    break;
  case 8:
    value = (generator->phase & 0x80000000u) ? 2 * generator->amplitude : -2 * generator->amplitude;
    generator->phase += generator->step;
    break;
  case 9:
    value = (long)below(7) - 3;
    break;
  default:
    break;
  }
  generator->count += 1;
  if (generator->kind != 8)
    value = value > 32767 ? 32767 : value < -32768 ? -32768 : value;
  return value;
}

/* Interleaved samples, as opus_encode takes them, and as floats (the same / 32768, the square's beyond 1). */
typedef struct
{
  int channels;
  long samples;
  opus_int16* pcm;
  float* pcmFloat;
} Sound;

static void makeSound(Sound* sound, int channels, opus_int32 rate, long samples)
{
  long* raw = (long*)malloc(sizeof(long) * (size_t)(samples * channels));
  long i = 0;
  long n;
  sound->channels = channels;
  sound->samples = samples;
  sound->pcm = (opus_int16*)malloc(sizeof(opus_int16) * (size_t)(samples * channels));
  sound->pcmFloat = (float*)malloc(sizeof(float) * (size_t)(samples * channels));
  while (i < samples)
  {
    long length = rate / 100 + (long)below((unsigned int)(rate / 2));
    long end = i + length < samples ? i + length : samples;
    int link = (int)below(4);
    long delay = 1 + (long)below(48);
    int c;
    for (c = 0; c < channels; ++c)
    {
      Generator generator;
      long j;
      startGenerator(&generator, rate);
      for (j = i; j < end; ++j)
      {
        long value;
        if (c == 0 || link == 1)
          value = generate(&generator);
        else if (link == 0)
          value = raw[j * channels];
        else if (link == 2)
          value = -raw[j * channels] / 2;
        else
          value = j >= delay ? raw[(j - delay) * channels] : 0;
        raw[j * channels + c] = value;
      }
    }
    i = end;
  }
  for (n = 0; n < samples * channels; ++n)
  {
    long value = raw[n];
    sound->pcm[n] = (opus_int16)(value > 32767 ? 32767 : value < -32768 ? -32768 : value);
    sound->pcmFloat[n] = (float)value / 32768.0f;
  }
  free(raw);
}

static void freeSound(Sound* sound)
{
  free(sound->pcm);
  free(sound->pcmFloat);
}

/* ---- The ctls, as opus_defines.h's macros make them: OPUS_SET_BITRATE(x) is OPUS_SET_BITRATE_REQUEST
   and x as an opus_int32, a get's argument an opus_int32*. A get returns the value, or its error less
   100000. ---- */

static int setEncoder(OpusEncoder* encoder, int request, opus_int32 value)
{
  return opus_encoder_ctl(encoder, request, value);
}

static opus_int32 getEncoder(OpusEncoder* encoder, int request)
{
  opus_int32 value = -77777;
  int result = opus_encoder_ctl(encoder, request, &value);
  return result == OPUS_OK ? value : result - 100000;
}

static opus_uint32 encoderRange(OpusEncoder* encoder)
{
  opus_uint32 range = 0;
  opus_encoder_ctl(encoder, OPUS_GET_FINAL_RANGE_REQUEST, &range);
  return range;
}

static int setDecoder(OpusDecoder* decoder, int request, opus_int32 value)
{
  return opus_decoder_ctl(decoder, request, value);
}

static opus_int32 getDecoder(OpusDecoder* decoder, int request)
{
  opus_int32 value = -77777;
  int result = opus_decoder_ctl(decoder, request, &value);
  return result == OPUS_OK ? value : result - 100000;
}

static opus_uint32 decoderRange(OpusDecoder* decoder)
{
  opus_uint32 range = 0;
  opus_decoder_ctl(decoder, OPUS_GET_FINAL_RANGE_REQUEST, &range);
  return range;
}

static const int encoderGets[] = {OPUS_GET_APPLICATION_REQUEST, OPUS_GET_BITRATE_REQUEST,
  OPUS_GET_MAX_BANDWIDTH_REQUEST, OPUS_GET_VBR_REQUEST, OPUS_GET_BANDWIDTH_REQUEST, OPUS_GET_COMPLEXITY_REQUEST,
  OPUS_GET_INBAND_FEC_REQUEST, OPUS_GET_PACKET_LOSS_PERC_REQUEST, OPUS_GET_DTX_REQUEST,
  OPUS_GET_VBR_CONSTRAINT_REQUEST, OPUS_GET_FORCE_CHANNELS_REQUEST, OPUS_GET_SIGNAL_REQUEST,
  OPUS_GET_LOOKAHEAD_REQUEST, OPUS_GET_SAMPLE_RATE_REQUEST, OPUS_GET_LSB_DEPTH_REQUEST,
  OPUS_GET_EXPERT_FRAME_DURATION_REQUEST, OPUS_GET_PREDICTION_DISABLED_REQUEST,
  OPUS_GET_PHASE_INVERSION_DISABLED_REQUEST, OPUS_GET_IN_DTX_REQUEST};

static unsigned long long encoderValues(OpusEncoder* encoder, unsigned long long hash)
{
  int i;
  for (i = 0; i < (int)(sizeof(encoderGets) / sizeof(encoderGets[0])); ++i)
    hash = hashValue(hash, getEncoder(encoder, encoderGets[i]));
  return hashValue(hash, encoderRange(encoder));
}

/* ---- Packets ---- */

/* What opus_packet_parse and the opus_packet_get_ functions say of a packet. */
static unsigned long long describePacket(unsigned long long hash, const unsigned char* packet, opus_int32 length,
  opus_int32 rate)
{
  unsigned char toc = 0;
  const unsigned char* frames[48];
  opus_int16 sizes[48];
  int offset = 0;
  int count = opus_packet_parse(packet, length, &toc, frames, sizes, &offset);
  int i;
  hash = hashValue(hash, count);
  if (count > 0)
  {
    hash = hashValue(hash, toc);
    hash = hashValue(hash, offset);
    for (i = 0; i < count; ++i)
    {
      hash = hashValue(hash, (long long)(frames[i] - packet));
      hash = hashValue(hash, sizes[i]);
    }
  }
  if (length > 0)
  {
    hash = hashValue(hash, opus_packet_get_bandwidth(packet));
    hash = hashValue(hash, opus_packet_get_samples_per_frame(packet, rate));
    hash = hashValue(hash, opus_packet_get_nb_channels(packet));
  }
  hash = hashValue(hash, opus_packet_get_nb_frames(packet, length));
  hash = hashValue(hash, opus_packet_get_nb_samples(packet, length, rate));
  return hash;
}

/* A few packets of every configuration, damaged at the end. */
#define POOL 360
static unsigned char pool[POOL][1500];
static int poolLength[POOL];
static int poolCount = 0;

static void keep(const unsigned char* packet, int length)
{
  if (poolCount == POOL || length < 3 || length > 1500 || below(8) != 0)
    return;
  memcpy(pool[poolCount], packet, (size_t)length);
  poolLength[poolCount] = length;
  poolCount += 1;
}

static float floatOut[MOST_SAMPLES * 2];
static opus_int16 shortOut[MOST_SAMPLES * 2];

/* One packet (NULL: lost) through a decoder, by the float or the int16 API; the result, the samples and
   what the decoder says after it, into the hash. */
static unsigned long long decodeOne(OpusDecoder* decoder, const unsigned char* packet, opus_int32 length, int frame,
  int fec, int useFloat, int channels, unsigned long long hash)
{
  int got;
  if (useFloat)
    got = opus_decode_float(decoder, packet, length, floatOut, frame, fec);
  else
    got = opus_decode(decoder, packet, length, shortOut, frame, fec);
  hash = hashValue(hash, got);
  if (got > 0)
    hash = useFloat ? hashFloats(hash, floatOut, (long)got * channels) : hashShorts(hash, shortOut, (long)got * channels);
  hash = hashValue(hash, decoderRange(decoder));
  hash = hashValue(hash, getDecoder(decoder, OPUS_GET_PITCH_REQUEST));
  hash = hashValue(hash, getDecoder(decoder, OPUS_GET_LAST_PACKET_DURATION_REQUEST));
  hash = hashValue(hash, getDecoder(decoder, OPUS_GET_BANDWIDTH_REQUEST));
  return hash;
}

/* ---- The encoder ---- */

static const opus_int32 rates[5] = {8000, 12000, 16000, 24000, 48000};
static const int applications[3] = {OPUS_APPLICATION_VOIP, OPUS_APPLICATION_AUDIO, OPUS_APPLICATION_RESTRICTED_LOWDELAY};
static const int durations[9] = {25, 50, 100, 200, 400, 600, 800, 1000, 1200};
static const int expertDurations[9] = {OPUS_FRAMESIZE_2_5_MS, OPUS_FRAMESIZE_5_MS, OPUS_FRAMESIZE_10_MS,
  OPUS_FRAMESIZE_20_MS, OPUS_FRAMESIZE_40_MS, OPUS_FRAMESIZE_60_MS, OPUS_FRAMESIZE_80_MS, OPUS_FRAMESIZE_100_MS,
  OPUS_FRAMESIZE_120_MS};
static const int bandwidths[6] = {OPUS_AUTO, OPUS_BANDWIDTH_NARROWBAND, OPUS_BANDWIDTH_MEDIUMBAND, OPUS_BANDWIDTH_WIDEBAND,
  OPUS_BANDWIDTH_SUPERWIDEBAND, OPUS_BANDWIDTH_FULLBAND};
static const int signals[3] = {OPUS_AUTO, OPUS_SIGNAL_VOICE, OPUS_SIGNAL_MUSIC};
static const int modes[4] = {OPUS_AUTO, MODE_SILK, MODE_HYBRID, MODE_CELT};

/* An encoder's configuration. duration: a frame's, in tenths of a millisecond (its index in durations);
   mode: forced, or OPUS_AUTO; expert: OPUS_SET_EXPERT_FRAME_DURATION set to the frame's duration, and
   opus_encode handed two frames each time (it encodes one, its analysis reads both); created: by
   opus_encoder_create, else opus_encoder_init in place. */
typedef struct
{
  int rate;
  int channels;
  int application;
  int duration;
  int mode;
  opus_int32 bitrate;
  int complexity;
  int vbr;
  int constrained;
  int bandwidth;
  int maxBandwidth;
  int forceChannels;
  int signal;
  int fec;
  int loss;
  int dtx;
  int depth;
  int noPrediction;
  int noPhaseInversion;
  int expert;
  int useFloat;
  int maxBytes;
  int created;
  int frames;
} Configuration;

/* What a stream usually is (an Ogg Opus file's defaults, VoIP with FEC and DTX, low delay), and the
   frame durations' extremes. */
static const Configuration fixedConfigurations[] = {
  {4, 2, 1, 3, OPUS_AUTO, OPUS_AUTO, 10, 1, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_AUTO,
    0, 0, 0, 24, 0, 0, 0, 1, 4000, 1, 100},
  {2, 1, 0, 3, OPUS_AUTO, 16000, 5, 1, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_SIGNAL_VOICE,
    1, 15, 1, 16, 0, 0, 0, 0, 4000, 1, 100},
  {4, 1, 2, 1, OPUS_AUTO, 64000, 10, 0, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_AUTO,
    0, 0, 0, 16, 0, 0, 0, 1, 4000, 0, 200},
  {4, 2, 1, 8, OPUS_AUTO, 96000, 9, 1, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_SIGNAL_MUSIC,
    0, 0, 0, 24, 0, 0, 0, 0, 4000, 1, 10},
  {0, 1, 0, 5, OPUS_AUTO, 6000, 2, 0, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_AUTO,
    1, 30, 1, 8, 1, 0, 0, 1, 4000, 0, 20},
  {4, 2, 1, 0, MODE_CELT, OPUS_BITRATE_MAX, 10, 0, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, 1, OPUS_AUTO,
    0, 0, 0, 24, 0, 1, 0, 1, 4000, 1, 200},
  {3, 2, 0, 3, MODE_HYBRID, 32000, 8, 1, 1, OPUS_BANDWIDTH_SUPERWIDEBAND, OPUS_BANDWIDTH_FULLBAND, OPUS_AUTO, OPUS_AUTO,
    1, 5, 0, 16, 0, 0, 1, 0, 4000, 0, 40},
  {1, 2, 0, 4, MODE_SILK, 20000, 10, 1, 0, OPUS_AUTO, OPUS_BANDWIDTH_FULLBAND, 2, OPUS_AUTO,
    1, 20, 1, 16, 0, 0, 1, 1, 4000, 1, 30},
};

#define CONFIGURATIONS 200

static opus_int32 randomBitrate(void)
{
  unsigned int pick = below(16);
  unsigned int shift;
  if (pick == 0)
    return OPUS_AUTO;
  if (pick == 1)
    return OPUS_BITRATE_MAX;
  if (pick == 2)
    return 500 + (opus_int32)below(6000);
  shift = below(7);
  return (6000 << shift) + (opus_int32)below(8000);
}

static void randomConfiguration(Configuration* c)
{
  c->rate = (int)below(5);
  c->channels = 1 + (int)below(2);
  c->application = (int)below(3);
  c->duration = (int)below(9);
  c->mode = below(3) == 0 ? modes[below(4)] : OPUS_AUTO;
  c->bitrate = randomBitrate();
  c->complexity = (int)below(11);
  c->vbr = (int)below(2);
  c->constrained = (int)below(2);
  c->bandwidth = below(3) == 0 ? bandwidths[below(6)] : OPUS_AUTO;
  c->maxBandwidth = below(4) == 0 ? bandwidths[1 + below(5)] : OPUS_BANDWIDTH_FULLBAND;
  c->forceChannels = below(4) == 0 ? 1 + (int)below(2) : OPUS_AUTO;
  c->signal = signals[below(3)];
  c->fec = (int)below(3);
  c->loss = below(2) == 0 ? (int)below(40) : 0;
  c->dtx = below(3) == 0;
  c->depth = 8 + (int)below(17);
  c->noPrediction = below(6) == 0;
  c->noPhaseInversion = below(6) == 0;
  c->expert = below(6) == 0;
  c->useFloat = (int)below(2);
  c->maxBytes = below(10) == 0 ? 1 + (int)below(200) : 4000;
  c->created = (int)below(2);
  c->frames = (int)(5000 + below(10000)) / durations[c->duration];
  if (c->frames < 1)
    c->frames = 1;
}

static const char* applicationName(int application)
{
  return application == 0 ? "voip" : application == 1 ? "audio" : "lowdelay";
}

static const char* modeName(int mode)
{
  return mode == MODE_SILK ? "silk" : mode == MODE_HYBRID ? "hybrid" : mode == MODE_CELT ? "celt" : "auto";
}

static unsigned long long configure(OpusEncoder* encoder, const Configuration* c)
{
  unsigned long long hash = FNV_START;
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_BITRATE_REQUEST, c->bitrate));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_COMPLEXITY_REQUEST, c->complexity));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_VBR_REQUEST, c->vbr));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_VBR_CONSTRAINT_REQUEST, c->constrained));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_BANDWIDTH_REQUEST, c->bandwidth));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_MAX_BANDWIDTH_REQUEST, c->maxBandwidth));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_FORCE_CHANNELS_REQUEST, c->forceChannels));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_SIGNAL_REQUEST, c->signal));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_INBAND_FEC_REQUEST, c->fec));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_PACKET_LOSS_PERC_REQUEST, c->loss));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_DTX_REQUEST, c->dtx));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_LSB_DEPTH_REQUEST, c->depth));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_PREDICTION_DISABLED_REQUEST, c->noPrediction));
  hash = hashValue(hash, setEncoder(encoder, OPUS_SET_PHASE_INVERSION_DISABLED_REQUEST, c->noPhaseInversion));
  hash = hashValue(hash, setEncoder(encoder, FORCE_MODE_REQUEST, c->mode));
  if (c->expert)
    hash = hashValue(hash, setEncoder(encoder, OPUS_SET_EXPERT_FRAME_DURATION_REQUEST, expertDurations[c->duration]));
  return hash;
}

/* A setting changed between two frames, or the encoder's state reset. */
/* A plain or a multistream encoder's ctl with an opus_int32 (OPUS_RESET_STATE is given one it does not read). */
typedef int (*Set)(void* encoder, int request, opus_int32 value);

static int setPlain(void* encoder, int request, opus_int32 value)
{
  return opus_encoder_ctl((OpusEncoder*)encoder, request, value);
}

static int setMultistream(void* encoder, int request, opus_int32 value)
{
  return opus_multistream_encoder_ctl((OpusMSEncoder*)encoder, request, value);
}

static unsigned long long change(void* encoder, Set set, unsigned long long hash)
{
  unsigned int which = below(10);
  hash = hashValue(hash, which);
  switch (which)
  {
  case 0:
    return hashValue(hash, set(encoder, OPUS_SET_BITRATE_REQUEST, randomBitrate()));
  case 1:
    return hashValue(hash, set(encoder, OPUS_SET_COMPLEXITY_REQUEST, (opus_int32)below(11)));
  case 2:
    return hashValue(hash, set(encoder, OPUS_SET_BANDWIDTH_REQUEST, bandwidths[below(6)]));
  case 3:
    return hashValue(hash, set(encoder, OPUS_SET_SIGNAL_REQUEST, signals[below(3)]));
  case 4:
    return hashValue(hash, set(encoder, FORCE_MODE_REQUEST, modes[below(4)]));
  case 5:
    return hashValue(hash, set(encoder, OPUS_SET_PACKET_LOSS_PERC_REQUEST, (opus_int32)below(40)));
  case 6:
    return hashValue(hash, set(encoder, OPUS_SET_VBR_REQUEST, (opus_int32)below(2)));
  case 7:
    /* (refused once a frame is encoded, unless it is the same) */
    return hashValue(hash, set(encoder, OPUS_SET_APPLICATION_REQUEST, applications[below(3)]));
  case 8:
    return hashValue(hash, set(encoder, OPUS_SET_INBAND_FEC_REQUEST, (opus_int32)below(3)));
  default:
    return hashValue(hash, set(encoder, OPUS_RESET_STATE, 0));
  }
}

static void runConfiguration(int index, const Configuration* c)
{
  opus_int32 rate = rates[c->rate];
  int frame = (int)(rate * durations[c->duration] / 10000);
  int maxBytes = c->maxBytes;
  unsigned char* packets = (unsigned char*)malloc((size_t)c->frames * (size_t)maxBytes);
  int* lengths = (int*)malloc(sizeof(int) * (size_t)c->frames);
  opus_uint32* ranges = (opus_uint32*)malloc(sizeof(opus_uint32) * (size_t)c->frames);
  OpusEncoder* encoder;
  OpusDecoder* decoder;
  Sound sound;
  int error = 0;
  int f;
  long total = 0;
  int errors = 0;
  int changes = 0;
  unsigned long long settings;
  unsigned long long hash = FNV_START;
  unsigned long long described = FNV_START;
  unsigned long long decoded = FNV_START;
  unsigned long long other = FNV_START;
  int lost = 0;
  int recovered = 0;
  int pending = 0;
  int resetAt;
  opus_int32 otherRate;
  int otherChannels;
  int gain;
  int differ = 0;

  printf("encode %d: %d Hz, %d channels, %s, %d.%d ms, mode %s, bitrate %d, complexity %d, vbr %d, constrained %d, "
    "bandwidth %d, max %d, channels %d, signal %d, fec %d, loss %d, dtx %d, depth %d, no prediction %d, no phase "
    "inversion %d, expert %d, %s, %d bytes, %s, %d frames:", index, (int)rate, c->channels,
    applicationName(c->application), durations[c->duration] / 10, durations[c->duration] % 10, modeName(c->mode),
    (int)c->bitrate, c->complexity, c->vbr, c->constrained, c->bandwidth, c->maxBandwidth, c->forceChannels, c->signal,
    c->fec, c->loss, c->dtx, c->depth, c->noPrediction, c->noPhaseInversion, c->expert, c->useFloat ? "float" : "int16",
    maxBytes, c->created ? "created" : "initialized", c->frames);
  makeSound(&sound, c->channels, rate, (long)(c->frames + 2) * frame);
  if (c->created)
    encoder = opus_encoder_create(rate, c->channels, applications[c->application], &error);
  else
  {
    encoder = (OpusEncoder*)malloc((size_t)opus_encoder_get_size(c->channels));
    error = opus_encoder_init(encoder, rate, c->channels, applications[c->application]);
  }
  if (error != OPUS_OK)
  {
    printf(" error %d\n", error);
    if (!c->created)
      free(encoder);
    freeSound(&sound);
    free(packets);
    free(lengths);
    free(ranges);
    return;
  }
  settings = configure(encoder, c);
  for (f = 0; f < c->frames; ++f)
  {
    long at = (long)f * frame * c->channels;
    int size = c->expert ? 2 * frame : frame;
    unsigned char* packet = packets + (long)f * maxBytes;
    int bytes;
    if (f > 0 && below(24) == 0)
    {
      settings = change(encoder, setPlain, settings);
      changes += 1;
    }
    if (c->useFloat)
      bytes = opus_encode_float(encoder, sound.pcmFloat + at, size, packet, maxBytes);
    else
      bytes = opus_encode(encoder, sound.pcm + at, size, packet, maxBytes);
    lengths[f] = bytes;
    ranges[f] = encoderRange(encoder);
    hash = hashValue(hash, bytes);
    hash = hashValue(hash, ranges[f]);
    hash = hashValue(hash, getEncoder(encoder, OPUS_GET_BANDWIDTH_REQUEST));
    hash = hashValue(hash, getEncoder(encoder, OPUS_GET_IN_DTX_REQUEST));
    if (bytes > 0)
    {
      hash = hashBytes(hash, packet, bytes);
      described = describePacket(described, packet, bytes, rate);
      total += bytes;
      keep(packet, bytes);
    }
    else
      errors += 1;
  }
  settings = encoderValues(encoder, settings);
  if (c->created)
    opus_encoder_destroy(encoder);
  else
    free(encoder);
  printf(" %ld bytes, %d errors, %d changes, packets %016llx, described %016llx, settings %016llx", total, errors,
    changes, hash, described, settings);

  /* At the encoder's rate and channels, losing packets: each lost one concealed, the last of a run recovered
     from the next packet's FEC when the encoder was told to add it; the state reset once. */
  decoder = c->created ? (OpusDecoder*)malloc((size_t)opus_decoder_get_size(c->channels)) : NULL;
  if (decoder)
    error = opus_decoder_init(decoder, rate, c->channels);
  else
    decoder = opus_decoder_create(rate, c->channels, &error);
  resetAt = (int)below((unsigned int)c->frames * 2);
  decoded = hashValue(decoded, setDecoder(decoder, OPUS_SET_PHASE_INVERSION_DISABLED_REQUEST, c->noPhaseInversion));
  for (f = 0; f < c->frames; ++f)
  {
    const unsigned char* packet = packets + (long)f * maxBytes;
    if (lengths[f] <= 0)
      continue;
    if (c->loss > 0 && (int)below(100) < c->loss + 5)
    {
      pending += 1;
      lost += 1;
      continue;
    }
    while (pending > 0)
    {
      opus_int32 duration = getDecoder(decoder, OPUS_GET_LAST_PACKET_DURATION_REQUEST);
      if (duration <= 0)
        duration = rate / 50;
      if (pending == 1 && c->fec)
      {
        decoded = decodeOne(decoder, packet, lengths[f], duration, 1, c->useFloat, c->channels, decoded);
        recovered += 1;
      }
      else
        decoded = decodeOne(decoder, NULL, 0, duration, 0, c->useFloat, c->channels, decoded);
      pending -= 1;
    }
    if (f == resetAt)
      decoded = hashValue(decoded, opus_decoder_ctl(decoder, OPUS_RESET_STATE));
    decoded = hashValue(decoded, opus_decoder_get_nb_samples(decoder, packet, lengths[f]));
    decoded = decodeOne(decoder, packet, lengths[f], MOST_SAMPLES * rate / 48000, 0, c->useFloat, c->channels, decoded);
  }
  for (; pending > 0; --pending)
    decoded = decodeOne(decoder, NULL, 0, rate / 50, 0, c->useFloat, c->channels, decoded);
  decoded = hashValue(decoded, getDecoder(decoder, OPUS_GET_PHASE_INVERSION_DISABLED_REQUEST));
  if (c->created)
    free(decoder);
  else
    opus_decoder_destroy(decoder);
  printf(", lost %d (%d by fec), decoded %016llx", lost, recovered, decoded);

  /* At another rate and channel count, by the other API, with a gain: every packet, each one's final range
     the encoder's. */
  otherRate = rates[below(5)];
  otherChannels = 1 + (int)below(2);
  gain = (int)below(3073) - 1536;
  decoder = opus_decoder_create(otherRate, otherChannels, &error);
  other = hashValue(other, setDecoder(decoder, OPUS_SET_GAIN_REQUEST, gain));
  other = hashValue(other, getDecoder(decoder, OPUS_GET_GAIN_REQUEST));
  for (f = 0; f < c->frames; ++f)
  {
    if (lengths[f] <= 0)
      continue;
    other = decodeOne(decoder, packets + (long)f * maxBytes, lengths[f], MOST_SAMPLES * otherRate / 48000, 0,
      !c->useFloat, otherChannels, other);
    if (decoderRange(decoder) != ranges[f])
      differ += 1;
  }
  other = hashValue(other, getDecoder(decoder, OPUS_GET_SAMPLE_RATE_REQUEST));
  opus_decoder_destroy(decoder);
  printf(", at %d Hz, %d channels, gain %d: %016llx, %d ranges differ\n", (int)otherRate, otherChannels, gain, other,
    differ);
  freeSound(&sound);
  free(packets);
  free(lengths);
  free(ranges);
}

static void encoders(void)
{
  int i;
  int fixed = (int)(sizeof(fixedConfigurations) / sizeof(fixedConfigurations[0]));
  for (i = 0; i < fixed; ++i)
    runConfiguration(i, &fixedConfigurations[i]);
  for (; i < CONFIGURATIONS; ++i)
  {
    Configuration c;
    randomConfiguration(&c);
    runConfiguration(i, &c);
  }
}

/* Bandwidth and mode switches: an encoder told a bitrate (and, for the last two, a largest bandwidth) that steps
   up and down every 15 frames, which takes SILK through its transition filter and the encoder through its mode
   switches with their frames of redundancy; every packet decoded. */
static void switches(void)
{
  static const opus_int32 bitrates[13] = {8000, 12000, 16000, 24000, 40000, 64000, 24000, 12000, 9000, 6000, 32000, 128000,
    10000};
  int s;
  for (s = 0; s < 4; ++s)
  {
    int channels = 1 + s % 2;
    int frames = 200;
    int error = 0;
    OpusEncoder* encoder = opus_encoder_create(48000, channels, s < 2 ? OPUS_APPLICATION_VOIP : OPUS_APPLICATION_AUDIO, &error);
    OpusDecoder* decoder = opus_decoder_create(48000, channels, &error);
    unsigned char packet[1500];
    unsigned long long hash = FNV_START;
    unsigned long long decoded = FNV_START;
    Sound sound;
    int f;
    makeSound(&sound, channels, 48000, (long)frames * 960);
    for (f = 0; f < frames; ++f)
    {
      int length;
      if (f % 15 == 0)
      {
        hash = hashValue(hash, setEncoder(encoder, OPUS_SET_BITRATE_REQUEST, bitrates[(f / 15 + s) % 13]));
        if (s >= 2)
          hash = hashValue(hash, setEncoder(encoder, OPUS_SET_MAX_BANDWIDTH_REQUEST, bandwidths[1 + (f / 15) % 5]));
      }
      if (s % 2)
        length = opus_encode_float(encoder, sound.pcmFloat + (long)f * 960 * channels, 960, packet, 1500);
      else
        length = opus_encode(encoder, sound.pcm + (long)f * 960 * channels, 960, packet, 1500);
      hash = hashValue(hash, length);
      hash = hashValue(hash, encoderRange(encoder));
      if (length <= 0)
        continue;
      hash = hashBytes(hash, packet, length);
      hash = describePacket(hash, packet, length, 48000);
      decoded = decodeOne(decoder, packet, length, 960, 0, s % 2, channels, decoded);
    }
    printf("switches %d: %d channels, %s: packets %016llx, decoded %016llx\n", s, channels, s < 2 ? "voip" : "audio", hash,
      decoded);
    opus_encoder_destroy(encoder);
    opus_decoder_destroy(decoder);
    freeSound(&sound);
  }
}

/* ---- The repacketizer ---- */

static const int paddings[7] = {1, 254, 255, 256, 509, 510, 765};
static unsigned char joined[MOST_BYTES * 2];
static unsigned char ranged[MOST_BYTES * 2];
static unsigned char padded[MOST_BYTES * 2 + 1024];

/* Takes out what the repacketizer holds: whole, a range, into too little room; the whole one decoded,
   padded and unpadded. Then starts it again. */
static unsigned long long flush(OpusRepacketizer* repacketizer, OpusDecoder* decoder, int channels,
  unsigned long long hash)
{
  int frames = opus_repacketizer_get_nb_frames(repacketizer);
  opus_int32 length = opus_repacketizer_out(repacketizer, joined, (opus_int32)sizeof(joined));
  unsigned char little[2];
  hash = hashValue(hash, frames);
  hash = hashValue(hash, length);
  if (length > 0)
  {
    /* (some paddings of 255 bytes and more: a padding's count is written in bytes of 255) */
    opus_int32 longer = length + (below(2) ? paddings[below(7)] : 1 + (opus_int32)below(600));
    int result;
    hash = hashBytes(hash, joined, length);
    hash = decodeOne(decoder, joined, length, MOST_SAMPLES, 0, 1, channels, hash);
    memcpy(padded, joined, (size_t)length);
    result = opus_packet_pad(padded, length, longer);
    hash = hashValue(hash, result);
    if (result == OPUS_OK)
    {
      hash = hashBytes(hash, padded, longer);
      hash = decodeOne(decoder, padded, longer, MOST_SAMPLES, 0, 0, channels, hash);
      result = opus_packet_unpad(padded, longer);
      hash = hashValue(hash, result);
      if (result > 0)
        hash = hashBytes(hash, padded, result);
    }
  }
  if (frames > 1)
  {
    int begin = (int)below((unsigned int)frames);
    int end = begin + 1 + (int)below((unsigned int)(frames - begin));
    opus_int32 part = opus_repacketizer_out_range(repacketizer, begin, end, ranged, (opus_int32)sizeof(ranged));
    hash = hashValue(hash, begin);
    hash = hashValue(hash, end);
    hash = hashValue(hash, part);
    if (part > 0)
      hash = hashBytes(hash, ranged, part);
    hash = hashValue(hash, opus_repacketizer_out_range(repacketizer, end, begin, ranged, (opus_int32)sizeof(ranged)));
  }
  hash = hashValue(hash, opus_repacketizer_out(repacketizer, little, 1));
  opus_repacketizer_init(repacketizer);
  return hash;
}

static void repacketize(void)
{
  /* mode, duration's index, channels, rate's index */
  static const int setups[][4] = {{MODE_CELT, 0, 2, 4}, {MODE_CELT, 1, 1, 4}, {MODE_CELT, 2, 2, 3},
    {MODE_CELT, 3, 1, 4}, {MODE_SILK, 2, 1, 2}, {MODE_SILK, 3, 2, 0}, {MODE_SILK, 4, 1, 1}, {MODE_SILK, 5, 2, 2},
    {MODE_HYBRID, 2, 2, 4}, {MODE_HYBRID, 3, 1, 4}, {OPUS_AUTO, 3, 2, 4}, {OPUS_AUTO, 1, 1, 2}};
  OpusRepacketizer* repacketizer = opus_repacketizer_create();
  OpusRepacketizer* inPlace = (OpusRepacketizer*)malloc((size_t)opus_repacketizer_get_size());
  int s;
  opus_repacketizer_init(inPlace);
  for (s = 0; s < (int)(sizeof(setups) / sizeof(setups[0])); ++s)
  {
    opus_int32 rate = rates[setups[s][3]];
    int channels = setups[s][2];
    int frame = (int)(rate * durations[setups[s][1]] / 10000);
    int count = 30;
    unsigned char* packets = (unsigned char*)malloc((size_t)count * 1500);
    int lengths[30];
    Sound sound;
    int error = 0;
    OpusEncoder* encoder = opus_encoder_create(rate, channels, OPUS_APPLICATION_AUDIO, &error);
    OpusDecoder* decoder = opus_decoder_create(48000, 2, &error);
    OpusRepacketizer* used = s % 2 ? inPlace : repacketizer;
    unsigned long long hash = FNV_START;
    int p;
    makeSound(&sound, channels, rate, (long)count * frame);
    setEncoder(encoder, FORCE_MODE_REQUEST, setups[s][0]);
    setEncoder(encoder, OPUS_SET_FORCE_CHANNELS_REQUEST, channels);
    setEncoder(encoder, OPUS_SET_BITRATE_REQUEST, 12000 * channels + (opus_int32)below(40000));
    if (setups[s][0] == MODE_SILK)
      setEncoder(encoder, OPUS_SET_BANDWIDTH_REQUEST, rate >= 16000 ? OPUS_BANDWIDTH_WIDEBAND : OPUS_BANDWIDTH_NARROWBAND);
    else if (setups[s][0] != OPUS_AUTO)
      setEncoder(encoder, OPUS_SET_BANDWIDTH_REQUEST, OPUS_BANDWIDTH_FULLBAND);
    for (p = 0; p < count; ++p)
    {
      lengths[p] = opus_encode(encoder, sound.pcm + (long)p * frame * channels, frame, packets + (long)p * 1500, 1500);
      hash = hashValue(hash, lengths[p]);
    }
    for (p = 0; p < count; ++p)
    {
      int result;
      if (lengths[p] <= 0)
        continue;
      result = opus_repacketizer_cat(used, packets + (long)p * 1500, lengths[p]);
      hash = hashValue(hash, result);
      if (result != OPUS_OK || below(7) == 0)
      {
        hash = flush(used, decoder, 2, hash);
        if (result != OPUS_OK)
          hash = hashValue(hash, opus_repacketizer_cat(used, packets + (long)p * 1500, lengths[p]));
      }
    }
    hash = flush(used, decoder, 2, hash);
    /* (a packet of another configuration, after one held) */
    if (lengths[0] > 0 && lengths[1] > 0)
    {
      unsigned char changed[1500];
      memcpy(changed, packets + 1500, (size_t)lengths[1]);
      changed[0] ^= 0x08;
      hash = hashValue(hash, opus_repacketizer_cat(used, packets, lengths[0]));
      hash = hashValue(hash, opus_repacketizer_cat(used, changed, lengths[1]));
      hash = flush(used, decoder, 2, hash);
    }
    printf("repacketize %d: %s, %d.%d ms, %d channels, %d Hz: %016llx\n", s, modeName(setups[s][0]),
      durations[setups[s][1]] / 10, durations[setups[s][1]] % 10, channels, (int)rate, hash);
    opus_encoder_destroy(encoder);
    opus_decoder_destroy(decoder);
    freeSound(&sound);
    free(packets);
  }
  opus_repacketizer_destroy(repacketizer);
  free(inPlace);
}

/* ---- Multistream ---- */

/* What a multistream decoder says (opusfile sets its gain and resets it). */
static const int multistreamDecoderGets[] = {OPUS_GET_BANDWIDTH_REQUEST, OPUS_GET_SAMPLE_RATE_REQUEST, OPUS_GET_GAIN_REQUEST,
  OPUS_GET_LAST_PACKET_DURATION_REQUEST, OPUS_GET_PHASE_INVERSION_DISABLED_REQUEST};

static unsigned long long multistreamValues(OpusMSEncoder* encoder, OpusMSDecoder* decoder, unsigned long long hash)
{
  int i;
  opus_uint32 range = 0;
  for (i = 0; i < (int)(sizeof(encoderGets) / sizeof(encoderGets[0])); ++i)
  {
    opus_int32 value = -77777;
    hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, encoderGets[i], &value));
    hash = hashValue(hash, value);
  }
  for (i = 0; i < (int)(sizeof(multistreamDecoderGets) / sizeof(multistreamDecoderGets[0])); ++i)
  {
    opus_int32 value = -77777;
    hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, multistreamDecoderGets[i], &value));
    hash = hashValue(hash, value);
  }
  hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, OPUS_GET_FINAL_RANGE_REQUEST, &range));
  return hashValue(hash, range);
}

/* The packets of a multistream encoder, a setting changed now and then, decoded into every channel (with a gain,
   each 6th packet lost first: concealed, or recovered from its FEC; the state reset half way) and into two (the
   first silent, the second the last channel; one channel: the first); each 3rd packet padded and unpadded, each
   7th also decoded cut short and into too little room. */
static unsigned long long multistreamRun(OpusMSEncoder* encoder, opus_int32 rate, int channels, int streams,
  int coupled, const unsigned char* mapping, int frame, int frames, int useFloat, unsigned long long hash)
{
  int error = 0;
  OpusMSDecoder* decoder = opus_multistream_decoder_create(rate, channels, streams, coupled, mapping, &error);
  unsigned char twoMapping[2];
  int twoChannels = channels > 1 ? 2 : 1;
  OpusMSDecoder* two;
  float* outFloat;
  opus_int16* outShort;
  unsigned char* packet;
  Sound sound;
  OpusEncoder* first = NULL;
  OpusDecoder* firstDecoder = NULL;
  int differ = 0;
  int changes = 0;
  int f;
  hash = hashValue(hash, error);
  if (!decoder)
    return hash;
  outFloat = (float*)malloc(sizeof(float) * (size_t)(MOST_SAMPLES * channels));
  outShort = (opus_int16*)malloc(sizeof(opus_int16) * (size_t)(MOST_SAMPLES * channels));
  packet = (unsigned char*)malloc((size_t)(MOST_BYTES * streams + 1024));
  twoMapping[0] = channels > 1 ? 255 : mapping[0];
  twoMapping[1] = mapping[channels - 1];
  two = opus_multistream_decoder_create(rate, twoChannels, streams, coupled, twoMapping, &error);
  hash = hashValue(hash, error);
  hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, OPUS_MULTISTREAM_GET_ENCODER_STATE_REQUEST, (opus_int32)0,
    &first));
  hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, OPUS_MULTISTREAM_GET_DECODER_STATE_REQUEST, (opus_int32)0,
    &firstDecoder));
  /* (a stream it has not: refused, first kept) */
  {
    OpusEncoder* none = NULL;
    hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, OPUS_MULTISTREAM_GET_ENCODER_STATE_REQUEST,
      (opus_int32)streams, &none));
  }
  hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, OPUS_SET_GAIN_REQUEST, (opus_int32)below(2049) - 1024));
  hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, OPUS_SET_PHASE_INVERSION_DISABLED_REQUEST, (opus_int32)below(2)));
  makeSound(&sound, channels, rate, (long)frames * frame);
  for (f = 0; f < frames; ++f)
  {
    long at = (long)f * frame * channels;
    int length;
    opus_uint32 range = 0;
    opus_uint32 decodedRange = 0;
    int got;
    if (f > 0 && below(10) == 0)
    {
      hash = change(encoder, setMultistream, hash);
      changes += 1;
    }
    if (useFloat)
      length = opus_multistream_encode_float(encoder, sound.pcmFloat + at, frame, packet, MOST_BYTES * streams);
    else
      length = opus_multistream_encode(encoder, sound.pcm + at, frame, packet, MOST_BYTES * streams);
    hash = hashValue(hash, length);
    if (length <= 0)
      continue;
    hash = hashBytes(hash, packet, length);
    opus_multistream_encoder_ctl(encoder, OPUS_GET_FINAL_RANGE_REQUEST, &range);
    hash = hashValue(hash, range);
    if (first)
      hash = hashValue(hash, getEncoder(first, OPUS_GET_BANDWIDTH_REQUEST));
    if (f % 3 == 1)
    {
      opus_int32 longer = length + 1 + (opus_int32)below(200);
      int result = opus_multistream_packet_pad(packet, length, longer, streams);
      hash = hashValue(hash, result);
      if (result == OPUS_OK)
      {
        hash = hashBytes(hash, packet, longer);
        result = opus_multistream_packet_unpad(packet, longer, streams);
        hash = hashValue(hash, result);
        if (result > 0)
          length = result;
      }
    }
    if (f % 7 == 3)
    {
      hash = hashValue(hash, opus_multistream_decode_float(decoder, packet, length / 2, outFloat, MOST_SAMPLES, 0));
      hash = hashValue(hash, opus_multistream_decode_float(decoder, packet, length, outFloat, frame / 2, 0));
    }
    if (f == frames / 2)
      hash = hashValue(hash, opus_multistream_decoder_ctl(decoder, OPUS_RESET_STATE));
    if (f % 6 == 5)
    {
      /* (a multiple of 2.5 ms: the frame's own, or 10 ms for a frame of 2.5 or 5 ms, whose FEC is none) */
      int lost = frame % (rate / 400) == 0 ? frame : rate / 100;
      got = opus_multistream_decode_float(decoder, f % 12 == 11 ? packet : NULL, f % 12 == 11 ? length : 0, outFloat,
        lost, f % 12 == 11);
      hash = hashValue(hash, got);
      if (got > 0)
        hash = hashFloats(hash, outFloat, (long)got * channels);
    }
    if (useFloat)
      got = opus_multistream_decode_float(decoder, packet, length, outFloat, MOST_SAMPLES, 0);
    else
      got = opus_multistream_decode(decoder, packet, length, outShort, MOST_SAMPLES, 0);
    hash = hashValue(hash, got);
    if (got > 0)
      hash = useFloat ? hashFloats(hash, outFloat, (long)got * channels) : hashShorts(hash, outShort, (long)got * channels);
    opus_multistream_decoder_ctl(decoder, OPUS_GET_FINAL_RANGE_REQUEST, &decodedRange);
    if (decodedRange != range)
      differ += 1;
    if (firstDecoder)
      hash = hashValue(hash, decoderRange(firstDecoder));
    if (two)
    {
      if (useFloat)
        got = opus_multistream_decode(two, packet, length, outShort, MOST_SAMPLES, 0);
      else
        got = opus_multistream_decode_float(two, packet, length, outFloat, MOST_SAMPLES, 0);
      hash = hashValue(hash, got);
      if (got > 0)
        hash = useFloat ? hashShorts(hash, outShort, (long)got * twoChannels) : hashFloats(hash, outFloat, (long)got * twoChannels);
    }
  }
  /* (a lost packet, concealed) */
  hash = hashValue(hash, opus_multistream_decode_float(decoder, NULL, 0, outFloat, frame - frame % (rate / 400), 0));
  hash = hashFloats(hash, outFloat, (long)(frame - frame % (rate / 400)) * channels);
  hash = multistreamValues(encoder, decoder, hash);
  hash = hashValue(hash, differ);
  hash = hashValue(hash, changes);
  opus_multistream_decoder_destroy(decoder);
  if (two)
    opus_multistream_decoder_destroy(two);
  freeSound(&sound);
  free(outFloat);
  free(outShort);
  free(packet);
  return hash;
}

static void multistream(void)
{
  /* family, channels */
  static const int surrounds[][2] = {{0, 1}, {0, 2}, {1, 1}, {1, 2}, {1, 3}, {1, 4}, {1, 5}, {1, 6}, {1, 7}, {1, 8},
    {2, 4}, {2, 6}, {2, 9}, {255, 3}, {255, 5}, {0, 3}, {1, 9}, {2, 5}, {3, 4}};
  static const unsigned char ownMapping[4] = {0, 1, 2, 3};
  static const unsigned char badMapping[4] = {0, 1, 5, 2};
  int s;
  int error = 0;
  OpusMSEncoder* encoder;
  for (s = 0; s < (int)(sizeof(surrounds) / sizeof(surrounds[0])); ++s)
  {
    int family = surrounds[s][0];
    int channels = surrounds[s][1];
    opus_int32 rate = rates[below(5)];
    int duration = 1 + (int)below(5);
    int frame = (int)(rate * durations[duration] / 10000);
    int streams = -1;
    int coupled = -1;
    unsigned char mapping[255];
    int c;
    opus_int32 perChannel;
    unsigned long long hash = FNV_START;
    opus_int32 size = opus_multistream_surround_encoder_get_size(channels, family);
    memset(mapping, 0xEE, sizeof(mapping));
    if (s % 2)
      encoder = opus_multistream_surround_encoder_create(rate, channels, family, &streams, &coupled, mapping,
        OPUS_APPLICATION_AUDIO, &error);
    else
    {
      encoder = size > 0 ? (OpusMSEncoder*)malloc((size_t)size) : NULL;
      error = encoder ? opus_multistream_surround_encoder_init(encoder, rate, channels, family, &streams, &coupled, mapping,
        OPUS_APPLICATION_AUDIO) : OPUS_BAD_ARG;
      if (error != OPUS_OK)
      {
        free(encoder);
        encoder = NULL;
      }
    }
    printf("surround %d: family %d, %d channels, %d Hz, %d.%d ms, %s, size %d: error %d", s, family, channels, (int)rate,
      durations[duration] / 10, durations[duration] % 10, s % 2 ? "created" : "initialized", (int)size, error);
    if (!encoder)
    {
      printf("\n");
      continue;
    }
    printf(", %d streams, %d coupled, mapping", streams, coupled);
    for (c = 0; c < channels; ++c)
      printf(" %d", mapping[c]);
    /* (a low bitrate for every 4th, its streams SILK or hybrid, which the surround encoder's energy mask reaches) */
    perChannel = s % 4 == 2 ? 6000 + (opus_int32)below(6000) : 24000 + (opus_int32)below(40000);
    hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, OPUS_SET_BITRATE_REQUEST, perChannel * channels));
    hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, OPUS_SET_COMPLEXITY_REQUEST, (opus_int32)below(11)));
    hash = hashValue(hash, opus_multistream_encoder_ctl(encoder, OPUS_SET_VBR_REQUEST, (opus_int32)below(2)));
    hash = multistreamRun(encoder, rate, channels, streams, coupled, mapping, frame, 12 + (int)below(20), s % 3 == 0, hash);
    printf(": %016llx\n", hash);
    if (s % 2)
      opus_multistream_encoder_destroy(encoder);
    else
      free(encoder);
  }
  /* (an encoder with a mapping of its own: 4 channels in 3 streams, 1 of them coupled; and one that names a
     stream it has not) */
  encoder = opus_multistream_encoder_create(24000, 4, 3, 1, ownMapping, OPUS_APPLICATION_VOIP, &error);
  printf("multistream: error %d", error);
  if (encoder)
  {
    unsigned long long hash = multistreamRun(encoder, 24000, 4, 3, 1, ownMapping, 480, 20, 1, FNV_START);
    printf(": %016llx", hash);
    opus_multistream_encoder_destroy(encoder);
  }
  encoder = opus_multistream_encoder_create(24000, 4, 3, 1, badMapping, OPUS_APPLICATION_VOIP, &error);
  printf(", a bad mapping: error %d\n", error);
  if (encoder)
    opus_multistream_encoder_destroy(encoder);
}

/* ---- Projection ---- */

static void projection(void)
{
  static const int channelCounts[] = {4, 6, 9, 11, 16, 18, 5, 1};
  int s;
  for (s = 0; s < (int)(sizeof(channelCounts) / sizeof(channelCounts[0])); ++s)
  {
    int channels = channelCounts[s];
    int streams = -1;
    int coupled = -1;
    int error = 0;
    OpusProjectionEncoder* encoder = opus_projection_ambisonics_encoder_create(48000, channels, 3, &streams, &coupled,
      OPUS_APPLICATION_AUDIO, &error);
    OpusProjectionDecoder* decoder;
    opus_int32 size = 0;
    opus_int32 gain = 0;
    unsigned char* matrix;
    unsigned char* packet;
    float* outFloat;
    opus_int16* outShort;
    Sound sound;
    unsigned long long hash = FNV_START;
    int frame = 960;
    int frames = 12;
    int f;
    printf("projection %d: %d channels: error %d", s, channels, error);
    if (!encoder)
    {
      printf("\n");
      continue;
    }
    printf(", %d streams, %d coupled, size %d", streams, coupled,
      (int)opus_projection_ambisonics_encoder_get_size(channels, 3));
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_PROJECTION_GET_DEMIXING_MATRIX_SIZE_REQUEST, &size));
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_PROJECTION_GET_DEMIXING_MATRIX_GAIN_REQUEST, &gain));
    matrix = (unsigned char*)malloc((size_t)size);
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_PROJECTION_GET_DEMIXING_MATRIX_REQUEST, matrix, size));
    hash = hashBytes(hash, matrix, size);
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_SET_BITRATE_REQUEST, (opus_int32)(32000 * streams)));
    printf(", matrix %d bytes, gain %d", (int)size, (int)gain);
    decoder = opus_projection_decoder_create(48000, channels, streams, coupled, matrix, size, &error);
    hash = hashValue(hash, error);
    hash = hashValue(hash, opus_projection_decoder_get_size(channels, streams, coupled));
    /* (the ctls the projection encoder and decoder hand to their multistream ones) */
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_SET_COMPLEXITY_REQUEST, (opus_int32)below(11)));
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_GET_BITRATE_REQUEST, &gain));
    hash = hashValue(hash, gain);
    hash = hashValue(hash, opus_projection_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD_REQUEST, &gain));
    hash = hashValue(hash, gain);
    if (decoder)
    {
      hash = hashValue(hash, opus_projection_decoder_ctl(decoder, OPUS_SET_GAIN_REQUEST, (opus_int32)below(1025) - 512));
      hash = hashValue(hash, opus_projection_decoder_ctl(decoder, OPUS_GET_SAMPLE_RATE_REQUEST, &gain));
      hash = hashValue(hash, gain);
    }
    outFloat = (float*)malloc(sizeof(float) * (size_t)(MOST_SAMPLES * channels));
    outShort = (opus_int16*)malloc(sizeof(opus_int16) * (size_t)(MOST_SAMPLES * channels));
    packet = (unsigned char*)malloc((size_t)(MOST_BYTES * streams));
    makeSound(&sound, channels, 48000, (long)frames * frame);
    for (f = 0; f < frames; ++f)
    {
      long at = (long)f * frame * channels;
      int length;
      int got;
      if (f % 2)
        length = opus_projection_encode_float(encoder, sound.pcmFloat + at, frame, packet, MOST_BYTES * streams);
      else
        length = opus_projection_encode(encoder, sound.pcm + at, frame, packet, MOST_BYTES * streams);
      hash = hashValue(hash, length);
      if (length <= 0 || !decoder)
        continue;
      hash = hashBytes(hash, packet, length);
      if (f % 3)
      {
        got = opus_projection_decode_float(decoder, packet, length, outFloat, MOST_SAMPLES, 0);
        hash = hashValue(hash, got);
        if (got > 0)
          hash = hashFloats(hash, outFloat, (long)got * channels);
      }
      else
      {
        got = opus_projection_decode(decoder, packet, length, outShort, MOST_SAMPLES, 0);
        hash = hashValue(hash, got);
        if (got > 0)
          hash = hashShorts(hash, outShort, (long)got * channels);
      }
    }
    printf(": %016llx\n", hash);
    opus_projection_encoder_destroy(encoder);
    if (decoder)
      opus_projection_decoder_destroy(decoder);
    freeSound(&sound);
    free(matrix);
    free(outFloat);
    free(outShort);
    free(packet);
  }
}

/* ---- Damaged packets ---- */

static void damage(void)
{
  static const opus_int32 decoderRates[3] = {48000, 16000, 8000};
  static const int decoderChannels[3] = {2, 1, 2};
  OpusDecoder* decoders[3];
  unsigned char buffer[1700];
  unsigned long long hashes[5];
  int counts[5];
  int i;
  int error = 0;
  for (i = 0; i < 3; ++i)
    decoders[i] = opus_decoder_create(decoderRates[i], decoderChannels[i], &error);
  for (i = 0; i < 5; ++i)
  {
    hashes[i] = FNV_START;
    counts[i] = 0;
  }
  for (i = 0; i < poolCount * 4 + 300; ++i)
  {
    int kind = i < poolCount * 4 ? i % 4 : 4;
    int length;
    int d = (int)below(3);
    unsigned long long hash = hashes[kind];
    if (kind < 4)
    {
      length = poolLength[i / 4];
      memcpy(buffer, pool[i / 4], (size_t)length);
    }
    else
    {
      int b;
      length = (int)below(1500);
      for (b = 0; b < length; ++b)
        buffer[b] = (unsigned char)nextRandom();
    }
    if (kind == 0)
    {
      int flips = 1 + (int)below(8);
      int b;
      for (b = 0; b < flips; ++b)
      {
        unsigned int at = below((unsigned int)length);
        buffer[at] ^= (unsigned char)(1u << below(8));
      }
    }
    else if (kind == 1)
      length = (int)below((unsigned int)length);
    else if (kind == 2)
      buffer[0] = (unsigned char)nextRandom();
    else if (kind == 3)
    {
      int extra = 1 + (int)below(150);
      int b;
      for (b = 0; b < extra; ++b)
        buffer[length + b] = (unsigned char)nextRandom();
      length += extra;
    }
    hash = describePacket(hash, buffer, length, decoderRates[d]);
    hash = decodeOne(decoders[d], buffer, length, MOST_SAMPLES * decoderRates[d] / 48000, 0, (int)below(2),
      decoderChannels[d], hash);
    if (below(5) == 0)
      hash = decodeOne(decoders[d], buffer, length, MOST_SAMPLES * decoderRates[d] / 48000, 1, 1, decoderChannels[d], hash);
    hashes[kind] = hash;
    counts[kind] += 1;
  }
  printf("damaged: %d with bits flipped %016llx, %d cut short %016llx, %d with another toc %016llx, %d longer %016llx, "
    "%d random %016llx\n", counts[0], hashes[0], counts[1], hashes[1], counts[2], hashes[2], counts[3], hashes[3],
    counts[4], hashes[4]);
  /* (what the decoder refuses: a negative length, no room, a frame size not a multiple of 2.5 ms for a lost
     packet, FEC with no packet) */
  if (poolCount > 0)
  {
    OpusDecoder* decoder = decoders[0];
    int results[6];
    results[0] = opus_decode_float(decoder, pool[0], -1, floatOut, 960, 0);
    results[1] = opus_decode_float(decoder, pool[0], poolLength[0], floatOut, 0, 0);
    results[2] = opus_decode_float(decoder, pool[0], poolLength[0], floatOut, 60, 0);
    results[3] = opus_decode_float(decoder, NULL, 0, floatOut, 500, 0);
    results[4] = opus_decode(decoder, NULL, 0, shortOut, 960, 1);
    results[5] = opus_decoder_get_nb_samples(decoder, pool[0], 0);
    printf("decoder refuses: a negative length %d, no room %d, too little %d, a lost frame of 500 samples %d; fec with no "
      "packet %d, no samples in no bytes %d\n", results[0], results[1], results[2], results[3], results[4], results[5]);
  }
  for (i = 0; i < 3; ++i)
    opus_decoder_destroy(decoders[i]);
}

/* ---- The rest ---- */

static void miscellany(void)
{
  int code;
  int channels;
  int error = 0;
  OpusEncoder* encoder;
  OpusDecoder* decoder;
  float clip[3 * 480];
  float memory[3];
  int results[10];
  int i;
  unsigned long long hash = FNV_START;
  printf("version: %s\n", opus_get_version_string());
  for (code = 1; code >= -8; --code)
    printf("error %d: %s\n", code, opus_strerror(code));
  for (channels = 0; channels <= 3; ++channels)
    printf("%d channels: encoder %d, decoder %d bytes\n", channels, opus_encoder_get_size(channels),
      opus_decoder_get_size(channels));
  printf("repacketizer %d bytes, multistream encoder %d %d %d, surround %d %d %d %d, multistream decoder %d %d, projection %d "
    "%d %d\n", opus_repacketizer_get_size(), (int)opus_multistream_encoder_get_size(1, 0),
    (int)opus_multistream_encoder_get_size(3, 2), (int)opus_multistream_encoder_get_size(0, 1),
    (int)opus_multistream_surround_encoder_get_size(2, 0), (int)opus_multistream_surround_encoder_get_size(6, 1),
    (int)opus_multistream_surround_encoder_get_size(9, 2), (int)opus_multistream_surround_encoder_get_size(7, 255),
    (int)opus_multistream_decoder_get_size(1, 1), (int)opus_multistream_decoder_get_size(4, 2),
    (int)opus_projection_ambisonics_encoder_get_size(9, 3), (int)opus_projection_ambisonics_encoder_get_size(16, 2),
    (int)opus_projection_decoder_get_size(6, 3, 3));

  /* (what the API refuses) */
  encoder = opus_encoder_create(44100, 2, OPUS_APPLICATION_AUDIO, &error);
  printf("refused: encoder at 44100 Hz %d %d", error, encoder != NULL);
  encoder = opus_encoder_create(48000, 3, OPUS_APPLICATION_AUDIO, &error);
  printf(", 3 channels %d %d", error, encoder != NULL);
  encoder = opus_encoder_create(48000, 2, 1234, &error);
  printf(", application 1234 %d %d", error, encoder != NULL);
  decoder = opus_decoder_create(22050, 1, &error);
  printf(", decoder at 22050 Hz %d %d", error, decoder != NULL);
  decoder = opus_decoder_create(48000, 0, &error);
  printf(", 0 channels %d %d", error, decoder != NULL);
  encoder = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &error);
  results[0] = opus_encoder_ctl(encoder, 4999, (opus_int32)0);
  results[1] = opus_encoder_ctl(encoder, 12345, (opus_int32)0);
  results[2] = setEncoder(encoder, OPUS_SET_BITRATE_REQUEST, -5);
  results[3] = setEncoder(encoder, OPUS_SET_COMPLEXITY_REQUEST, 11);
  results[4] = setEncoder(encoder, OPUS_SET_BANDWIDTH_REQUEST, 7);
  results[5] = setEncoder(encoder, OPUS_SET_LSB_DEPTH_REQUEST, 25);
  results[6] = setEncoder(encoder, OPUS_SET_PACKET_LOSS_PERC_REQUEST, 101);
  results[7] = setEncoder(encoder, OPUS_SET_EXPERT_FRAME_DURATION_REQUEST, 5010);
  results[8] = opus_encode_float(encoder, floatOut, 7, (unsigned char*)shortOut, 1000);
  results[9] = opus_encode_float(encoder, floatOut, 960, (unsigned char*)shortOut, 1);
  printf(", unknown ctls %d %d, bitrate -5 %d, complexity 11 %d, bandwidth 7 %d, depth 25 %d, loss 101 %d, "
    "duration 5010 %d, a frame of 7 samples %d, 1 byte of room %d", results[0], results[1], results[2], results[3],
    results[4], results[5], results[6], results[7], results[8], results[9]);
  hash = encoderValues(encoder, hash);
  opus_encoder_destroy(encoder);
  decoder = opus_decoder_create(48000, 2, &error);
  results[0] = opus_decoder_ctl(decoder, 4999, (opus_int32)0);
  results[1] = setDecoder(decoder, OPUS_SET_GAIN_REQUEST, 40000);
  printf(", the decoder's unknown ctl %d, gain 40000 %d: %016llx\n", results[0], results[1], hash);
  opus_decoder_destroy(decoder);

  /* (soft clipping, its memory carried from one call to the next) */
  memory[0] = memory[1] = memory[2] = 0;
  hash = FNV_START;
  for (code = 0; code < 3; ++code)
  {
    for (i = 0; i < 3 * 480; ++i)
      clip[i] = (float)sine(nextRandom(), 32767) / 10000.0f;
    opus_pcm_soft_clip(clip, 480, 3, memory);
    hash = hashFloats(hash, clip, 3 * 480);
    hash = hashFloats(hash, memory, 3);
  }
  opus_pcm_soft_clip(clip, 0, 3, memory);
  opus_pcm_soft_clip(clip, 480, 0, memory);
  printf("soft clip: %016llx\n", hashFloats(hash, memory, 3));
}

int main(void)
{
  miscellany();
  encoders();
  switches();
  repacketize();
  multistream();
  projection();
  damage();
  return 0;
}
