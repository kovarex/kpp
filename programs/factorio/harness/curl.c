/* curl's differential harness (docs/path-to-factorio.md, "Converting the C libraries"): built once with the C
   library and once converted with it (the C build with zlib's C build; the converted one with the converted zlib,
   the scoped library it uses), it must print the same bytes. curl is the game's HTTP client (Http's CurlHandle,
   CurlManager and HttpSharedState: the mod portal, the server list, uploads, downloads). The harness serves
   itself, on 127.0.0.1, from threads of its own: an HTTP server, an HTTP proxy that asks for a password and
   tunnels CONNECT, and, where curl's TLS is OpenSSL's (Linux and FreeBSD), two HTTPS servers, one asking for a
   client certificate, with certificates of the harness's own CA. It runs:
   - curl's API that needs no server: its version, curl_easy_escape and curl_easy_unescape of every byte, curl's
     printf (curl_msnprintf, curl_maprintf) in each conversion, flag, width and precision, curl_getdate on dates
     of each form, the URL API (each part set and got, relative references, the flags), every error's text, and
     the cookie engine fed and dumped (CURLOPT_COOKIELIST, the jar written by FLUSH, read back by RELOAD; cookies of
     several domains, which curl lists in its hash's order, and a cookie file still to read at a FLUSH with no jar);
   - requests as the game makes them (CurlHandle::reset's options, HttpSharedState's: a write function, a
     progress function, CURLOPT_ACCEPT_ENCODING "", redirects followed, its timeouts), over the easy interface
     and over a multi handle as CurlManager drives it (curl_multi_perform, curl_multi_wait or curl_multi_poll,
     curl_multi_info_read, handles reset and used again): bodies by length and chunked, gzip and deflate (zlib's
     inflate), a large one, redirects of each status, POST (CURLOPT_COPYPOSTFIELDS with a JSON header, as the
     game posts), PUT of a file (CURLOPT_UPLOAD, CURLOPT_READDATA, rewound for a second request when the server
     asks for a password), chunked uploads, MIME posts (the game's curl_mime_* calls and every kind of part) and
     formadd's, basic and digest authentication, cookies across requests and hosts (CURLOPT_RESOLVE), connection
     reuse (where curl's config lets it learn a connection's addresses: Windows'; the game's Linux curl_config.h
     has neither HAVE_GETPEERNAME nor HAVE_GETSOCKNAME, and there curl keeps no connection for another request),
     HEAD, ranges, custom methods and headers, HTTP/1.0, the proxy with its password (CURLAUTH_ANY, as
     CurlHandle::setProxy sets it), a share handle, a name the resolver thread looks up, file:// URLs,
     curl_easy_send and curl_easy_recv, curl's log (CURLOPT_DEBUGFUNCTION), and the failures a server can give
     (refused, empty, cut short, bad chunks, bad compression, HTTP/0.9, a bad status line, a header too long, a
     404 with CURLOPT_FAILONERROR, callbacks that stop the transfer, too slow);
   - HTTPS (OpenSSL): the certificate checked against the harness's CA by name, wildcard and IP address, failing
     by name and by an unknown CA, and not checked; CURLOPT_CERTINFO's dump; TLS 1.2 and 1.3, cipher lists,
     session resumption, a pinned public key, a client certificate (its key plain, encrypted with a password and
     with a wrong one, and from memory twice: curl finds its session by the bytes), and the proxy's tunnel;
   - at the end, after curl_global_cleanup, curl_global_init_mem's memory functions, which curl takes once its last
     init is cleaned up.
   The server answers what it received (the request line, the headers and the body; a MIME boundary, which curl
   draws at random, written with X for its random characters), and each transfer prints its result, the error
   buffer, the response's headers and body and what curl_easy_getinfo says of it; the ports, which the system
   chooses, are written PORT, TLSPORT, CERTPORT and PROXYPORT, the temporary directory TEMP. Nothing printed
   depends on timing or on the environment (an empty CURLOPT_PROXY stands for the game's null one, which would take
   a proxy from the environment). Two transfers have a handle of its own each, as curl 7.71.1 leaves something of
   theirs to the handle's next one: a chunked upload with trailers (on the handle that sent it, the next chunked
   upload's first chunk size is written before its buffer: its trailers state is never reset), and a tunnel the
   proxy refuses after its password (the Proxy-Authorization header curl made for the CONNECT is freed once a
   tunnel is made, and the handle's next request may send it, to whichever server).

     curl [LISTFILE] > output.txt (harness.cmd curl builds and compares both; it reads no input files) */
#include <curl/curl.h>
#include <curl/mprintf.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET Socket;
#define NO_SOCKET INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#define HARNESS_TLS 1
typedef int Socket;
#define NO_SOCKET (-1)
#endif

/* ---- the platform: sockets, threads, sleeping, files ---- */

static void closeSocket(Socket s)
{
#ifdef _WIN32
  closesocket(s);
#else
  close(s);
#endif
}

static void sleepMilliseconds(int milliseconds)
{
#ifdef _WIN32
  Sleep(milliseconds);
#else
  struct timespec t;
  t.tv_sec = milliseconds / 1000;
  t.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
  nanosleep(&t, NULL);
#endif
}

#ifdef _WIN32
static CRITICAL_SECTION lock;
static void initLock(void) { InitializeCriticalSection(&lock); }
static void enterLock(void) { EnterCriticalSection(&lock); }
static void leaveLock(void) { LeaveCriticalSection(&lock); }
#else
static pthread_mutex_t lock;
static void initLock(void) { pthread_mutex_init(&lock, NULL); }
static void enterLock(void) { pthread_mutex_lock(&lock); }
static void leaveLock(void) { pthread_mutex_unlock(&lock); }
#endif

struct ThreadStart
{
  void (*function)(void*);
  void* argument;
};

#ifdef _WIN32
static DWORD WINAPI threadMain(LPVOID argument)
#else
static void* threadMain(void* argument)
#endif
{
  struct ThreadStart* start = (struct ThreadStart*)argument;
  start->function(start->argument);
  free(start);
#ifdef _WIN32
  return 0;
#else
  return NULL;
#endif
}

static void startThread(void (*function)(void*), void* argument)
{
  struct ThreadStart* start = (struct ThreadStart*)malloc(sizeof(struct ThreadStart));
  start->function = function;
  start->argument = argument;
#ifdef _WIN32
  CloseHandle(CreateThread(NULL, 0, threadMain, start, 0, NULL));
#else
  {
    pthread_t thread;
    pthread_create(&thread, NULL, threadMain, start);
    pthread_detach(thread);
  }
#endif
}

/* ---- buffers, hashes, escapes ---- */

struct Buffer
{
  char* data;
  size_t size;
  size_t capacity;
};

static void bufferAppend(struct Buffer* b, const void* data, size_t size)
{
  if (b->size + size + 1 > b->capacity)
  {
    size_t capacity = b->capacity ? b->capacity : 256;
    while (b->size + size + 1 > capacity)
      capacity *= 2;
    b->data = (char*)realloc(b->data, capacity);
    b->capacity = capacity;
  }
  if (size)
    memcpy(b->data + b->size, data, size);
  b->size += size;
  b->data[b->size] = 0;
}

static void bufferText(struct Buffer* b, const char* text) { bufferAppend(b, text, strlen(text)); }

static void bufferNumber(struct Buffer* b, long long n)
{
  char text[32];
  snprintf(text, sizeof(text), "%lld", n);
  bufferText(b, text);
}

static void bufferClear(struct Buffer* b)
{
  b->size = 0;
  if (b->data)
    b->data[0] = 0;
}

static void bufferFree(struct Buffer* b)
{
  free(b->data);
  b->data = NULL;
  b->size = 0;
  b->capacity = 0;
}

static void bufferConsume(struct Buffer* b, size_t size)
{
  memmove(b->data, b->data + size, b->size - size);
  b->size -= size;
  b->data[b->size] = 0;
}

static unsigned long long hashBytes(unsigned long long hash, const void* bytes, size_t length)
{
  const unsigned char* b = (const unsigned char*)bytes;
  size_t i;
  for (i = 0; i < length; i++)
  {
    hash ^= b[i];
    hash *= 0x100000001B3ull;
  }
  return hash;
}

#define FNV 0xCBF29CE484222325ull

/* MD5 (RFC 1321), for the server's check of a digest response. */
struct Md5
{
  unsigned int state[4];
  unsigned long long length;
  unsigned char block[64];
};

static unsigned int md5Rotate(unsigned int x, int n) { return (x << n) | (x >> (32 - n)); }

static void md5Block(struct Md5* m, const unsigned char* p)
{
  static const unsigned int k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
    0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
    0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
    0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
    0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                            14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                            4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  unsigned int w[16];
  unsigned int a = m->state[0], b = m->state[1], c = m->state[2], d = m->state[3];
  int i;
  for (i = 0; i < 16; i++)
    w[i] = (unsigned int)p[i * 4] | ((unsigned int)p[i * 4 + 1] << 8) | ((unsigned int)p[i * 4 + 2] << 16) | ((unsigned int)p[i * 4 + 3] << 24);
  for (i = 0; i < 64; i++)
  {
    unsigned int f, g, t;
    if (i < 16)
    {
      f = (b & c) | (~b & d);
      g = (unsigned int)i;
    }
    else if (i < 32)
    {
      f = (d & b) | (~d & c);
      g = (unsigned int)(5 * i + 1) % 16;
    }
    else if (i < 48)
    {
      f = b ^ c ^ d;
      g = (unsigned int)(3 * i + 5) % 16;
    }
    else
    {
      f = c ^ (b | ~d);
      g = (unsigned int)(7 * i) % 16;
    }
    t = d;
    d = c;
    c = b;
    b = b + md5Rotate(a + f + k[i] + w[g], r[i]);
    a = t;
  }
  m->state[0] += a;
  m->state[1] += b;
  m->state[2] += c;
  m->state[3] += d;
}

/* The MD5 of text, as 32 lower-case hex digits into out (33 bytes). */
static void md5Hex(const char* text, char* out)
{
  struct Md5 m;
  size_t length = strlen(text), i;
  unsigned char tail[128];
  size_t tailLength;
  unsigned long long bits = (unsigned long long)length * 8;
  m.state[0] = 0x67452301;
  m.state[1] = 0xefcdab89;
  m.state[2] = 0x98badcfe;
  m.state[3] = 0x10325476;
  for (i = 0; i + 64 <= length; i += 64)
    md5Block(&m, (const unsigned char*)text + i);
  tailLength = length - i;
  memcpy(tail, text + i, tailLength);
  tail[tailLength++] = 0x80;
  while (tailLength % 64 != 56)
    tail[tailLength++] = 0;
  for (i = 0; i < 8; i++)
    tail[tailLength++] = (unsigned char)(bits >> (8 * i));
  for (i = 0; i < tailLength; i += 64)
    md5Block(&m, tail + i);
  for (i = 0; i < 16; i++)
    snprintf(out + i * 2, 3, "%02x", (unsigned int)((m.state[i / 4] >> (8 * (i % 4))) & 0xff));
}

/* ---- what the ports and the temporary directory are written as ---- */

struct Redaction
{
  char from[512];
  const char* to;
  int number;
};

static struct Redaction redactions[8];
static int redactionCount = 0;

static void addRedaction(const char* from, const char* to, int number)
{
  snprintf(redactions[redactionCount].from, sizeof(redactions[redactionCount].from), "%s", from);
  redactions[redactionCount].to = to;
  redactions[redactionCount].number = number;
  redactionCount++;
}

static int isDigit(char c) { return c >= '0' && c <= '9'; }

/* text with each redaction's string written as its name (a port only as a whole number), into out. */
static void redact(const char* text, size_t length, struct Buffer* out)
{
  size_t i = 0;
  bufferClear(out);
  bufferAppend(out, "", 0);
  while (i < length)
  {
    int r, done = 0;
    for (r = 0; r < redactionCount && !done; r++)
    {
      size_t n = strlen(redactions[r].from);
      if (n && i + n <= length && memcmp(text + i, redactions[r].from, n) == 0 &&
          (!redactions[r].number || ((i == 0 || !isDigit(text[i - 1])) && (i + n == length || !isDigit(text[i + n])))))
      {
        bufferText(out, redactions[r].to);
        i += n;
        done = 1;
      }
    }
    if (!done)
    {
      bufferAppend(out, text + i, 1);
      i++;
    }
  }
}

/* Lines of text, redacted and escaped (a byte outside printable ASCII as \xNN, \r as \r), each after prefix. */
static void printLines(const char* prefix, const char* text, size_t length)
{
  struct Buffer redacted = {NULL, 0, 0}, line = {NULL, 0, 0};
  size_t i;
  redact(text, length, &redacted);
  for (i = 0; i < redacted.size; i++)
  {
    unsigned char c = (unsigned char)redacted.data[i];
    if (c == '\n')
    {
      printf("%s%s\n", prefix, line.data ? line.data : "");
      bufferClear(&line);
      continue;
    }
    if (c == '\r')
      bufferText(&line, "\\r");
    else if (c == '\\')
      bufferText(&line, "\\\\");
    else if (c < 32 || c > 126)
    {
      char escaped[8];
      snprintf(escaped, sizeof(escaped), "\\x%02x", (unsigned int)c);
      bufferText(&line, escaped);
    }
    else
      bufferAppend(&line, &redacted.data[i], 1);
  }
  if (line.size)
    printf("%s%s (no newline at the end)\n", prefix, line.data);
  bufferFree(&redacted);
  bufferFree(&line);
}

static void printRedacted(const char* label, const char* text)
{
  struct Buffer redacted = {NULL, 0, 0};
  if (!text)
  {
    printf("%s(null)\n", label);
    return;
  }
  redact(text, strlen(text), &redacted);
  printf("%s%s\n", label, redacted.data);
  bufferFree(&redacted);
}

/* ---- the data the servers send ---- */

/* (the text compressed, by Python's gzip at level 9 with mtime 0, zlib.compress and a raw deflate) */
static const unsigned char gzipBody[253] = {
  0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xb5, 0xd3, 0xcb, 0x09, 0xc2, 0x50,
  0x10, 0x46, 0xe1, 0xbd, 0x55, 0x4c, 0x01, 0x22, 0xce, 0xcb, 0x57, 0x37, 0x21, 0xb9, 0x6a, 0xf0,
  0x12, 0x25, 0x46, 0x05, 0xab, 0x57, 0x02, 0x76, 0xe0, 0xd9, 0xce, 0xfc, 0x9c, 0xdd, 0x57, 0xfb,
  0xa1, 0xc8, 0x7a, 0x7d, 0x90, 0xe9, 0x5c, 0xa4, 0xbd, 0x0e, 0xcf, 0x32, 0x4e, 0xa5, 0x93, 0xf6,
  0x31, 0x56, 0xe9, 0x87, 0x63, 0x6d, 0xa6, 0x72, 0x97, 0xd7, 0xb9, 0x99, 0xe6, 0xc1, 0xbd, 0x8c,
  0xdf, 0x81, 0x74, 0x65, 0x7e, 0x74, 0x4b, 0x39, 0xbd, 0xfb, 0x9b, 0x34, 0x43, 0xf7, 0x3b, 0x49,
  0x53, 0xfb, 0x4b, 0x59, 0x2d, 0xea, 0x9c, 0x55, 0x26, 0x6b, 0x4c, 0xd6, 0x99, 0x6c, 0x30, 0xd9,
  0x64, 0xb2, 0x1b, 0x26, 0xbb, 0x65, 0xb2, 0x3b, 0x26, 0xbb, 0x47, 0xb2, 0xca, 0x28, 0x53, 0x46,
  0x99, 0x32, 0xca, 0x94, 0x51, 0xa6, 0x8c, 0x32, 0x65, 0x94, 0x29, 0xa3, 0x4c, 0x19, 0x65, 0xca,
  0x28, 0x53, 0x46, 0x99, 0x31, 0xca, 0x8c, 0x51, 0x66, 0x8c, 0x32, 0x63, 0x94, 0x19, 0xa3, 0xcc,
  0x18, 0x65, 0xc6, 0x28, 0x33, 0x46, 0x99, 0x31, 0xca, 0x8c, 0x51, 0xe6, 0x8c, 0x32, 0x67, 0x94,
  0x39, 0xa3, 0xcc, 0x19, 0x65, 0xce, 0x28, 0x73, 0x46, 0x99, 0x33, 0xca, 0x9c, 0x51, 0xe6, 0x8c,
  0x32, 0x67, 0x94, 0x05, 0xa3, 0x2c, 0x18, 0x65, 0xc1, 0x28, 0x0b, 0x46, 0x59, 0x30, 0xca, 0x82,
  0x51, 0x16, 0x8c, 0xb2, 0x60, 0x94, 0x05, 0xa3, 0x2c, 0x18, 0x65, 0xc9, 0x28, 0x4b, 0x46, 0x59,
  0x32, 0xca, 0x92, 0x51, 0x96, 0x8c, 0xb2, 0x64, 0x94, 0x25, 0xa3, 0x2c, 0x19, 0x65, 0xc9, 0x28,
  0xcb, 0xbf, 0x2b, 0xfb, 0x00, 0x53, 0x0d, 0xcb, 0x37, 0x64, 0x14, 0x00, 0x00
};
static const unsigned char zlibBody[241] = {
  0x78, 0xda, 0xb5, 0xd3, 0xcb, 0x09, 0xc2, 0x50, 0x10, 0x46, 0xe1, 0xbd, 0x55, 0x4c, 0x01, 0x22,
  0xce, 0xcb, 0x57, 0x37, 0x21, 0xb9, 0x6a, 0xf0, 0x12, 0x25, 0x46, 0x05, 0xab, 0x57, 0x02, 0x76,
  0xe0, 0xd9, 0xce, 0xfc, 0x9c, 0xdd, 0x57, 0xfb, 0xa1, 0xc8, 0x7a, 0x7d, 0x90, 0xe9, 0x5c, 0xa4,
  0xbd, 0x0e, 0xcf, 0x32, 0x4e, 0xa5, 0x93, 0xf6, 0x31, 0x56, 0xe9, 0x87, 0x63, 0x6d, 0xa6, 0x72,
  0x97, 0xd7, 0xb9, 0x99, 0xe6, 0xc1, 0xbd, 0x8c, 0xdf, 0x81, 0x74, 0x65, 0x7e, 0x74, 0x4b, 0x39,
  0xbd, 0xfb, 0x9b, 0x34, 0x43, 0xf7, 0x3b, 0x49, 0x53, 0xfb, 0x4b, 0x59, 0x2d, 0xea, 0x9c, 0x55,
  0x26, 0x6b, 0x4c, 0xd6, 0x99, 0x6c, 0x30, 0xd9, 0x64, 0xb2, 0x1b, 0x26, 0xbb, 0x65, 0xb2, 0x3b,
  0x26, 0xbb, 0x47, 0xb2, 0xca, 0x28, 0x53, 0x46, 0x99, 0x32, 0xca, 0x94, 0x51, 0xa6, 0x8c, 0x32,
  0x65, 0x94, 0x29, 0xa3, 0x4c, 0x19, 0x65, 0xca, 0x28, 0x53, 0x46, 0x99, 0x31, 0xca, 0x8c, 0x51,
  0x66, 0x8c, 0x32, 0x63, 0x94, 0x19, 0xa3, 0xcc, 0x18, 0x65, 0xc6, 0x28, 0x33, 0x46, 0x99, 0x31,
  0xca, 0x8c, 0x51, 0xe6, 0x8c, 0x32, 0x67, 0x94, 0x39, 0xa3, 0xcc, 0x19, 0x65, 0xce, 0x28, 0x73,
  0x46, 0x99, 0x33, 0xca, 0x9c, 0x51, 0xe6, 0x8c, 0x32, 0x67, 0x94, 0x05, 0xa3, 0x2c, 0x18, 0x65,
  0xc1, 0x28, 0x0b, 0x46, 0x59, 0x30, 0xca, 0x82, 0x51, 0x16, 0x8c, 0xb2, 0x60, 0x94, 0x05, 0xa3,
  0x2c, 0x18, 0x65, 0xc9, 0x28, 0x4b, 0x46, 0x59, 0x32, 0xca, 0x92, 0x51, 0x96, 0x8c, 0xb2, 0x64,
  0x94, 0x25, 0xa3, 0x2c, 0x19, 0x65, 0xc9, 0x28, 0xcb, 0xbf, 0x2b, 0xfb, 0x00, 0xd1, 0x1c, 0x40,
  0xe6
};
static const unsigned char rawDeflateBody[235] = {
  0xb5, 0xd3, 0xcb, 0x09, 0xc2, 0x50, 0x10, 0x46, 0xe1, 0xbd, 0x55, 0x4c, 0x01, 0x22, 0xce, 0xcb,
  0x57, 0x37, 0x21, 0xb9, 0x6a, 0xf0, 0x12, 0x25, 0x46, 0x05, 0xab, 0x57, 0x02, 0x76, 0xe0, 0xd9,
  0xce, 0xfc, 0x9c, 0xdd, 0x57, 0xfb, 0xa1, 0xc8, 0x7a, 0x7d, 0x90, 0xe9, 0x5c, 0xa4, 0xbd, 0x0e,
  0xcf, 0x32, 0x4e, 0xa5, 0x93, 0xf6, 0x31, 0x56, 0xe9, 0x87, 0x63, 0x6d, 0xa6, 0x72, 0x97, 0xd7,
  0xb9, 0x99, 0xe6, 0xc1, 0xbd, 0x8c, 0xdf, 0x81, 0x74, 0x65, 0x7e, 0x74, 0x4b, 0x39, 0xbd, 0xfb,
  0x9b, 0x34, 0x43, 0xf7, 0x3b, 0x49, 0x53, 0xfb, 0x4b, 0x59, 0x2d, 0xea, 0x9c, 0x55, 0x26, 0x6b,
  0x4c, 0xd6, 0x99, 0x6c, 0x30, 0xd9, 0x64, 0xb2, 0x1b, 0x26, 0xbb, 0x65, 0xb2, 0x3b, 0x26, 0xbb,
  0x47, 0xb2, 0xca, 0x28, 0x53, 0x46, 0x99, 0x32, 0xca, 0x94, 0x51, 0xa6, 0x8c, 0x32, 0x65, 0x94,
  0x29, 0xa3, 0x4c, 0x19, 0x65, 0xca, 0x28, 0x53, 0x46, 0x99, 0x31, 0xca, 0x8c, 0x51, 0x66, 0x8c,
  0x32, 0x63, 0x94, 0x19, 0xa3, 0xcc, 0x18, 0x65, 0xc6, 0x28, 0x33, 0x46, 0x99, 0x31, 0xca, 0x8c,
  0x51, 0xe6, 0x8c, 0x32, 0x67, 0x94, 0x39, 0xa3, 0xcc, 0x19, 0x65, 0xce, 0x28, 0x73, 0x46, 0x99,
  0x33, 0xca, 0x9c, 0x51, 0xe6, 0x8c, 0x32, 0x67, 0x94, 0x05, 0xa3, 0x2c, 0x18, 0x65, 0xc1, 0x28,
  0x0b, 0x46, 0x59, 0x30, 0xca, 0x82, 0x51, 0x16, 0x8c, 0xb2, 0x60, 0x94, 0x05, 0xa3, 0x2c, 0x18,
  0x65, 0xc9, 0x28, 0x4b, 0x46, 0x59, 0x32, 0xca, 0x92, 0x51, 0x96, 0x8c, 0xb2, 0x64, 0x94, 0x25,
  0xa3, 0x2c, 0x19, 0x65, 0xc9, 0x28, 0xcb, 0xbf, 0x2b, 0xfb, 0x00
};
/* 5220 bytes of text */
static const char caPem[] =
  "-----BEGIN CERTIFICATE-----\n"
  "MIIDDzCCAfegAwIBAgIDS1BQMA0GCSqGSIb3DQEBCwUAMCcxDDAKBgNVBAoMA2tw\n"
  "cDEXMBUGA1UEAwwOa3BwIGhhcm5lc3MgQ0EwIBcNMjYxMjAxMDAwMzI2WhgPMjEy\n"
  "NjExMDcwMDAzMjZaMCcxDDAKBgNVBAoMA2twcDEXMBUGA1UEAwwOa3BwIGhhcm5l\n"
  "c3MgQ0EwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQCv7AwjDvWH8Abf\n"
  "An0byRr12XP+fgud7y2phr4FH4CtJ1+WrTRkkr+RwBrxUpVL6zBfvlxn98iBqTQm\n"
  "mXepXbZCtQGMzzA2aUrv2PZ+PhaMCAw8b6OWAc7pCFNU6FCcPwQT+kSB2CKKuMUq\n"
  "CUCC6Rt8Sv/CveA88sASjLXRVcPNCUSWr/G4PmAkN5upQuRToM52QTWsuUiRvwvi\n"
  "9fnGAg5HUXtpqH/Y0vE+AUQuWKlAfUZNIeYxeShh/+2x8j21JNHmZ5mV2vkl6lgc\n"
  "swtEGUqLJwLMBbRufzg24mfuNCdG5XRp3kWPQgw0XlMr9tRSwUh/tbsbtcTgOBK4\n"
  "s92WEu8lAgMBAAGjQjBAMA8GA1UdEwEB/wQFMAMBAf8wDgYDVR0PAQH/BAQDAgEG\n"
  "MB0GA1UdDgQWBBT8vwkfANxwtsmGHqQ72j22NSoPWjANBgkqhkiG9w0BAQsFAAOC\n"
  "AQEAQIBd8dm8poVGGupPe4rIjzEyPNrH90wjEKBhkGlTXuFRhmWIm/2xCgHI0Bym\n"
  "4qKnpalcwQZIXJrZZl0anODBmHq6npr24JhC3G/+4hBE4CsfpzS4F6OifDarkCYt\n"
  "UTi5HzuSsm/LA39rvBF20brw4Pk2O1wO7xeMh5Sq2hOI1yN3ktkfc4ms0T1MYcjN\n"
  "lkQP1gxJamNSXWfQdaoLsYnBImCfuHp7KjL7YQHLjd5cqY38UUiwaVlOSwpYwnfN\n"
  "G5VG9oCrJ3+Lly9HDZIenvl58SWd7JQizmw1fXaJmqPMKGrsI90wilozprd6MxgI\n"
  "lTQbix61XsjPIoAhXnRi4boi7w==\n"
  "-----END CERTIFICATE-----\n";
static const char otherCaPem[] =
  "-----BEGIN CERTIFICATE-----\n"
  "MIIDGzCCAgOgAwIBAgIDS1BRMA0GCSqGSIb3DQEBCwUAMC0xDDAKBgNVBAoMA2tw\n"
  "cDEdMBsGA1UEAwwUa3BwIGhhcm5lc3Mgb3RoZXIgQ0EwIBcNMjYxMjAxMDAwMzI2\n"
  "WhgPMjEyNjExMDcwMDAzMjZaMC0xDDAKBgNVBAoMA2twcDEdMBsGA1UEAwwUa3Bw\n"
  "IGhhcm5lc3Mgb3RoZXIgQ0EwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIB\n"
  "AQDKMFy8GUX7147ctnAasohXmOmsVwOshXewzmRIDrmkqCr++XmHIxeInD9NxMie\n"
  "fO3Y3v4VD0D3qNznWkdfut1fmzE3xLbSuJoV0xU2vKUcqUix+JIy+T1zO+yCMOID\n"
  "YIvA3UVLY2QyKCk5Bu0or2Gg2EYT4Tu8urUxd6Ghzbfgn45w+c+iKbYIWJco4q4r\n"
  "CfFwKZBY3n5MH0i4hSiF/Yw519trRo9KsFNvxoL3CmS4M+JfiSL455swKKCxcdZ4\n"
  "abV7ps99YcPPLlZX25FTfa4+CphvDZaj5chne6BOeM3oECBMntV4rXezA48dFEi4\n"
  "zSLX/xdYo4ykVpzTGPsudCwRAgMBAAGjQjBAMA8GA1UdEwEB/wQFMAMBAf8wDgYD\n"
  "VR0PAQH/BAQDAgEGMB0GA1UdDgQWBBQ9TxYC+7qvQysb2Sytm0nb5BUMSzANBgkq\n"
  "hkiG9w0BAQsFAAOCAQEANdwnls9/V0EPBUpsFmYhTZFoOjpthXS5/fixbnuywkcr\n"
  "2zLaaCDpMkndw/ci8R0Y+NjjbOaswZgZ6HY6tGlP9yMmVtbPaScf52BMmnn/Ghb8\n"
  "xSvYGB6NEhYCsimsjZbdpHGC3GYkqn3ZdRPei99gbs6N+wUyAJQtBw20m4DrjNe8\n"
  "gW5vaJEGfj9c0mf+d/z8l6VbT7fkfPHqbCxnt2aYsrLfXAkpUGvIoPhV9jJnIB6E\n"
  "J6TjZQsk59E6arIR0kI80KR2xTktlr89DhKUfZjbASmz78n88QMT6615mw3SPmzP\n"
  "k+em0ylSrwtKKJudbtaSWYz6atGZxjwUZ7vRJlHh8Q==\n"
  "-----END CERTIFICATE-----\n";
static const char serverPem[] =
  "-----BEGIN CERTIFICATE-----\n"
  "MIIDdzCCAl+gAwIBAgIDS1BSMA0GCSqGSIb3DQEBCwUAMCcxDDAKBgNVBAoMA2tw\n"
  "cDEXMBUGA1UEAwwOa3BwIGhhcm5lc3MgQ0EwIBcNMjYxMjAxMDAwMzI2WhgPMjEy\n"
  "NjExMDcwMDAzMjZaMCIxDDAKBgNVBAoMA2twcDESMBAGA1UEAwwJbG9jYWxob3N0\n"
  "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAmzyPXB8D2A1AsEG+W4e9\n"
  "iRr7EDoGVEuXjeWcUu7lq/8Hvtz72HOuo9XK4wBFXcYnwBHsI15eBiOW4hocNbSD\n"
  "SO0XD+CgiuzkAXdPhvUOKjO7rkvhqKlfszvOo9B3HJtQjTJGFRpKhFXW3dfyQqQw\n"
  "yqX9H9obtaR8k/N1CI8F56iz5CjmcYJ+6Dmu4yPx4GKaYXHBA1nIoI5VOGVQTrHd\n"
  "nDvfiFeZBD9NSciASliDWofYWPhaIzklcYHf75E2tZY2yka1j0gD6FKxa0NuOFRt\n"
  "tMlpRadwiERT88nAG7bFjnl/dXg/aCauKhGC0p0/OPdQzOBDHiFXHYylaC5cOyuP\n"
  "7wIDAQABo4GuMIGrMAkGA1UdEwQCMAAwDgYDVR0PAQH/BAQDAgWgMBMGA1UdJQQM\n"
  "MAoGCCsGAQUFBwMBMDkGA1UdEQQyMDCCCWxvY2FsaG9zdIIQd3d3LmV4YW1wbGUu\n"
  "dGVzdIILKi53aWxkLnRlc3SHBH8AAAEwHQYDVR0OBBYEFHIvT6gD1IB+9JpSb41q\n"
  "QCZeIPbPMB8GA1UdIwQYMBaAFPy/CR8A3HC2yYYepDvaPbY1Kg9aMA0GCSqGSIb3\n"
  "DQEBCwUAA4IBAQAa3Ffy1WLAh6x7OxtSCRQ4r0nUjMCXhgiXAGJid8LB2O+5cqZG\n"
  "dj8apZhUfCIM24c/U3AHcOEfLIeSPspclKebDbjh16/XEwdr3V+rJOpOy4gDmRy/\n"
  "mJu/AqZB6t0+yZALMwz35DCJ5S9hTEgROorfAos9OzfkRVEKr3+KoryqgIkzzjIG\n"
  "deIJiH8AOpXkO8O4Ej8chP37DkazixKMMMXiT4eWgV0Hz1CnFQy0a3DjSpH4So5X\n"
  "/mpHdTyFBo9NDf7z0znFk6K6JLBst1TDpBToCHEfG0b6aILyn/DObW7VGOILkWQP\n"
  "0pzmfFMhRnJHy9E4nlTXscOXjoHFPYQ8F+qx\n"
  "-----END CERTIFICATE-----\n";
static const char serverKeyPem[] =
  "-----BEGIN PRIVATE KEY-----\n"
  "MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQCbPI9cHwPYDUCw\n"
  "Qb5bh72JGvsQOgZUS5eN5ZxS7uWr/we+3PvYc66j1crjAEVdxifAEewjXl4GI5bi\n"
  "Ghw1tINI7RcP4KCK7OQBd0+G9Q4qM7uuS+GoqV+zO86j0Hccm1CNMkYVGkqEVdbd\n"
  "1/JCpDDKpf0f2hu1pHyT83UIjwXnqLPkKOZxgn7oOa7jI/HgYpphccEDWcigjlU4\n"
  "ZVBOsd2cO9+IV5kEP01JyIBKWINah9hY+FojOSVxgd/vkTa1ljbKRrWPSAPoUrFr\n"
  "Q244VG20yWlFp3CIRFPzycAbtsWOeX91eD9oJq4qEYLSnT8491DM4EMeIVcdjKVo\n"
  "Llw7K4/vAgMBAAECggEAJcX/sE/PtKPM6NamhkkqYpFRJCqqXZqjPyDu//Mnqcl9\n"
  "zgChu5KynSUpoEDxoBbWl1MFHboZsO66CTyHPr407+rZIMDs78Ei3gR1Moawsq4x\n"
  "7gCC4XKNWeSkrJHOWgSk/iaMjRf/p+HnTcX9KiAfyz/Grxh4g6OJuMqV4MZEjpDK\n"
  "ZPzsyRpWo4xEg/cwlygwTiJpUQ7iQYhZDDqi44EFnHsk3UNyIIhHAkyHYA8tlgEV\n"
  "MNPbmWgmtVx8FCdBo2ja+vAspU4pkA6RAi2On//QiR5XLy+A2wOvQ3AuLbIrEN5w\n"
  "Njggtor2llPXr9e5ZTfx9lVa1yH+57lH2onFUBVaYQKBgQDK7eE13rHEW+RntQtr\n"
  "ZdNDdOBsopl8Ng9zkz3iuvgVLbOu288bNV800DEF6JHzTDd/SOCbl7EMLqjNQLc5\n"
  "4x9C0bEHbedWrVLo4TuSQ55AzH4sUjr04fS0gXJPSXxk3akWePGrrYwFZEJ74h2U\n"
  "CsKAib9x8FWiG5+cHaxFRgDpXwKBgQDD1aekqV45vUPDVOKPyLXX/IdzHLsLSBV/\n"
  "wnjhRSF8DwkbjreqWyQ7jtZlS2/RKifHRPSAMLTu781AMxeaX5SIYs5axkuFTX2G\n"
  "3qdqNdD1p0fQW9awrlhRtxcW9R9AbFbWjgrS//FolmF2xVty6j9r+Tr3BkJnVKk3\n"
  "6ZGuAR2TcQKBgAx1vrZIDjI4UjXr79+QSQCDVKRW94Wg7CH0kIAzargiLj42UOki\n"
  "xc3AWsI6HXwK2f1+xAvJrJ1K4CJ6LsXnJCw+I9iI7wNrcQPLkJTSgg0IgVbHVcdj\n"
  "eFr897/Wi0TGN3OhyXT5GvfZyBtDLv3AC2FJE/AzCY8CkzJKwCEgwz2RAoGAfX/b\n"
  "anO71cbLuU8Zzkky99J2vzdnSsiMNo7bRoo19jnwfT+NxleYNa7JCKs6YlHgohw3\n"
  "kDsmiIUXBRB5DM458tlXIuc3GJtbWWYw5ajNW9Ay/n0MbbedE+kAnA7EU1XapK7s\n"
  "kuHAxGSy2xmJDHC/6iMTPaE+RtgDhbhiSp+eY5ECgYAgHFuSkiPL4TVCz75ICVt/\n"
  "wHggKCIgyd2TEcCEO37ntfcwm4Q/sdnowfxjIfou/fdeIJmLeQxAa3x3aQLS9Pbf\n"
  "JQPEYu5lja2qprLk4Ip/B2XDk1mTwFYOYYhX9ENMDQLUc2E4mdk0f0Mnla0OYCyG\n"
  "aAqhOK/wKw7RmZZoTHXQrQ==\n"
  "-----END PRIVATE KEY-----\n";
static const char clientPem[] =
  "-----BEGIN CERTIFICATE-----\n"
  "MIICeDCCAWCgAwIBAgIDS1BTMA0GCSqGSIb3DQEBCwUAMCcxDDAKBgNVBAoMA2tw\n"
  "cDEXMBUGA1UEAwwOa3BwIGhhcm5lc3MgQ0EwIBcNMjYxMjAxMDAwMzI2WhgPMjEy\n"
  "NjExMDcwMDAzMjZaMCsxDDAKBgNVBAoMA2twcDEbMBkGA1UEAwwSa3BwIGhhcm5l\n"
  "c3MgY2xpZW50MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEgkBwVPtccP0sElSn\n"
  "aXtDjcbZh5sAVu16QUyonDQcXRLLHUmwv4/rYK4RkrZjTtQXjEkRT058P+VC/uzj\n"
  "PcbCVqNyMHAwCQYDVR0TBAIwADAOBgNVHQ8BAf8EBAMCB4AwEwYDVR0lBAwwCgYI\n"
  "KwYBBQUHAwIwHQYDVR0OBBYEFMDc9vFFdN3EQW0FBnoakFUOH9XoMB8GA1UdIwQY\n"
  "MBaAFPy/CR8A3HC2yYYepDvaPbY1Kg9aMA0GCSqGSIb3DQEBCwUAA4IBAQBSR5OW\n"
  "PTOpwzRumH2QntB/KTYAwXD6WZcPzAlTicLu+g7c5fa8RMrEnCjICgKBTjLyB9Ml\n"
  "i5fX6XVWRL21NZT7mr/Ijvs5UCBjQXUVjrS9Cl4Ck49QgPfV+yxtGKd3Cn7sMkCY\n"
  "T+4ZqxuC9Oc1x2dDvdR99eDO41awrpIWD3dFr2O8MWIKcBsC+4noi7qhBZ+ZQfnR\n"
  "F3Fowf2XasueZX8pYZQ2bZk/HtMKVtPaP1JPV2UgUoM4yr6LiU8/8Y3VQkQV2XwO\n"
  "Tr/Sal4Cts9FTv4t627dkBsnywCbRRIOFMiDXaOEyVFurqN6YMmyfapaBoMzDXZV\n"
  "L5DOmOmdDNFPgDFg\n"
  "-----END CERTIFICATE-----\n";
static const char clientKeyPem[] =
  "-----BEGIN PRIVATE KEY-----\n"
  "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgpr7yelznEl9Ck5xl\n"
  "1NHJXMTUDGiYTuoz+MIkDbp25FihRANCAASCQHBU+1xw/SwSVKdpe0ONxtmHmwBW\n"
  "7XpBTKicNBxdEssdSbC/j+tgrhGStmNO1BeMSRFPTnw/5UL+7OM9xsJW\n"
  "-----END PRIVATE KEY-----\n";
static const char clientEncryptedKeyPem[] =
  "-----BEGIN ENCRYPTED PRIVATE KEY-----\n"
  "MIHsMFcGCSqGSIb3DQEFDTBKMCkGCSqGSIb3DQEFDDAcBAgtbMsqYnP9jwICCAAw\n"
  "DAYIKoZIhvcNAgkFADAdBglghkgBZQMEASoEENT6Q3Zt91eGtiFwYLDKeTAEgZAF\n"
  "7pwg/tS7h0IkCwT1cz5xrOYjsY3gUGe9XoVwiHpJ61Cb2pNlZI8t573oVPh4OSQj\n"
  "8HLNMb+kWJ8N0srUseyg4johgBXI5sd3LQ6uixXPK0wKYl7fGpaFbSvFzFwRuHQW\n"
  "vetO6khAbuN9LSu6EUh596K3Xod6hEkFJIPfcVSJimOPv8/kwcg8fi0TAlwCK+Y=\n"
  "-----END ENCRYPTED PRIVATE KEY-----\n";

/* The text the compressed bodies hold. */
static void compressedText(struct Buffer* out)
{
  int i;
  for (i = 0; i < 60; i++)
  {
    char line[128];
    snprintf(line, sizeof(line), "line %02d: the converted curl inflates what the server deflated, gzip and deflate alike.\n", i);
    bufferText(out, line);
  }
}

/* The large body: bytes of a linear congruential sequence. */
#define LARGE_SIZE (1024 * 1024 + 4321)

static void largeBody(struct Buffer* out)
{
  unsigned int x = 12345;
  size_t i;
  for (i = 0; i < LARGE_SIZE; i++)
  {
    char c;
    x = x * 1103515245u + 12345u;
    c = (char)(x >> 16);
    bufferAppend(out, &c, 1);
  }
}

/* ---- the servers ---- */

enum ServerKind
{
  PlainServer,
  TlsServer,
  CertificateServer,
  ProxyServer,
  ServerKinds
};

struct Server
{
  int kind;
  Socket listener;
  int port;
#ifdef HARNESS_TLS
  SSL_CTX* tls;
#endif
};

static struct Server servers[ServerKinds];

struct Connection
{
  struct Server* server;
  Socket socket;
#ifdef HARNESS_TLS
  SSL* tls;
#endif
  struct Buffer pending; /* what came after the request read last */
};

#define MAX_HEADERS 64

struct Request
{
  char method[32];
  char target[4096];
  char version[32];
  int headerCount;
  char names[MAX_HEADERS][64];
  char values[MAX_HEADERS][1024];
  struct Buffer head;     /* the header lines as they came, each ending in \n */
  struct Buffer body;     /* the body, its chunks joined */
  struct Buffer trailers; /* a chunked body's trailer lines */
  int chunked;
};

static int lowerCase(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static int equalsIgnoringCase(const char* a, const char* b)
{
  while (*a && *b && lowerCase((unsigned char)*a) == lowerCase((unsigned char)*b))
  {
    a++;
    b++;
  }
  return *a == 0 && *b == 0;
}

static int startsWith(const char* text, const char* prefix) { return strncmp(text, prefix, strlen(prefix)) == 0; }

static const char* header(const struct Request* r, const char* name)
{
  int i;
  for (i = 0; i < r->headerCount; i++)
    if (equalsIgnoringCase(r->names[i], name))
      return r->values[i];
  return NULL;
}

static long connectionReceive(struct Connection* c, char* to, size_t size)
{
#ifdef HARNESS_TLS
  if (c->tls)
    return (long)SSL_read(c->tls, to, (int)size);
#endif
  return (long)recv(c->socket, to, (int)size, 0);
}

static long connectionSend(struct Connection* c, const char* from, size_t size)
{
#ifdef HARNESS_TLS
  if (c->tls)
    return (long)SSL_write(c->tls, from, (int)size);
#endif
  return (long)send(c->socket, from, (int)size, 0);
}

static int connectionWrite(struct Connection* c, const void* data, size_t size)
{
  const char* p = (const char*)data;
  while (size)
  {
    long n = connectionSend(c, p, size);
    if (n <= 0)
      return 0;
    p += n;
    size -= (size_t)n;
  }
  return 1;
}

static int connectionWriteText(struct Connection* c, const char* text) { return connectionWrite(c, text, strlen(text)); }

/* More of what the client sends, after what is pending: 0 when the connection ended. */
static int fill(struct Connection* c)
{
  char chunk[16384];
  long n = connectionReceive(c, chunk, sizeof(chunk));
  if (n <= 0)
    return 0;
  bufferAppend(&c->pending, chunk, (size_t)n);
  return 1;
}

/* The next line (without its CRLF) into line: 0 when the connection ends first. */
static int readLine(struct Connection* c, struct Buffer* line)
{
  for (;;)
  {
    if (c->pending.size)
    {
      char* end = (char*)memchr(c->pending.data, '\n', c->pending.size);
      if (end)
      {
        size_t n = (size_t)(end - c->pending.data);
        bufferClear(line);
        bufferAppend(line, c->pending.data, n && end[-1] == '\r' ? n - 1 : n);
        bufferConsume(&c->pending, n + 1);
        return 1;
      }
    }
    if (c->pending.size > 300000 || !fill(c))
      return 0;
  }
}

static int readExact(struct Connection* c, size_t size, struct Buffer* out)
{
  if (!size)
    return 1;
  while (c->pending.size < size)
    if (!fill(c))
      return 0;
  bufferAppend(out, c->pending.data, size);
  bufferConsume(&c->pending, size);
  return 1;
}

/* A word of text at *p (up to a space), into out; *p after it and its spaces. */
static void nextWord(const char** p, char* out, size_t size)
{
  size_t n = 0;
  while (**p && **p != ' ')
  {
    if (n + 1 < size)
      out[n++] = **p;
    (*p)++;
  }
  out[n] = 0;
  while (**p == ' ')
    (*p)++;
}

static void copyText(char* to, size_t size, const char* from, size_t length)
{
  if (length >= size)
    length = size - 1;
  memcpy(to, from, length);
  to[length] = 0;
}

/* The next request on the connection: 0 when the connection ends first. */
static int readRequest(struct Connection* c, struct Request* r)
{
  struct Buffer line = {NULL, 0, 0};
  const char* p;
  const char* encoding;
  const char* length;
  const char* expect;
  int ok = 0;
  r->headerCount = 0;
  r->chunked = 0;
  bufferClear(&r->head);
  bufferClear(&r->body);
  bufferClear(&r->trailers);
  if (!readLine(c, &line) || !line.size)
    goto done;
  p = line.data;
  nextWord(&p, r->method, sizeof(r->method));
  nextWord(&p, r->target, sizeof(r->target));
  nextWord(&p, r->version, sizeof(r->version));
  for (;;)
  {
    char* colon;
    if (!readLine(c, &line))
      goto done;
    if (!line.size)
      break;
    bufferAppend(&r->head, line.data, line.size);
    bufferText(&r->head, "\n");
    colon = strchr(line.data, ':');
    if (colon && r->headerCount < MAX_HEADERS)
    {
      const char* value = colon + 1;
      while (*value == ' ' || *value == '\t')
        value++;
      copyText(r->names[r->headerCount], sizeof(r->names[0]), line.data, (size_t)(colon - line.data));
      copyText(r->values[r->headerCount], sizeof(r->values[0]), value, strlen(value));
      r->headerCount++;
    }
  }
  expect = header(r, "Expect");
  if (expect && equalsIgnoringCase(expect, "100-continue"))
    connectionWriteText(c, "HTTP/1.1 100 Continue\r\n\r\n");
  encoding = header(r, "Transfer-Encoding");
  length = header(r, "Content-Length");
  if (encoding && equalsIgnoringCase(encoding, "chunked"))
  {
    r->chunked = 1;
    for (;;)
    {
      unsigned long size;
      if (!readLine(c, &line))
        goto done;
      size = strtoul(line.data, NULL, 16);
      if (!size)
        break;
      if (!readExact(c, (size_t)size, &r->body) || !readLine(c, &line))
        goto done;
    }
    for (;;)
    {
      if (!readLine(c, &line))
        goto done;
      if (!line.size)
        break;
      bufferAppend(&r->trailers, line.data, line.size);
      bufferText(&r->trailers, "\n");
    }
  }
  else if (length && !readExact(c, (size_t)strtoul(length, NULL, 10), &r->body))
    goto done;
  ok = 1;
done:
  bufferFree(&line);
  return ok;
}

/* Whether the connection stays open after the response to r. */
static int keepAlive(const struct Request* r)
{
  const char* connection = header(r, "Connection");
  if (strcmp(r->version, "HTTP/1.0") == 0)
    return connection && equalsIgnoringCase(connection, "keep-alive");
  return !connection || !equalsIgnoringCase(connection, "close");
}

/* A response: its status, its header lines (each ending in \r\n), a Content-Length and the body (none to HEAD). */
static void sendResponse(struct Connection* c, const struct Request* r, int status, const char* reason, const char* headers,
                         const void* body, size_t length)
{
  struct Buffer out = {NULL, 0, 0};
  bufferText(&out, "HTTP/1.1 ");
  bufferNumber(&out, status);
  bufferText(&out, " ");
  bufferText(&out, reason);
  bufferText(&out, "\r\n");
  bufferText(&out, headers);
  if (!keepAlive(r))
    bufferText(&out, "Connection: close\r\n");
  bufferText(&out, "Content-Length: ");
  bufferNumber(&out, (long long)length);
  bufferText(&out, "\r\n\r\n");
  if (strcmp(r->method, "HEAD") != 0)
    bufferAppend(&out, body, length);
  connectionWrite(c, out.data, out.size);
  bufferFree(&out);
}

static void sendText(struct Connection* c, const struct Request* r, int status, const char* reason, const char* headers, const char* text)
{
  struct Buffer allHeaders = {NULL, 0, 0};
  bufferText(&allHeaders, "Content-Type: text/plain\r\n");
  bufferText(&allHeaders, headers);
  sendResponse(c, r, status, reason, allHeaders.data, text, strlen(text));
  bufferFree(&allHeaders);
}

/* A MIME boundary (24 dashes, then 16 characters curl draws at random) with X for the random ones. */
static void hideBoundaries(struct Buffer* b)
{
  size_t i;
  for (i = 0; i + 40 <= b->size; i++)
    if (memcmp(b->data + i, "------------------------", 24) == 0)
    {
      size_t k;
      int random = 1;
      for (k = 24; k < 40 && random; k++)
      {
        char c = b->data[i + k];
        random = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      }
      if (random)
      {
        memset(b->data + i + 24, 'X', 16);
        i += 39;
      }
    }
}

/* What the server received: the request line, the header lines, the body (and a chunked body's trailers). */
static void echoRequest(const struct Request* r, const char* note, struct Buffer* out)
{
  size_t at = 0;
  bufferText(out, r->method);
  bufferText(out, " ");
  bufferText(out, r->target);
  bufferText(out, " ");
  bufferText(out, r->version);
  bufferText(out, "\n");
  if (note)
    bufferText(out, note);
  /* (a digest authorization as checkDigest's fields: curl draws its cnonce at random, and the response with it) */
  while (at < r->head.size)
  {
    const char* line = r->head.data + at;
    const char* end = (const char*)memchr(line, '\n', r->head.size - at);
    size_t length = end ? (size_t)(end - line) + 1 : r->head.size - at;
    if (strncmp(line, "Authorization: Digest ", 22) == 0)
      bufferText(out, "Authorization: Digest (its fields above)\n");
    else
      bufferAppend(out, line, length);
    at += length;
  }
  bufferText(out, r->chunked ? "a chunked body of " : "a body of ");
  bufferNumber(out, (long long)r->body.size);
  bufferText(out, " bytes:\n");
  bufferAppend(out, r->body.data, r->body.size);
  bufferText(out, "\n(the body's end)\n");
  if (r->trailers.size)
  {
    bufferText(out, "trailers:\n");
    bufferAppend(out, r->trailers.data, r->trailers.size);
  }
  hideBoundaries(out);
}

/* A field of a Digest authorization, name="value" or name=value, into out: 0 when it has none. */
static int digestField(const char* authorization, const char* name, char* out, size_t size)
{
  size_t n = strlen(name);
  const char* p = authorization;
  while ((p = strstr(p, name)) != NULL)
  {
    if ((p == authorization || p[-1] == ' ' || p[-1] == ',') && p[n] == '=')
    {
      const char* value = p + n + 1;
      const char* end;
      if (*value == '"')
      {
        value++;
        end = strchr(value, '"');
      }
      else
      {
        end = value;
        while (*end && *end != ',' && *end != ' ')
          end++;
      }
      if (!end)
        return 0;
      copyText(out, size, value, (size_t)(end - value));
      return 1;
    }
    p += n;
  }
  return 0;
}

#define DIGEST_NONCE "harnessnonce0001"

/* A digest authorization checked as RFC 2617's MD5 with qop auth: the text of its fields, or null. */
static int checkDigest(const struct Request* r, struct Buffer* fields)
{
  const char* authorization = header(r, "Authorization");
  char username[64], realm[64], nonce[64], uri[512], qop[32], nc[32], cnonce[128], response[64], algorithm[32];
  char ha1[33], ha2[33], expected[33];
  struct Buffer text = {NULL, 0, 0};
  if (!authorization || !startsWith(authorization, "Digest "))
    return 0;
  if (!digestField(authorization, "username", username, sizeof(username)) || !digestField(authorization, "realm", realm, sizeof(realm)) ||
      !digestField(authorization, "nonce", nonce, sizeof(nonce)) || !digestField(authorization, "uri", uri, sizeof(uri)) ||
      !digestField(authorization, "qop", qop, sizeof(qop)) || !digestField(authorization, "nc", nc, sizeof(nc)) ||
      !digestField(authorization, "cnonce", cnonce, sizeof(cnonce)) || !digestField(authorization, "response", response, sizeof(response)))
    return 0;
  if (!digestField(authorization, "algorithm", algorithm, sizeof(algorithm)))
    snprintf(algorithm, sizeof(algorithm), "(none)");
  bufferText(&text, username);
  bufferText(&text, ":");
  bufferText(&text, realm);
  bufferText(&text, ":pass");
  md5Hex(text.data, ha1);
  bufferClear(&text);
  bufferText(&text, r->method);
  bufferText(&text, ":");
  bufferText(&text, uri);
  md5Hex(text.data, ha2);
  bufferClear(&text);
  bufferText(&text, ha1);
  bufferText(&text, ":");
  bufferText(&text, nonce);
  bufferText(&text, ":");
  bufferText(&text, nc);
  bufferText(&text, ":");
  bufferText(&text, cnonce);
  bufferText(&text, ":");
  bufferText(&text, qop);
  bufferText(&text, ":");
  bufferText(&text, ha2);
  md5Hex(text.data, expected);
  bufferFree(&text);
  bufferText(fields, "digest of username ");
  bufferText(fields, username);
  bufferText(fields, ", realm ");
  bufferText(fields, realm);
  bufferText(fields, ", nonce ");
  bufferText(fields, nonce);
  bufferText(fields, ", uri ");
  bufferText(fields, uri);
  bufferText(fields, ", qop ");
  bufferText(fields, qop);
  bufferText(fields, ", nc ");
  bufferText(fields, nc);
  bufferText(fields, ", algorithm ");
  bufferText(fields, algorithm);
  bufferText(fields, strcmp(expected, response) == 0 && strcmp(username, "user") == 0 && strcmp(nonce, DIGEST_NONCE) == 0
                       ? ": its response is right\n"
                       : ": its response is WRONG\n");
  return strcmp(expected, response) == 0 && strcmp(username, "user") == 0;
}

static void sendChunked(struct Connection* c, const struct Request* r, const char* headers, const char* const* chunks, int count,
                        const char* trailers)
{
  struct Buffer out = {NULL, 0, 0};
  int i;
  bufferText(&out, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n");
  bufferText(&out, headers);
  bufferText(&out, "\r\n");
  for (i = 0; i < count && strcmp(r->method, "HEAD") != 0; i++)
    bufferText(&out, chunks[i]);
  if (strcmp(r->method, "HEAD") != 0)
  {
    bufferText(&out, "0\r\n");
    bufferText(&out, trailers);
    bufferText(&out, "\r\n");
  }
  connectionWrite(c, out.data, out.size);
  bufferFree(&out);
}

/* Bytes as chunks of the sizes given, in turn, each with its size line. */
static void sendChunkedBytes(struct Connection* c, const char* headers, const void* data, size_t size, const size_t* sizes, int count)
{
  struct Buffer out = {NULL, 0, 0};
  size_t at = 0;
  int i = 0;
  bufferText(&out, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n");
  bufferText(&out, headers);
  bufferText(&out, "\r\n");
  while (at < size)
  {
    char line[32];
    size_t n = sizes[i++ % count];
    if (n > size - at)
      n = size - at;
    snprintf(line, sizeof(line), "%lx\r\n", (unsigned long)n);
    bufferText(&out, line);
    bufferAppend(&out, (const char*)data + at, n);
    bufferText(&out, "\r\n");
    at += n;
  }
  bufferText(&out, "0\r\n\r\n");
  connectionWrite(c, out.data, out.size);
  bufferFree(&out);
}

static Socket connectTo(int port)
{
  struct sockaddr_in address;
  Socket s = socket(AF_INET, SOCK_STREAM, 0);
  if (s == NO_SOCKET)
    return s;
  memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_port = htons((unsigned short)port);
  inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
  if (connect(s, (struct sockaddr*)&address, sizeof(address)) != 0)
  {
    closeSocket(s);
    return NO_SOCKET;
  }
  return s;
}

static int sendAll(Socket s, const char* data, size_t size)
{
  while (size)
  {
    long n = (long)send(s, data, (int)size, 0);
    if (n <= 0)
      return 0;
    data += n;
    size -= (size_t)n;
  }
  return 1;
}

/* The proxy's tunnel (CONNECT) to one of the harness's HTTPS servers: the bytes both ways until either side ends. */
static void tunnel(struct Connection* c, const struct Request* r)
{
#ifdef HARNESS_TLS
  const char* colon = strrchr(r->target, ':');
  int port = colon ? atoi(colon + 1) : 0;
  Socket upstream;
  if (port != servers[TlsServer].port && port != servers[CertificateServer].port)
  {
    sendText(c, r, 403, "Forbidden", "", "the proxy tunnels to the harness's HTTPS servers alone\n");
    return;
  }
  upstream = connectTo(port);
  if (upstream == NO_SOCKET)
  {
    sendText(c, r, 502, "Bad Gateway", "", "no connection\n");
    return;
  }
  connectionWriteText(c, "HTTP/1.1 200 Connection established\r\nX-Tunnel: harness\r\n\r\n");
  if (c->pending.size && !sendAll(upstream, c->pending.data, c->pending.size))
  {
    closeSocket(upstream);
    return;
  }
  for (;;)
  {
    struct pollfd fds[2];
    char chunk[16384];
    int i, ended = 0;
    fds[0].fd = c->socket;
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = upstream;
    fds[1].events = POLLIN;
    fds[1].revents = 0;
    if (poll(fds, 2, 20000) <= 0)
      break;
    for (i = 0; i < 2 && !ended; i++)
      if (fds[i].revents)
      {
        long n = (long)recv(fds[i].fd, chunk, sizeof(chunk), 0);
        if (n <= 0 || !sendAll(fds[1 - i].fd, chunk, (size_t)n))
          ended = 1;
      }
    if (ended)
      break;
  }
  closeSocket(upstream);
#else
  sendText(c, r, 501, "Not Implemented", "", "no tunnel here\n");
#endif
}

/* The response to a request; 0 when the connection is to end. */
static int respond(struct Connection* c, const struct Request* r)
{
  const char* path = r->target;
  const char* note = NULL;
  int keep = keepAlive(r);
  char location[256];
  if (c->server->kind == ProxyServer)
  {
    const char* authorization = header(r, "Proxy-Authorization");
    if (!authorization || strcmp(authorization, "Basic cHJveHl1c2VyOnByb3h5cGFzcw==") != 0)
    {
      sendText(c, r, 407, "Proxy Authentication Required", "Proxy-Authenticate: Basic realm=\"harness proxy\"\r\n",
               "the proxy wants a password\n");
      return keep;
    }
    if (strcmp(r->method, "CONNECT") == 0)
    {
      tunnel(c, r);
      return 0;
    }
    if (startsWith(path, "http://"))
    {
      const char* slash = strchr(path + 7, '/');
      path = slash ? slash : "/";
    }
    note = "(through the proxy)\n";
  }
  if (strcmp(path, "/text") == 0)
    sendText(c, r, 200, "OK", "Last-Modified: Sun, 06 Nov 1994 08:49:37 GMT\r\n", "hello from the harness\n");
  else if (startsWith(path, "/echo") || startsWith(path, "/put") || startsWith(path, "/cookies/echo"))
  {
    struct Buffer out = {NULL, 0, 0};
    echoRequest(r, note, &out);
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\nX-Echo: yes\r\n", out.data, out.size);
    bufferFree(&out);
  }
  else if (strcmp(path, "/chunked") == 0)
  {
    static const char* const chunks[] = {"7;name=value\r\nchunked\r\n", "1\r\n \r\n", "6\r\nbodies\r\n", "2\r\n!\n\r\n"};
    sendChunked(c, r, "Content-Type: text/plain\r\nTrailer: X-Trailer\r\n", chunks, 4, "X-Trailer: the end\r\n");
  }
  else if (strcmp(path, "/gzip") == 0)
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gzipBody, sizeof(gzipBody));
  else if (strcmp(path, "/deflate") == 0)
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\nContent-Encoding: deflate\r\n", zlibBody, sizeof(zlibBody));
  else if (strcmp(path, "/deflate-raw") == 0)
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\nContent-Encoding: deflate\r\n", rawDeflateBody, sizeof(rawDeflateBody));
  else if (strcmp(path, "/gzip-chunked") == 0)
  {
    static const size_t sizes[] = {10, 1, 100, 37};
    sendChunkedBytes(c, "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", gzipBody, sizeof(gzipBody), sizes, 4);
  }
  else if (strcmp(path, "/gzip-bad") == 0)
  {
    unsigned char bad[sizeof(gzipBody)];
    int i;
    memcpy(bad, gzipBody, sizeof(bad));
    for (i = 40; i < 60; i++)
      bad[i] ^= 0x5a;
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\nContent-Encoding: gzip\r\n", bad, sizeof(bad));
  }
  else if (strcmp(path, "/identity") == 0)
    sendText(c, r, 200, "OK", "Content-Encoding: identity\r\n", "nothing to inflate\n");
  else if (strcmp(path, "/large") == 0 || strcmp(path, "/large-chunked") == 0)
  {
    struct Buffer body = {NULL, 0, 0};
    largeBody(&body);
    if (strcmp(path, "/large") == 0)
      sendResponse(c, r, 200, "OK", "Content-Type: application/octet-stream\r\n", body.data, body.size);
    else
    {
      static const size_t sizes[] = {1, 7, 4096, 65536, 1000, 16384, 3};
      sendChunkedBytes(c, "Content-Type: application/octet-stream\r\n", body.data, body.size, sizes, 7);
    }
    bufferFree(&body);
  }
  else if (startsWith(path, "/redirect/"))
  {
    const char* kind = path + 10;
    int status = atoi(kind);
    if (strcmp(kind, "loop") == 0)
      snprintf(location, sizeof(location), "Location: /redirect/loop\r\n");
    else if (strcmp(kind, "absolute") == 0)
      snprintf(location, sizeof(location), "Location: http://www.example.test:%d/echo?from=absolute\r\n", servers[PlainServer].port);
    else if (startsWith(kind, "chain/"))
    {
      int left = atoi(kind + 6);
      if (left > 0)
        snprintf(location, sizeof(location), "Location: /redirect/chain/%d\r\n", left - 1);
      else
        snprintf(location, sizeof(location), "Location: ../../text\r\n");
    }
    else
      snprintf(location, sizeof(location), "Location: /echo?from=%d\r\n", status);
    sendText(c, r, status ? status : 302, status == 301 ? "Moved Permanently" : status == 303 ? "See Other" : status == 307 ? "Temporary Redirect"
                                              : status == 308 ? "Permanent Redirect" : "Found",
             location, "moved\n");
  }
  else if (startsWith(path, "/status/"))
  {
    int status = atoi(path + 8);
    if (status == 204)
    {
      connectionWriteText(c, "HTTP/1.1 204 No Content\r\n\r\n");
      return keep;
    }
    sendText(c, r, status, status == 404 ? "Not Found" : status == 500 ? "Internal Server Error" : status == 503 ? "Service Unavailable" : "Teapot",
             status == 503 ? "Retry-After: 120\r\n" : "", "a status of its own\n");
  }
  else if (strcmp(path, "/auth/basic") == 0)
  {
    const char* authorization = header(r, "Authorization");
    if (authorization && strcmp(authorization, "Basic dXNlcjpwYXNz") == 0)
      sendText(c, r, 200, "OK", "", "basic accepted\n");
    else
      sendText(c, r, 401, "Unauthorized", "WWW-Authenticate: Basic realm=\"harness\"\r\n", "who are you?\n");
  }
  else if (strcmp(path, "/auth/digest") == 0 || strcmp(path, "/auth/any") == 0 || strcmp(path, "/auth/put") == 0)
  {
    struct Buffer fields = {NULL, 0, 0};
    const char* authorization = header(r, "Authorization");
    if (checkDigest(r, &fields) || (strcmp(path, "/auth/digest") != 0 && authorization && strcmp(authorization, "Basic dXNlcjpwYXNz") == 0))
    {
      struct Buffer out = {NULL, 0, 0};
      bufferAppend(&out, fields.data, fields.size);
      if (!fields.size)
        bufferText(&out, "basic accepted\n");
      if (strcmp(path, "/auth/put") == 0)
        echoRequest(r, NULL, &out);
      sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\n", out.data, out.size);
      bufferFree(&out);
    }
    else
    {
      struct Buffer challenge = {NULL, 0, 0};
      if (strcmp(path, "/auth/digest") != 0)
        bufferText(&challenge, "WWW-Authenticate: Basic realm=\"harness\"\r\n");
      bufferText(&challenge, "WWW-Authenticate: Digest realm=\"harness\", nonce=\"" DIGEST_NONCE "\", opaque=\"harnessopaque\", qop=\"auth\", algorithm=MD5\r\n");
      bufferAppend(&fields, "", 0);
      bufferText(&fields, "who are you?\n");
      sendText(c, r, 401, "Unauthorized", challenge.data, fields.data);
      bufferFree(&challenge);
    }
    bufferFree(&fields);
  }
  else if (strcmp(path, "/cookies/set") == 0)
  {
    const char* host = header(r, "Host");
    struct Buffer cookies = {NULL, 0, 0};
    bufferText(&cookies, "Set-Cookie: plain=1; Path=/\r\n"
                         "Set-Cookie: scoped=2; Path=/cookies\r\n"
                         "Set-Cookie: expiring=3; Expires=Wed, 01 Jan 2120 00:00:00 GMT; Path=/\r\n"
                         "Set-Cookie: secure=4; Secure; Path=/\r\n"
                         "Set-Cookie: httponly=5; HttpOnly; Path=/\r\n"
                         "Set-Cookie: past=6; Expires=Thu, 01 Jan 1970 00:00:00 GMT; Path=/\r\n"
                         "Set-Cookie: quoted=\"a b\"; Path=/\r\n");
    if (host && startsWith(host, "www.example.test"))
      bufferText(&cookies, "Set-Cookie: domain=7; Domain=example.test; Path=/\r\n"
                           "Set-Cookie: dotted=8; Domain=.example.test; Path=/\r\n"
                           "Set-Cookie: foreign=9; Domain=other.test; Path=/\r\n"
                           "Set-Cookie: tld=10; Domain=test; Path=/\r\n"
                           "Set-Cookie: deeper=11; Domain=www.example.test; Path=/echo\r\n");
    sendText(c, r, 200, "OK", cookies.data, "cookies set\n");
    bufferFree(&cookies);
  }
  else if (strcmp(path, "/close") == 0)
  {
    sendText(c, r, 200, "OK", "Connection: close\r\n", "this connection ends here\n");
    return 0;
  }
  else if (strcmp(path, "/range") == 0)
  {
    static const char digits[] = "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789";
    const char* range = header(r, "Range");
    long first = 0, last = 99;
    if (range && startsWith(range, "bytes="))
    {
      char* end;
      first = strtol(range + 6, &end, 10);
      if (*end == '-' && end[1])
        last = strtol(end + 1, NULL, 10);
      if (last > 99)
        last = 99;
      snprintf(location, sizeof(location), "Content-Range: bytes %ld-%ld/100\r\n", first, last);
      sendResponse(c, r, 206, "Partial Content", location, digits + first, (size_t)(last - first + 1));
    }
    else
      sendResponse(c, r, 200, "OK", "Accept-Ranges: bytes\r\n", digits, 100);
  }
  else if (strcmp(path, "/empty") == 0)
    return 0;
  else if (strcmp(path, "/partial") == 0)
  {
    connectionWriteText(c, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nforty bytes of a hundred, then the end..");
    return 0;
  }
  else if (strcmp(path, "/chunked-bad") == 0)
  {
    connectionWriteText(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nfine.\r\nzz\r\nnot a size\r\n0\r\n\r\n");
    return 0;
  }
  else if (strcmp(path, "/http09") == 0)
  {
    connectionWriteText(c, "hello, HTTP/0.9\n");
    return 0;
  }
  else if (strcmp(path, "/weird-status") == 0)
  {
    connectionWriteText(c, "HTTP/1.1 2x0 Odd\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    return 0;
  }
  else if (strcmp(path, "/huge-header") == 0)
  {
    struct Buffer out = {NULL, 0, 0};
    int i;
    bufferText(&out, "HTTP/1.1 200 OK\r\nX-Huge: ");
    for (i = 0; i < 120000; i++)
      bufferText(&out, "a");
    bufferText(&out, "\r\nContent-Length: 0\r\n\r\n");
    connectionWrite(c, out.data, out.size);
    bufferFree(&out);
    return 0;
  }
  else if (strcmp(path, "/stall") == 0)
  {
    connectionWriteText(c, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nten bytes.");
    sleepMilliseconds(4000);
    return 0;
  }
  else if (strcmp(path, "/tls") == 0)
  {
    struct Buffer out = {NULL, 0, 0};
#ifdef HARNESS_TLS
    if (c->tls)
    {
      X509* peer = SSL_get_peer_certificate(c->tls);
      bufferText(&out, "version ");
      bufferText(&out, SSL_get_version(c->tls));
      bufferText(&out, "\ncipher ");
      bufferText(&out, SSL_get_cipher_name(c->tls));
      bufferText(&out, SSL_session_reused(c->tls) ? "\nthe session resumed\n" : "\na new session\n");
      if (peer)
      {
        char name[256];
        X509_NAME_oneline(X509_get_subject_name(peer), name, sizeof(name));
        bufferText(&out, "client certificate ");
        bufferText(&out, name);
        bufferText(&out, "\n");
        X509_free(peer);
      }
      else
        bufferText(&out, "no client certificate\n");
    }
    else
#endif
      bufferText(&out, "not over TLS\n");
    sendResponse(c, r, 200, "OK", "Content-Type: text/plain\r\n", out.data, out.size);
    bufferFree(&out);
  }
  else
    sendText(c, r, 404, "Not Found", "", "no such page\n");
  return keep;
}

#ifdef HARNESS_TLS
/* After a handshake the server refused: the connection ends from the client's side, what the client sent read
   first, so that a reset does not overtake the alert the client is to read (and the error it reports). */
static void drain(Socket s)
{
  char chunk[4096];
  struct pollfd fd;
  shutdown(s, SHUT_WR);
  fd.fd = s;
  fd.events = POLLIN;
  fd.revents = 0;
  while (poll(&fd, 1, 20000) > 0 && recv(s, chunk, sizeof(chunk), 0) > 0)
    fd.revents = 0;
}
#endif

/* The connections the servers serve: the harness ends once its own have ended (curl's handles closed), so that
   no server thread is still in OpenSSL when the process exits. */
static int openConnections = 0;

static void changeOpenConnections(int by)
{
  enterLock();
  openConnections += by;
  leaveLock();
}

static int countOpenConnections(void)
{
  int count;
  enterLock();
  count = openConnections;
  leaveLock();
  return count;
}

static void serveConnection(void* argument)
{
  struct Connection* c = (struct Connection*)argument;
  struct Request* r = (struct Request*)calloc(1, sizeof(struct Request));
  int open = 1;
#ifdef HARNESS_TLS
  if (c->server->tls)
  {
    c->tls = SSL_new(c->server->tls);
    SSL_set_fd(c->tls, (int)c->socket);
    if (SSL_accept(c->tls) != 1)
    {
      ERR_clear_error();
      SSL_free(c->tls);
      c->tls = NULL;
      drain(c->socket);
      open = 0;
    }
  }
#endif
  while (open)
    open = readRequest(c, r) && respond(c, r);
#ifdef HARNESS_TLS
  if (c->tls)
  {
    SSL_shutdown(c->tls);
    SSL_free(c->tls);
    ERR_clear_error();
  }
#endif
  closeSocket(c->socket);
  bufferFree(&r->head);
  bufferFree(&r->body);
  bufferFree(&r->trailers);
  bufferFree(&c->pending);
  free(r);
  free(c);
  changeOpenConnections(-1);
}

static void acceptConnections(void* argument)
{
  struct Server* server = (struct Server*)argument;
  for (;;)
  {
    struct Connection* c;
    Socket s = accept(server->listener, NULL, NULL);
    if (s == NO_SOCKET)
      return;
    c = (struct Connection*)calloc(1, sizeof(struct Connection));
    c->server = server;
    c->socket = s;
    changeOpenConnections(1);
    startThread(serveConnection, c);
  }
}

#ifdef HARNESS_TLS
static X509* readCertificate(const char* pem)
{
  BIO* bio = BIO_new_mem_buf(pem, -1);
  X509* certificate = PEM_read_bio_X509(bio, NULL, NULL, NULL);
  BIO_free(bio);
  return certificate;
}

/* An HTTPS server's context: the server's certificate and key; asking for a client certificate of the CA. */
static SSL_CTX* serverContext(int askForCertificate)
{
  SSL_CTX* context = SSL_CTX_new(TLS_server_method());
  X509* certificate = readCertificate(serverPem);
  BIO* bio = BIO_new_mem_buf(serverKeyPem, -1);
  EVP_PKEY* key = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
  BIO_free(bio);
  SSL_CTX_use_certificate(context, certificate);
  SSL_CTX_use_PrivateKey(context, key);
  SSL_CTX_set_session_id_context(context, (const unsigned char*)"harness", 7);
  if (askForCertificate)
  {
    X509* ca = readCertificate(caPem);
    X509_STORE_add_cert(SSL_CTX_get_cert_store(context), ca);
    X509_free(ca);
    SSL_CTX_set_verify(context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
  }
  X509_free(certificate);
  EVP_PKEY_free(key);
  return context;
}
#endif

static void startServer(int kind)
{
  struct Server* s = &servers[kind];
  struct sockaddr_in address;
  socklen_t size = sizeof(address);
  s->kind = kind;
#ifdef HARNESS_TLS
  s->tls = kind == TlsServer || kind == CertificateServer ? serverContext(kind == CertificateServer) : NULL;
#endif
  s->listener = socket(AF_INET, SOCK_STREAM, 0);
  memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_port = 0;
  inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
  if (bind(s->listener, (struct sockaddr*)&address, sizeof(address)) != 0 || listen(s->listener, 64) != 0 ||
      getsockname(s->listener, (struct sockaddr*)&address, &size) != 0)
  {
    printf("the server could not listen\n");
    exit(2);
  }
  s->port = ntohs(address.sin_port);
  startThread(acceptConnections, s);
}

/* ---- the client: the files it uploads, the names it resolves ---- */

#define URL_SIZE 600
#define USER_AGENT "Factorio/2.1.25 (build 84000, linux64, full, space-age)"

static const char* const portNames[ServerKinds] = {"PORT", "TLSPORT", "CERTPORT", "PROXYPORT"};
static char portTexts[ServerKinds][16];
static char tempDirectory[512];
static char fileUrlBase[URL_SIZE]; /* file://, then the temporary directory as a URL's path */
static char caFile[URL_SIZE];
static char otherCaFile[URL_SIZE];
static char clientCertFile[URL_SIZE];
static char clientKeyFile[URL_SIZE];
static char clientEncryptedKeyFile[URL_SIZE];
static char uploadFile[URL_SIZE];
static char otherUploadFile[URL_SIZE];
static char plainFile[URL_SIZE];
static char writtenFile[URL_SIZE];
static char jarFile[URL_SIZE];
static struct curl_slist* resolve = NULL;

static const char uploadText[] = "the game uploads files: a save, a mod, a crash report.\n"
                                 "this one has three lines,\n"
                                 "and its last one ends here.\n";

static const char* orNone(const char* text) { return text ? text : "(none)"; }

static void tempPath(char* out, size_t size, const char* name)
{
#ifdef _WIN32
  snprintf(out, size, "%s\\%s", tempDirectory, name);
#else
  snprintf(out, size, "%s/%s", tempDirectory, name);
#endif
}

static void writeFile(const char* path, const void* data, size_t size)
{
  FILE* file = fopen(path, "wb");
  if (!file)
  {
    printRedacted("could not write ", path);
    exit(2);
  }
  fwrite(data, 1, size, file);
  fclose(file);
}

/* A file's bytes into out: 0 when it cannot be read. */
static int readFile(const char* path, struct Buffer* out)
{
  char chunk[4096];
  size_t n;
  FILE* file = fopen(path, "rb");
  bufferClear(out);
  bufferAppend(out, "", 0);
  if (!file)
    return 0;
  while ((n = fread(chunk, 1, sizeof(chunk), file)) > 0)
    bufferAppend(out, chunk, n);
  fclose(file);
  return 1;
}

/* The harness's own temporary directory (its name of a fixed length, the process's number padded) and the names
   its paths are written as: TEMP, also in a file: URL's form. */
static void makeTempDirectory(void)
{
  const char* base = getenv("TMPDIR");
  size_t i;
#ifdef _WIN32
  if (!base)
    base = getenv("TEMP");
  if (!base)
    base = ".";
  snprintf(tempDirectory, sizeof(tempDirectory), "%s\\curl-harness-%010lu", base, (unsigned long)GetCurrentProcessId());
  CreateDirectoryA(tempDirectory, NULL);
#else
  if (!base)
    base = "/tmp";
  snprintf(tempDirectory, sizeof(tempDirectory), "%s/curl-harness-%010lu", base, (unsigned long)getpid());
  mkdir(tempDirectory, 0700);
#endif
  snprintf(fileUrlBase, sizeof(fileUrlBase), "file://%s%s", tempDirectory[0] == '/' ? "" : "/", tempDirectory);
  for (i = 0; fileUrlBase[i]; i++)
    if (fileUrlBase[i] == '\\')
      fileUrlBase[i] = '/';
  addRedaction(fileUrlBase + 7, "TEMP", 0);
#ifdef _WIN32
  addRedaction(fileUrlBase + 8, "TEMP", 0);
#endif
  addRedaction(tempDirectory, "TEMP", 0);
}

static void writeFiles(void)
{
  tempPath(caFile, sizeof(caFile), "ca.pem");
  writeFile(caFile, caPem, strlen(caPem));
  tempPath(otherCaFile, sizeof(otherCaFile), "other-ca.pem");
  writeFile(otherCaFile, otherCaPem, strlen(otherCaPem));
  tempPath(clientCertFile, sizeof(clientCertFile), "client.pem");
  writeFile(clientCertFile, clientPem, strlen(clientPem));
  tempPath(clientKeyFile, sizeof(clientKeyFile), "client.key");
  writeFile(clientKeyFile, clientKeyPem, strlen(clientKeyPem));
  tempPath(clientEncryptedKeyFile, sizeof(clientEncryptedKeyFile), "client-encrypted.key");
  writeFile(clientEncryptedKeyFile, clientEncryptedKeyPem, strlen(clientEncryptedKeyPem));
  tempPath(uploadFile, sizeof(uploadFile), "upload.txt");
  writeFile(uploadFile, uploadText, strlen(uploadText));
  tempPath(otherUploadFile, sizeof(otherUploadFile), "second.bin");
  writeFile(otherUploadFile, "\x00\x01 a second file, with bytes of every kind \xfe\xff\n", 47);
  tempPath(plainFile, sizeof(plainFile), "file.txt");
  writeFile(plainFile, "the contents of a file: URL's file\n", 35);
  tempPath(writtenFile, sizeof(writtenFile), "written.txt");
  tempPath(jarFile, sizeof(jarFile), "cookies.txt");
}

static void removeFiles(void)
{
  remove(caFile);
  remove(otherCaFile);
  remove(clientCertFile);
  remove(clientKeyFile);
  remove(clientEncryptedKeyFile);
  remove(uploadFile);
  remove(otherUploadFile);
  remove(plainFile);
  remove(writtenFile);
  remove(jarFile);
#ifdef _WIN32
  RemoveDirectoryA(tempDirectory);
#else
  rmdir(tempDirectory);
#endif
}

/* CURLOPT_RESOLVE's list: the names the harness serves under, each server's port at 127.0.0.1. */
static void makeResolveList(void)
{
  static const char* const names[] = {"www.example.test", "other.test", "wrong.test", "x.wild.test", "deeper.www.example.test"};
  int i, kind;
  for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++)
    for (kind = 0; kind < ServerKinds; kind++)
    {
      char entry[128];
      snprintf(entry, sizeof(entry), "%s:%d:127.0.0.1", names[i], servers[kind].port);
      resolve = curl_slist_append(resolve, entry);
    }
}

static void serverUrl(char* out, size_t size, const char* host, int kind, const char* path)
{
  snprintf(out, size, "%s://%s:%d%s", kind == TlsServer || kind == CertificateServer ? "https" : "http", host, servers[kind].port, path);
}

/* Bytes as text on one line: a byte outside printable ASCII as \xNN, a backslash doubled. */
static void escapeInto(struct Buffer* out, const char* data, size_t size)
{
  size_t i;
  for (i = 0; i < size; i++)
  {
    unsigned char c = (unsigned char)data[i];
    if (c == '\\')
      bufferText(out, "\\\\");
    else if (c < 32 || c > 126)
    {
      char escaped[8];
      snprintf(escaped, sizeof(escaped), "\\x%02x", (unsigned int)c);
      bufferText(out, escaped);
    }
    else
      bufferAppend(out, data + i, 1);
  }
}

static void printEscaped(const char* label, const char* data, size_t size)
{
  struct Buffer text = {NULL, 0, 0};
  bufferText(&text, label);
  escapeInto(&text, data, size);
  printRedacted("", text.data);
  bufferFree(&text);
}

/* ---- curl's API that needs no server ---- */

static void versionTests(void)
{
  curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
  const curl_ssl_backend** backends = NULL;
  const char* const* protocol;
  CURLsslset set;
  int i;
  printf("== versions\n");
  printf("%s\n", curl_version());
  printf("age %d, %s (%x), host %s, features %x\n", (int)v->age, v->version, v->version_num, v->host, (unsigned int)v->features);
  printf("TLS %s, zlib %s, c-ares %s (%d), idn %s, iconv %d, ssh %s\n", orNone(v->ssl_version), orNone(v->libz_version), orNone(v->ares),
         v->ares_num, orNone(v->libidn), v->iconv_ver_num, orNone(v->libssh_version));
  printf("brotli %s (%x), nghttp2 %s (%x), quic %s, CA file %s, CA path %s\n", orNone(v->brotli_version), v->brotli_ver_num,
         orNone(v->nghttp2_version), v->nghttp2_ver_num, orNone(v->quic_version), orNone(v->cainfo), orNone(v->capath));
  printf("protocols:");
  for (protocol = v->protocols; *protocol; protocol++)
    printf(" %s", *protocol);
  printf("\n");
  set = curl_global_sslset(CURLSSLBACKEND_NONE, "no such backend", &backends);
  printf("curl_global_sslset of a backend curl does not have: %d; its backends:", (int)set);
  for (i = 0; backends && backends[i]; i++)
    printf(" %s (%d)", backends[i]->name, (int)backends[i]->id);
  printf("\n");
}

static void escapeTests(CURL* curl)
{
  static const char* const escaped[] = {"%41%42%43", "a%2Bb+c%20d", "%zz%4%", "100%", "%00zero", "%c3%A9t%C3%a9", "", "%2", "%7e%7E~"};
  char bytes[256];
  char* text;
  char* back;
  int length = 0, i;
  printf("\n== escapes\n");
  for (i = 0; i < 256; i++)
    bytes[i] = (char)i;
  text = curl_easy_escape(curl, bytes, 256);
  printf("every byte escaped: %s\n", text);
  back = curl_easy_unescape(curl, text, 0, &length);
  printf("and back: %d bytes, %s\n", length, length == 256 && memcmp(back, bytes, 256) == 0 ? "the same" : "OTHER BYTES");
  curl_free(back);
  curl_free(text);
  text = curl_easy_escape(curl, "unreserved-text_with.dots~and tildes", 0);
  printf("a text: %s\n", text);
  curl_free(text);
  for (i = 0; i < (int)(sizeof(escaped) / sizeof(escaped[0])); i++)
  {
    char label[64];
    back = curl_easy_unescape(curl, escaped[i], 0, &length);
    snprintf(label, sizeof(label), "unescape %s: %d bytes: ", escaped[i], length);
    printEscaped(label, back, (size_t)length);
    curl_free(back);
  }
  back = curl_easy_unescape(curl, "%41%42%43%44", 6, &length);
  printEscaped("the first 6 bytes of %41%42%43%44 unescaped: ", back, (size_t)length);
  curl_free(back);
  text = curl_escape("the old interface: ?&=", 0);
  printf("curl_escape: %s\n", text);
  back = curl_unescape(text, 0);
  printf("curl_unescape: %s\n", back);
  curl_free(back);
  curl_free(text);
}

static void formatted(char* out, size_t size, const char* format, ...)
{
  va_list arguments;
  va_start(arguments, format);
  curl_mvsnprintf(out, size, format, arguments);
  va_end(arguments);
}

static char* allocatedFormatted(const char* format, ...)
{
  char* text;
  va_list arguments;
  va_start(arguments, format);
  text = curl_mvaprintf(format, arguments);
  va_end(arguments);
  return text;
}

static void printfTests(void)
{
  char out[640];
  char small[8];
  char* text;
  int n;
  printf("\n== curl's printf\n");
  curl_msnprintf(out, sizeof(out), "[%d] [%5d] [%-5d] [%05d] [%+d] [% d] [%i] [%d]", 42, 42, 42, 42, 42, 42, -7, -2147483647 - 1);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%u] [%x] [%X] [%#x] [%o] [%#o] [%08x] [%-8X] [%#5o]", 4294967295u, 48879u, 48879u, 48879u, 8u, 8u, 255u,
                 255u, 8u);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%ld] [%lu] [%lx] [%lld] [%llu] [%llx] [%hd] [%hu]", -1234567L, 1234567UL, 0xabcdefUL,
                 -9223372036854775807LL - 1, 18446744073709551615ULL, 0x123456789abcdefULL, (short)-5, (unsigned short)65535);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%zu] [%" CURL_FORMAT_CURL_OFF_T "] [%" CURL_FORMAT_CURL_OFF_TU "] [%5zu]", (size_t)123456,
                 (curl_off_t)-12345678901LL, (curl_off_t)12345678901LL, (size_t)7);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%f] [%.2f] [%10.3f] [%-10.1f] [%e] [%E] [%g] [%G] [%.0f] [%#.0f] [%+.1f]", 3.14159265, 2.675, -1.5,
                 0.25, 12345.678, 0.000123, 0.0001, 1e20, 2.5, 2.5, 1.0);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%f] [%.3e] [%g] [%g] [%f] [%.10f] [%g] [%010.2f]", -0.0, 1e-300, 1e300, 123456789.0, 1e20, 1.0 / 3.0,
                 100000.0, -3.25);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%s] [%.3s] [%10s] [%-10s] [%10.4s] [%*d] [%-*d] [%.*s] [%*.*f]", "text", "truncated", "right", "left",
                 "precision", 6, 42, 6, 42, 2, "cut", 9, 3, 3.14159);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%c] [%5c] [%-3c] [%%] [%s] [%p] [%5s]", 'A', 'B', 'C', (char*)NULL, (void*)NULL, "");
  printf("%s\n", out);
  /* a null string with each precision around its "(nil)"'s 5 characters, which a precision of fewer leaves out */
  curl_msnprintf(out, sizeof(out), "[%.0s] [%.4s] [%.5s] [%.6s] [%8.4s] [%-8.5s]", (char*)NULL, (char*)NULL, (char*)NULL, (char*)NULL,
                 (char*)NULL, (char*)NULL);
  printf("%s\n", out);
  curl_msnprintf(out, sizeof(out), "[%2$s %1$s] [%3$d %3$x %3$o]", "world", "hello", 255);
  printf("%s\n", out);
  n = curl_msnprintf(small, sizeof(small), "%s", "a longer text than fits");
  printf("into 8 bytes: %d, \"%s\"\n", n, small);
  n = curl_msnprintf(small, sizeof(small), "%d", 1234567);
  printf("seven digits into 8 bytes: %d, \"%s\"\n", n, small);
  n = curl_msnprintf(small, 0, "%d", 12345);
  printf("into none: %d\n", n);
  text = curl_maprintf("%s and %d and %.2f and %5s|", "allocated", 7, 1.5, "x");
  printf("%s\n", text);
  curl_free(text);
  formatted(out, sizeof(out), "through a va_list: %s %d %ld %lld %.3f %x", "text", -3, 70000L, 1234567890123LL, 2.0 / 3.0, 0xbeefu);
  printf("%s\n", out);
  text = allocatedFormatted("allocated through a va_list: %s %u %c", "more", 4000000000u, 'z');
  printf("%s\n", text);
  curl_free(text);
}

static void dateTests(void)
{
  static const char* const dates[] = {"Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT", "Sun Nov  6 08:49:37 1994",
                                      "06 Nov 1994 08:49:37 GMT", "06-Nov-94 08:49:37 GMT", "Nov  6 08:49:37 1994", "06 Nov 1994 08:49:37",
                                      "06-Nov-94 08:49:37", "1994 Nov 6 08:49", "GMT 08:49:37 06-Nov-94 Sunday", "94 6 Nov 08:49:37",
                                      "1994 Nov 6", "06-Nov-94", "Sun Nov 6 94", "1994.Nov.6", "Sun/Nov/6/94/GMT",
                                      "Sun, 06 Nov 1994 08:49:37 CET", "06 Nov 1994 08:49:37 EST", "Sun, 12 Sep 2004 15:05:58 -0700",
                                      "Sat, 11 Sep 2004 21:32:11 +0200", "20040912 15:05:58 -0700", "20040911 +0200",
                                      "Thu, 01-Jan-1970 00:00:00 GMT", "Thu, 01-Jan-1970 00:00:01 GMT", "Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Wed, 31 Dec 1969 23:59:59 GMT", "Tue, 19 Jan 2038 03:14:07 GMT", "Tue, 19 Jan 2038 03:14:08 GMT",
                                      "Sat, 01 Jan 2000 00:00:00 PST", "garbage", "", "Sun, 06 Nov 1994 08:49:37 XYZ", "31 Feb 2001",
                                      "29 Feb 2000", "1 Jan 1970 00:00:60", "Sun, 06 Nov 1994 25:49:37 GMT", "Mon, 32 Nov 1994 08:49:37 GMT",
                                      "Sun, 06 Nov 1994 08:49:37 +1300", "Sun, 06 Nov 1994 08:49:37 -1400", "Sun, 06 Nov 1994 08:49:37 MEST"};
  int i;
  printf("\n== curl_getdate\n");
  for (i = 0; i < (int)(sizeof(dates) / sizeof(dates[0])); i++)
    printf("\"%s\": %lld\n", dates[i], (long long)curl_getdate(dates[i], NULL));
}

/* Each part of a URL handle, with the flags given: its text, or the code curl_url_get returned. */
static void printUrlParts(CURLU* u, unsigned int flags)
{
  static const char* const names[] = {"url", "scheme", "user", "password", "options", "host", "port", "path", "query", "fragment", "zone"};
  struct Buffer line = {NULL, 0, 0};
  int part;
  bufferText(&line, " ");
  for (part = CURLUPART_URL; part <= CURLUPART_ZONEID; part++)
  {
    char* value = NULL;
    CURLUcode code = curl_url_get(u, (CURLUPart)part, &value, flags);
    bufferText(&line, " ");
    bufferText(&line, names[part]);
    if (code == CURLUE_OK)
    {
      bufferText(&line, "=");
      escapeInto(&line, value, strlen(value));
    }
    else
    {
      bufferText(&line, ":");
      bufferNumber(&line, (long long)code);
    }
    curl_free(value);
  }
  printRedacted("", line.data);
  bufferFree(&line);
}

static void urlSet(const char* url, unsigned int setFlags, unsigned int getFlags)
{
  CURLU* u = curl_url();
  CURLUcode code = curl_url_set(u, CURLUPART_URL, url, setFlags);
  struct Buffer line = {NULL, 0, 0};
  bufferText(&line, "\"");
  escapeInto(&line, url, strlen(url));
  bufferText(&line, "\", flags ");
  bufferNumber(&line, (long long)setFlags);
  bufferText(&line, ": ");
  bufferNumber(&line, (long long)code);
  printRedacted("", line.data);
  bufferFree(&line);
  if (code == CURLUE_OK)
    printUrlParts(u, getFlags);
  curl_url_cleanup(u);
}

static void urlTests(void)
{
  static const char* const urls[] = {"http://user:password@www.example.test:8080/path/to/file.txt?query=1&b=2#fragment",
                                     "https://[::1]:443/",
                                     "https://[fe80::1%25eth0]/zone",
                                     "HTTP://WWW.EXAMPLE.TEST/A/./B/../C",
                                     "ftp://ftp.example.test/file;type=i",
                                     "file:///etc/hosts",
                                     "file://localhost/etc/hosts",
                                     "www.example.test/no-scheme",
                                     "imap://user;AUTH=PLAIN@mail.example.test/INBOX",
                                     "http://www.example.test:99999/",
                                     "http://www.example.test:/",
                                     "unknown://host/x",
                                     "http://ex ample.test/space",
                                     "http:/one-slash",
                                     "http://www.example.test/%zz",
                                     "http://[::1/",
                                     "",
                                     "http://www.example.test/a%20b?c%20d=e+f",
                                     "http://xn--rksmrgs-5wao1o.test/",
                                     "http://192.168.0.1/",
                                     "http://0x7f.1/",
                                     "http://127.1/",
                                     "http://2130706433/",
                                     "http://www.example.test?query-without-path",
                                     "http://www.example.test#fragment-only",
                                     "http://user@www.example.test",
                                     "http://:password@www.example.test",
                                     "http://www.example.test/a/b/../../../../c",
                                     "https://www.example.test:443/default-port",
                                     "http://www.example.test/\x01control"};
  static const char* const relatives[] = {"../d", "/absolute", "//other.test/x", "?newquery", "#newfragment", "g;x?y#s", "", ".", "..",
                                          "../../../../g", "./g/.", "g/../h", "https://different.test/path", "g?y/./x", "g#s/../x"};
  CURLU* base;
  CURLU* u;
  CURLUcode code;
  char* value = NULL;
  int i;
  printf("\n== the URL API\n");
  for (i = 0; i < (int)(sizeof(urls) / sizeof(urls[0])); i++)
    urlSet(urls[i], 0, 0);
  urlSet("www.example.test/guess", CURLU_GUESS_SCHEME, 0);
  urlSet("ftp.example.test/guess", CURLU_GUESS_SCHEME, 0);
  urlSet("example.test/default", CURLU_DEFAULT_SCHEME, 0);
  urlSet("unknown://host/x", CURLU_NON_SUPPORT_SCHEME, 0);
  urlSet("unknown:///no-authority", CURLU_NON_SUPPORT_SCHEME | CURLU_NO_AUTHORITY, 0);
  urlSet("http://user:pw@www.example.test/", CURLU_DISALLOW_USER, 0);
  urlSet("http://www.example.test/a/../b/./c", CURLU_PATH_AS_IS, 0);
  urlSet("http://www.example.test/%41%20b?c%3Dd%26e#%46", 0, CURLU_URLDECODE);
  urlSet("http://www.example.test/", 0, CURLU_DEFAULT_PORT);
  urlSet("http://www.example.test:80/", 0, CURLU_NO_DEFAULT_PORT);
  urlSet("http://www.example.test/a b", CURLU_URLENCODE, 0);

  base = curl_url();
  curl_url_set(base, CURLUPART_URL, "http://www.example.test/a/b/c?q#f", 0);
  for (i = 0; i < (int)(sizeof(relatives) / sizeof(relatives[0])); i++)
  {
    u = curl_url_dup(base);
    code = curl_url_set(u, CURLUPART_URL, relatives[i], 0);
    value = NULL;
    curl_url_get(u, CURLUPART_URL, &value, 0);
    printf("\"%s\" from the base: %d, %s\n", relatives[i], (int)code, orNone(value));
    curl_free(value);
    curl_url_cleanup(u);
  }
  curl_url_cleanup(base);

  u = curl_url();
  printf("parts set:");
  printf(" %d", (int)curl_url_set(u, CURLUPART_SCHEME, "https", 0));
  printf(" %d", (int)curl_url_set(u, CURLUPART_HOST, "www.example.test", 0));
  printf(" %d", (int)curl_url_set(u, CURLUPART_PORT, "8443", 0));
  printf(" %d", (int)curl_url_set(u, CURLUPART_PATH, "a path/with spaces & more", CURLU_URLENCODE));
  printf(" %d", (int)curl_url_set(u, CURLUPART_QUERY, "name=a value", CURLU_URLENCODE | CURLU_APPENDQUERY));
  printf(" %d", (int)curl_url_set(u, CURLUPART_QUERY, "other=b&c", CURLU_URLENCODE | CURLU_APPENDQUERY));
  printf(" %d", (int)curl_url_set(u, CURLUPART_FRAGMENT, "the end", CURLU_URLENCODE));
  printf(" %d", (int)curl_url_set(u, CURLUPART_USER, "us er", CURLU_URLENCODE));
  printf(" %d", (int)curl_url_set(u, CURLUPART_PASSWORD, "p@ss", CURLU_URLENCODE));
  printf("\n");
  printUrlParts(u, 0);
  printf("bad parts: port 0 %d, port 65536 %d, port x %d, scheme 1x %d, scheme unknown %d, an unknown part %d\n",
         (int)curl_url_set(u, CURLUPART_PORT, "0", 0), (int)curl_url_set(u, CURLUPART_PORT, "65536", 0),
         (int)curl_url_set(u, CURLUPART_PORT, "x", 0), (int)curl_url_set(u, CURLUPART_SCHEME, "1x", 0),
         (int)curl_url_set(u, CURLUPART_SCHEME, "unknown", 0), (int)curl_url_set(u, (CURLUPart)99, "x", 0));
  printf("parts cleared: %d %d\n", (int)curl_url_set(u, CURLUPART_QUERY, NULL, 0), (int)curl_url_set(u, CURLUPART_PORT, NULL, 0));
  printUrlParts(u, 0);
  curl_url_cleanup(u);
  u = curl_url();
  printf("an empty handle:\n");
  printUrlParts(u, 0);
  curl_url_cleanup(u);
}

static void errorTexts(void)
{
  int i;
  printf("\n== error texts\n");
  for (i = 0; i <= CURL_LAST; i++)
    printf("easy %d: %s\n", i, curl_easy_strerror((CURLcode)i));
  for (i = CURLM_CALL_MULTI_PERFORM; i <= CURLM_LAST; i++)
    printf("multi %d: %s\n", i, curl_multi_strerror((CURLMcode)i));
  for (i = 0; i <= CURLSHE_LAST; i++)
    printf("share %d: %s\n", i, curl_share_strerror((CURLSHcode)i));
}

static void printCookies(CURL* curl, const char* label)
{
  struct curl_slist* cookies = NULL;
  struct curl_slist* cookie;
  CURLcode code = curl_easy_getinfo(curl, CURLINFO_COOKIELIST, &cookies);
  printf("%s (%d):\n", label, (int)code);
  for (cookie = cookies; cookie; cookie = cookie->next)
    printEscaped("  ", cookie->data, strlen(cookie->data));
  curl_slist_free_all(cookies);
}

static void cookieEngineTests(void)
{
  static const char* const lines[] = {"Set-Cookie: plain=1; Domain=example.test; Path=/",
                                      "Set-Cookie: expiring=2; Domain=example.test; Path=/x; Expires=Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Set-Cookie: secure=3; Domain=example.test; Secure",
                                      "Set-Cookie: past=4; Domain=example.test; Expires=Thu, 01 Jan 1970 00:00:00 GMT",
                                      "Set-Cookie: nodomain=5",
                                      "www.example.test\tFALSE\t/\tFALSE\t0\tnetscape\tvalue",
                                      ".example.test\tTRUE\t/path\tTRUE\t4733596800\tnetscape2\tvalue2",
                                      "#HttpOnly_.example.test\tTRUE\t/\tFALSE\t0\thttponly\tsecret",
                                      "bad line without tabs",
                                      "Set-Cookie: plain=replaced; Domain=example.test; Path=/",
                                      "Set-Cookie: spaced = with spaces ; Domain=example.test; Path=/",
                                      "Set-Cookie: =nameless; Domain=example.test",
                                      /* more domains: curl lists cookies by its hash of their domain's last two labels */
                                      "Set-Cookie: alpha=6; Domain=alpha.test; Path=/; Expires=Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Set-Cookie: beta=7; Domain=beta.example; Path=/; Expires=Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Set-Cookie: gamma=8; Domain=gamma.org; Path=/; Expires=Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Set-Cookie: delta=9; Domain=www.delta.net; Path=/; Expires=Wed, 01 Jan 2120 00:00:00 GMT",
                                      "Set-Cookie: epsilon=10; Domain=epsilon.io; Path=/",
                                      "Set-Cookie: zeta=11; Domain=sub.zeta.test; Path=/; Expires=Wed, 01 Jan 2120 00:00:00 GMT"};
  CURL* curl = curl_easy_init();
  struct Buffer jar = {NULL, 0, 0};
  int i;
  printf("\n== the cookie engine\n");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  for (i = 0; i < (int)(sizeof(lines) / sizeof(lines[0])); i++)
    printf("add %d: %d\n", i, (int)curl_easy_setopt(curl, CURLOPT_COOKIELIST, lines[i]));
  printCookies(curl, "all");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "SESS");
  printCookies(curl, "without the session's");
  curl_easy_setopt(curl, CURLOPT_COOKIEJAR, jarFile);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "FLUSH");
  printf("the jar FLUSH wrote: %s\n", readFile(jarFile, &jar) ? "" : "(none)");
  printLines("jar| ", jar.data, jar.size);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "ALL");
  printCookies(curl, "after ALL");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, jarFile);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "RELOAD");
  printCookies(curl, "read back from the jar by RELOAD");
  curl_easy_cleanup(curl);
  /* a cookie file named and not read yet when FLUSH, with no jar to write, is asked for: it is still to be read */
  curl = curl_easy_init();
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, jarFile);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "FLUSH");
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "RELOAD");
  printCookies(curl, "a cookie file named before a FLUSH without a jar, read by RELOAD");
  curl_easy_cleanup(curl);
  bufferFree(&jar);
}

/* ---- transfers ---- */

struct Transfer
{
  char errors[CURL_ERROR_SIZE];
  struct Buffer body;
  struct Buffer headers;
  curl_off_t progress[4];
  int failWrite;    /* the write function takes nothing: the transfer fails */
  int stopProgress; /* the progress function stops the transfer */
  int quiet;        /* the result alone: the error buffer, the sizes and the progress would depend on timing */
  int hashOnly;     /* the body as its size and hash */
  int concurrent;   /* one of several at once: how many connections it made depends on the others */
  int localFile;    /* a file: URL's: the headers and the file time curl gives are the file's time, now */
  CURLcode result;  /* a multi handle's */
  int done;
};

static void transferStart(struct Transfer* t) { memset(t, 0, sizeof(*t)); }

static void transferEnd(struct Transfer* t)
{
  bufferFree(&t->body);
  bufferFree(&t->headers);
}

/* HttpSharedState::dataCallback's part: the body kept. */
static size_t writeBody(char* data, size_t size, size_t count, void* user)
{
  struct Transfer* t = (struct Transfer*)user;
  if (t->failWrite)
    return 0;
  bufferAppend(&t->body, data, size * count);
  return size * count;
}

static size_t writeHeader(char* data, size_t size, size_t count, void* user)
{
  struct Transfer* t = (struct Transfer*)user;
  bufferAppend(&t->headers, data, size * count);
  return size * count;
}

/* HttpSharedState::progressCallback's part: the values curl gave last (how often it calls depends on timing). */
static int progressCallback(void* user, curl_off_t downloadTotal, curl_off_t downloadNow, curl_off_t uploadTotal, curl_off_t uploadNow)
{
  struct Transfer* t = (struct Transfer*)user;
  t->progress[0] = downloadTotal;
  t->progress[1] = downloadNow;
  t->progress[2] = uploadTotal;
  t->progress[3] = uploadNow;
  return t->stopProgress;
}

/* A transfer as the game sets one up: CurlHandle::reset (TLS checked against a CA file, the error buffer, the user
   agent), CurlManager::getHandle's setProxy without a proxy and HttpSharedState::setup (the URL, redirects followed,
   its timeouts, the write and progress functions, every encoding curl knows); and a header function, the names the
   harness serves, and an empty proxy for the game's null one, which takes the environment's (a machine that runs
   the harness may have one). */
static void gameOptions(CURL* curl, struct Transfer* t, const char* url)
{
  curl_easy_reset(curl);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(curl, CURLOPT_CAINFO, caFile);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, t->errors);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, USER_AGENT);
  curl_easy_setopt(curl, CURLOPT_PROXY, "");
  curl_easy_setopt(curl, CURLOPT_PROXYAUTH, CURLAUTH_ANY);
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 60L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeBody);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, t);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progressCallback);
  curl_easy_setopt(curl, CURLOPT_PROGRESSDATA, t);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, writeHeader);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, t);
  curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
}

static void start(CURL* curl, struct Transfer* t, const char* host, int kind, const char* path)
{
  char url[URL_SIZE];
  transferStart(t);
  serverUrl(url, sizeof(url), host, kind, path);
  gameOptions(curl, t, url);
}

static int countLines(const struct Buffer* b)
{
  int count = 0;
  size_t i;
  for (i = 0; i < b->size; i++)
    count += b->data[i] == '\n';
  return count;
}

static void report(const char* title, CURL* curl, struct Transfer* t, CURLcode code)
{
  long response = 0, httpVersion = 0, redirects = 0, connects = 0, connectCode = 0, osError = 0, protocol = 0, port = 0;
  long headerSize = 0, requestSize = 0, authAvailable = 0, proxyAuthAvailable = 0, unmet = 0, verifyResult = 0;
  curl_off_t downloaded = 0, uploaded = 0, downloadLength = 0, uploadLength = 0, retryAfter = 0, fileTime = 0;
  char* text = NULL;
  char line[URL_SIZE];
  printf("-- %s\n", title);
  printf("result %d: %s\n", (int)code, curl_easy_strerror(code));
  if (!t->quiet)
    printRedacted("error buffer: ", t->errors);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response);
  curl_easy_getinfo(curl, CURLINFO_HTTP_VERSION, &httpVersion);
  curl_easy_getinfo(curl, CURLINFO_PROTOCOL, &protocol);
  curl_easy_getinfo(curl, CURLINFO_REDIRECT_COUNT, &redirects);
  curl_easy_getinfo(curl, CURLINFO_HTTP_CONNECTCODE, &connectCode);
  curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &osError);
  printf("response %ld, HTTP version %ld, protocol %ld, redirects %ld, the proxy's CONNECT response %ld, system error %ld\n", response,
         httpVersion, protocol, redirects, connectCode, osError);
  if (!t->concurrent)
  {
    curl_easy_getinfo(curl, CURLINFO_NUM_CONNECTS, &connects);
    printf("connections made %ld\n", connects);
  }
  curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &text);
  printRedacted("url ", orNone(text));
  text = NULL;
  curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &text);
  if (text)
    printRedacted("redirect url ", text);
  text = NULL;
  curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &text);
  if (text)
    printf("content type %s\n", text);
  text = NULL;
  curl_easy_getinfo(curl, CURLINFO_SCHEME, &text);
  printf("scheme %s\n", orNone(text));
  text = NULL;
  curl_easy_getinfo(curl, CURLINFO_PRIMARY_IP, &text);
  curl_easy_getinfo(curl, CURLINFO_PRIMARY_PORT, &port);
  snprintf(line, sizeof(line), "primary address %s, port %ld", orNone(text), port);
  printRedacted("", line);
  curl_easy_getinfo(curl, CURLINFO_HTTPAUTH_AVAIL, &authAvailable);
  curl_easy_getinfo(curl, CURLINFO_PROXYAUTH_AVAIL, &proxyAuthAvailable);
  curl_easy_getinfo(curl, CURLINFO_CONDITION_UNMET, &unmet);
  curl_easy_getinfo(curl, CURLINFO_FILETIME_T, &fileTime);
  curl_easy_getinfo(curl, CURLINFO_RETRY_AFTER, &retryAfter);
  curl_easy_getinfo(curl, CURLINFO_SSL_VERIFYRESULT, &verifyResult);
  if (t->localFile)
    fileTime = 0;
  printf("authentication offered %lx, by the proxy %lx, condition unmet %ld, file time %lld, retry after %lld, certificate check %ld\n",
         authAvailable, proxyAuthAvailable, unmet, (long long)fileTime, (long long)retryAfter, verifyResult);
  if (!t->quiet)
  {
    curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &downloaded);
    curl_easy_getinfo(curl, CURLINFO_SIZE_UPLOAD_T, &uploaded);
    curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &downloadLength);
    curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_UPLOAD_T, &uploadLength);
    curl_easy_getinfo(curl, CURLINFO_HEADER_SIZE, &headerSize);
    curl_easy_getinfo(curl, CURLINFO_REQUEST_SIZE, &requestSize);
    printf("downloaded %lld (of %lld), uploaded %lld (of %lld), header bytes %ld, request bytes %ld\n", (long long)downloaded,
           (long long)downloadLength, (long long)uploaded, (long long)uploadLength, headerSize, requestSize);
    printf("progress: download %lld of %lld, upload %lld of %lld\n", (long long)t->progress[1], (long long)t->progress[0],
           (long long)t->progress[3], (long long)t->progress[2]);
  }
  if (t->localFile)
    printf("headers: %d lines (their time the file's)\n", countLines(&t->headers));
  else
    printLines("< ", t->headers.data, t->headers.size);
  if (t->hashOnly)
    printf("body: %llu bytes, hash %016llx\n", (unsigned long long)t->body.size, hashBytes(FNV, t->body.data, t->body.size));
  else if (!t->body.size)
    printf("no body\n");
  else
    printLines("| ", t->body.data, t->body.size);
}

static CURLcode finish(CURL* curl, struct Transfer* t, const char* title)
{
  CURLcode code = curl_easy_perform(curl);
  report(title, curl, t, code);
  transferEnd(t);
  return code;
}

static void get(CURL* curl, const char* title, const char* host, const char* path)
{
  struct Transfer t;
  start(curl, &t, host, PlainServer, path);
  finish(curl, &t, title);
}

/* An upload's source: a read function's (and a seek function's, for curl to rewind it). */
struct Source
{
  const char* data;
  size_t size;
  size_t at;
  size_t step; /* at most this many bytes a call (0: as many as curl takes) */
  int abort;   /* CURL_READFUNC_ABORT at the first call */
};

static void sourceStart(struct Source* s, const char* data, size_t size, size_t step)
{
  memset(s, 0, sizeof(*s));
  s->data = data;
  s->size = size;
  s->step = step;
}

static size_t readSource(char* buffer, size_t size, size_t count, void* user)
{
  struct Source* s = (struct Source*)user;
  size_t n = size * count;
  if (s->abort)
    return CURL_READFUNC_ABORT;
  if (s->step && n > s->step)
    n = s->step;
  if (n > s->size - s->at)
    n = s->size - s->at;
  memcpy(buffer, s->data + s->at, n);
  s->at += n;
  return n;
}

static int seekSource(void* user, curl_off_t offset, int origin)
{
  struct Source* s = (struct Source*)user;
  if (origin != SEEK_SET || offset < 0 || (size_t)offset > s->size)
    return CURL_SEEKFUNC_CANTSEEK;
  s->at = (size_t)offset;
  return CURL_SEEKFUNC_OK;
}

static int addTrailers(struct curl_slist** list, void* user)
{
  (void)user;
  *list = curl_slist_append(*list, "X-Checksum: 00c0ffee");
  *list = curl_slist_append(*list, "X-Note: sent after the body");
  return CURL_TRAILERFUNC_OK;
}

static void basicTests(CURL* curl)
{
  struct Transfer t;
  printf("\n== HTTP: the game's requests and the bodies it gets\n");
  get(curl, "the game's GET", "127.0.0.1", "/text");
  get(curl, "again, without asking for a fresh connection", "127.0.0.1", "/text");
  get(curl, "a chunked body with a trailer", "127.0.0.1", "/chunked");
  get(curl, "gzip", "127.0.0.1", "/gzip");
  get(curl, "deflate (zlib's format)", "127.0.0.1", "/deflate");
  get(curl, "deflate (raw)", "127.0.0.1", "/deflate-raw");
  get(curl, "gzip in chunks of odd sizes", "127.0.0.1", "/gzip-chunked");
  get(curl, "gzip that is damaged", "127.0.0.1", "/gzip-bad");
  get(curl, "the identity encoding", "127.0.0.1", "/identity");
  start(curl, &t, "127.0.0.1", PlainServer, "/gzip");
  curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 0L);
  t.hashOnly = 1;
  finish(curl, &t, "gzip, not decoded");
  start(curl, &t, "127.0.0.1", PlainServer, "/gzip");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, NULL);
  t.hashOnly = 1;
  finish(curl, &t, "gzip, no encoding asked for");
  start(curl, &t, "127.0.0.1", PlainServer, "/chunked");
  curl_easy_setopt(curl, CURLOPT_HTTP_TRANSFER_DECODING, 0L);
  finish(curl, &t, "chunks, not decoded");
  start(curl, &t, "127.0.0.1", PlainServer, "/large");
  t.hashOnly = 1;
  finish(curl, &t, "a large body");
  start(curl, &t, "127.0.0.1", PlainServer, "/large-chunked");
  t.hashOnly = 1;
  finish(curl, &t, "a large body in chunks");
  start(curl, &t, "127.0.0.1", PlainServer, "/large");
  curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 1024L);
  t.hashOnly = 1;
  finish(curl, &t, "a large body through a small buffer");
  start(curl, &t, "127.0.0.1", PlainServer, "/large");
  curl_easy_setopt(curl, CURLOPT_MAX_RECV_SPEED_LARGE, (curl_off_t)(16 * 1024 * 1024));
  t.hashOnly = 1;
  finish(curl, &t, "a large body at a speed limit");
  start(curl, &t, "127.0.0.1", PlainServer, "/large");
  curl_easy_setopt(curl, CURLOPT_MAXFILESIZE, 1000L);
  finish(curl, &t, "a body larger than CURLOPT_MAXFILESIZE");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
  finish(curl, &t, "HEAD");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_HEADER, 1L);
  finish(curl, &t, "the headers in the body");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_FILETIME, 1L);
  finish(curl, &t, "the file's time");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_TIMECONDITION, (long)CURL_TIMECOND_IFMODSINCE);
  curl_easy_setopt(curl, CURLOPT_TIMEVALUE, 900000000L);
  finish(curl, &t, "modified since 1998? (no: the condition is unmet)");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/since");
  curl_easy_setopt(curl, CURLOPT_TIMECONDITION, (long)CURL_TIMECOND_IFUNMODSINCE);
  curl_easy_setopt(curl, CURLOPT_TIMEVALUE_LARGE, (curl_off_t)4733596800LL);
  finish(curl, &t, "unmodified since 2120? (its header)");
  get(curl, "a range", "127.0.0.1", "/range");
  start(curl, &t, "127.0.0.1", PlainServer, "/range");
  curl_easy_setopt(curl, CURLOPT_RANGE, "10-19");
  finish(curl, &t, "bytes 10 to 19");
  start(curl, &t, "127.0.0.1", PlainServer, "/range");
  curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)90);
  finish(curl, &t, "resumed from 90");
  get(curl, "a query and a fragment", "127.0.0.1", "/echo?a=1&b=two%20words#fragment");
  get(curl, "dot segments", "127.0.0.1", "/echo/../echo/./squashed");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/../echo/./as-is");
  curl_easy_setopt(curl, CURLOPT_PATH_AS_IS, 1L);
  finish(curl, &t, "dot segments as they are");
  get(curl, "503 with Retry-After", "127.0.0.1", "/status/503");
  get(curl, "404", "127.0.0.1", "/status/404");
  get(curl, "500", "127.0.0.1", "/status/500");
  get(curl, "204", "127.0.0.1", "/status/204");
  get(curl, "a page the server does not have", "127.0.0.1", "/nothing-here");
  start(curl, &t, "127.0.0.1", PlainServer, "/status/404");
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  finish(curl, &t, "404 with CURLOPT_FAILONERROR");
}

static void redirectTests(CURL* curl)
{
  static const char* const statuses[] = {"301", "302", "303", "307", "308"};
  struct Transfer t;
  struct curl_slist* headers = NULL;
  char path[64], title[128];
  int i;
  printf("\n== HTTP: redirects\n");
  for (i = 0; i < 5; i++)
  {
    snprintf(path, sizeof(path), "/redirect/%s", statuses[i]);
    snprintf(title, sizeof(title), "GET, redirected by %s", statuses[i]);
    get(curl, title, "127.0.0.1", path);
  }
  for (i = 0; i < 5; i++)
  {
    snprintf(path, sizeof(path), "/redirect/%s", statuses[i]);
    snprintf(title, sizeof(title), "POST, redirected by %s", statuses[i]);
    start(curl, &t, "127.0.0.1", PlainServer, path);
    curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, "posted=1&kept=maybe");
    finish(curl, &t, title);
  }
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/302");
  curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, "posted=1&kept=yes");
  curl_easy_setopt(curl, CURLOPT_POSTREDIR, (long)CURL_REDIR_POST_ALL);
  finish(curl, &t, "POST, redirected by 302, with CURL_REDIR_POST_ALL");
  get(curl, "to another host", "127.0.0.1", "/redirect/absolute");
  get(curl, "a chain of four, the last relative", "127.0.0.1", "/redirect/chain/3");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/loop");
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  finish(curl, &t, "a loop, at most 5");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/302");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
  finish(curl, &t, "a redirect not followed");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/302");
  curl_easy_setopt(curl, CURLOPT_AUTOREFERER, 1L);
  finish(curl, &t, "the Referer redirects set");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/absolute");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  headers = curl_slist_append(headers, "X-Kept: across hosts");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  finish(curl, &t, "a password, not sent to another host");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/absolute");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_UNRESTRICTED_AUTH, 1L);
  finish(curl, &t, "a password, sent to another host too");
  curl_slist_free_all(headers);
}

static void uploadTests(CURL* curl)
{
  static const char json[] = "{\"name\": \"engineer\", \"mods\": [\"base\", \"space-age\"], \"note\": \"\\u00e9\"}";
  static const char binary[] = "zero\0bytes\0inside\xff";
  static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  struct Transfer t;
  struct Source source;
  struct curl_slist* headers = NULL;
  CURL* trailing;
  FILE* file;
  long size;
  printf("\n== HTTP: what the game sends\n");
  /* HttpSharedState::setupBodyFields for a JSON body: POST, its size, CURLOPT_COPYPOSTFIELDS and the type */
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/json");
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)strlen(json));
  curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, json);
  headers = curl_slist_append(headers, "Content-Type: application/json");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  finish(curl, &t, "the game's JSON POST");
  curl_slist_free_all(headers);
  headers = NULL;
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/binary");
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)(sizeof(binary) - 1));
  curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, binary);
  finish(curl, &t, "a POST of bytes with zeros");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/form-fields");
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "a=1&b=two+words&c=%26");
  finish(curl, &t, "a POST of fields, not copied");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/empty-post");
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
  finish(curl, &t, "an empty POST");

  /* HttpSharedState::setupBodyFields for PUT: the file open for reading, CURLOPT_PUT, CURLOPT_UPLOAD, CURLOPT_READDATA
     (curl reads it with fread) and its size */
  file = fopen(uploadFile, "rb");
  fseek(file, 0, SEEK_END);
  size = ftell(file);
  fseek(file, 0, SEEK_SET);
  start(curl, &t, "127.0.0.1", PlainServer, "/put/file");
  curl_easy_setopt(curl, CURLOPT_PUT, 1L);
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READDATA, file);
  curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)size);
  finish(curl, &t, "the game's PUT of a file");
  /* to a page that asks for a password: curl sends the file, is refused, rewinds it (fseek, as it reads it with fread)
     and sends it again */
  fseek(file, 0, SEEK_SET);
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/put");
  curl_easy_setopt(curl, CURLOPT_PUT, 1L);
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READDATA, file);
  curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)size);
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_ANY);
  finish(curl, &t, "a PUT of a file, rewound for the password");
  fclose(file);

  start(curl, &t, "127.0.0.1", PlainServer, "/put/chunked");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 7);
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  finish(curl, &t, "an upload of unknown size: chunked");
  /* (on a handle of its own: after a transfer with trailers, curl 7.71.1 writes the next chunked upload's first chunk
     size before its buffer, data->state.trailers_state staying TRAILERS_DONE) */
  trailing = curl_easy_init();
  start(trailing, &t, "127.0.0.1", PlainServer, "/put/chunked-trailers");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 7);
  curl_easy_setopt(trailing, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(trailing, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(trailing, CURLOPT_READDATA, &source);
  curl_easy_setopt(trailing, CURLOPT_TRAILERFUNCTION, addTrailers);
  curl_easy_setopt(trailing, CURLOPT_TRAILERDATA, NULL);
  finish(trailing, &t, "chunked, with trailers");
  curl_easy_cleanup(trailing);
  start(curl, &t, "127.0.0.1", PlainServer, "/put/sized");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 5);
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  curl_easy_setopt(curl, CURLOPT_INFILESIZE, (long)(sizeof(alphabet) - 1));
  finish(curl, &t, "an upload of a known size from a read function");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/read-post");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 0);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)(sizeof(alphabet) - 1));
  finish(curl, &t, "a POST from a read function");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/307");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 0);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  curl_easy_setopt(curl, CURLOPT_SEEKFUNCTION, seekSource);
  curl_easy_setopt(curl, CURLOPT_SEEKDATA, &source);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)(sizeof(alphabet) - 1));
  finish(curl, &t, "a POST from a read function, redirected by 307: rewound by its seek function");
  start(curl, &t, "127.0.0.1", PlainServer, "/redirect/307");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 0);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)(sizeof(alphabet) - 1));
  finish(curl, &t, "the same without a seek function");
  start(curl, &t, "127.0.0.1", PlainServer, "/put/aborted");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 0);
  source.abort = 1;
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  curl_easy_setopt(curl, CURLOPT_INFILESIZE, (long)(sizeof(alphabet) - 1));
  t.quiet = 1;
  finish(curl, &t, "an upload its read function stops");
}

static void addField(curl_mime* mime, const char* name, const char* data)
{
  curl_mimepart* part = curl_mime_addpart(mime);
  curl_mime_name(part, name);
  curl_mime_data(part, data, strlen(data));
}

static size_t appendForm(void* user, const char* data, size_t size)
{
  bufferAppend((struct Buffer*)user, data, size);
  return size;
}

static void formTests(CURL* curl)
{
  static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz";
  struct Transfer t;
  struct Source source;
  struct curl_slist* headers = NULL;
  struct curl_slist* partHeaders = NULL;
  struct curl_httppost* first = NULL;
  struct curl_httppost* last = NULL;
  struct curl_forms array[3];
  struct Buffer form = {NULL, 0, 0};
  curl_mime* mime;
  curl_mime* inner;
  curl_mimepart* part;
  printf("\n== HTTP: multipart forms\n");
  /* HttpSharedState::setupBodyFields for a multipart form: POST, then a part a field, its name and its data with its
     size */
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/mime-game");
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  mime = curl_mime_init(curl);
  addField(mime, "username", "engineer");
  addField(mime, "token", "0123456789abcdef");
  addField(mime, "description", "a mod's text\nof two lines");
  curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
  finish(curl, &t, "the game's multipart POST");
  curl_mime_free(mime);

  start(curl, &t, "127.0.0.1", PlainServer, "/echo/mime-all");
  mime = curl_mime_init(curl);
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "typed");
  curl_mime_data(part, "{\"answer\": 42}", CURL_ZERO_TERMINATED);
  curl_mime_type(part, "application/json");
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "binary");
  curl_mime_data(part, "\x00\x01\x02\xff\xfe binary", 12);
  printf("encoder base64: %d\n", (int)curl_mime_encoder(part, "base64"));
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "quoted");
  curl_mime_data(part, "caf\xc3\xa9 = 1\r\na line with a trailing space \r\nand a very long line that quoted-printable folds at seventy-six "
                       "characters, as its rules say",
                 CURL_ZERO_TERMINATED);
  printf("encoder quoted-printable: %d\n", (int)curl_mime_encoder(part, "quoted-printable"));
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "eight");
  curl_mime_data(part, "\xe2\x82\xac in 8 bits", CURL_ZERO_TERMINATED);
  printf("encoder 8bit: %d\n", (int)curl_mime_encoder(part, "8bit"));
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "seven");
  curl_mime_data(part, "in seven bits", CURL_ZERO_TERMINATED);
  printf("encoder 7bit: %d, an unknown one: %d\n", (int)curl_mime_encoder(part, "7bit"), (int)curl_mime_encoder(part, "nonsense"));
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "file");
  printf("filedata: %d\n", (int)curl_mime_filedata(part, uploadFile));
  curl_mime_type(part, "text/plain");
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "renamed");
  curl_mime_filedata(part, otherUploadFile);
  curl_mime_filename(part, "another name.bin");
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "callback");
  sourceStart(&source, alphabet, sizeof(alphabet) - 1, 4);
  curl_mime_data_cb(part, (curl_off_t)(sizeof(alphabet) - 1), readSource, seekSource, NULL, &source);
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "headers");
  curl_mime_data(part, "with headers of its own", CURL_ZERO_TERMINATED);
  partHeaders = curl_slist_append(NULL, "X-Part: one");
  partHeaders = curl_slist_append(partHeaders, "Content-Language: en");
  curl_mime_headers(part, partHeaders, 1);
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "quote\"d \\name");
  curl_mime_data(part, "a name with a quote", CURL_ZERO_TERMINATED);
  part = curl_mime_addpart(mime);
  curl_mime_name(part, "nested");
  inner = curl_mime_init(curl);
  addField(inner, "inner", "the first of two");
  curl_mime_filedata(curl_mime_addpart(inner), uploadFile);
  printf("subparts: %d\n", (int)curl_mime_subparts(part, inner));
  part = curl_mime_addpart(mime);
  curl_mime_data(part, "a part without a name", CURL_ZERO_TERMINATED);
  curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
  finish(curl, &t, "a part of each kind");
  curl_mime_free(mime);

  printf("formadd: %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "name", CURLFORM_COPYCONTENTS, "value", CURLFORM_END));
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_PTRNAME, "pointed", CURLFORM_PTRCONTENTS, "abc\0def", CURLFORM_CONTENTSLENGTH, 7L,
                                  CURLFORM_END));
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "typed", CURLFORM_COPYCONTENTS, "<b>bold</b>", CURLFORM_CONTENTTYPE,
                                  "text/html", CURLFORM_END));
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "file", CURLFORM_FILE, uploadFile, CURLFORM_END));
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "files", CURLFORM_FILE, uploadFile, CURLFORM_FILE, otherUploadFile,
                                  CURLFORM_END));
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "buffer", CURLFORM_BUFFER, "buffer.bin", CURLFORM_BUFFERPTR,
                                  "buffered bytes", CURLFORM_BUFFERLENGTH, 14L, CURLFORM_END));
  headers = curl_slist_append(headers, "X-Form-Part: yes");
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "headers", CURLFORM_COPYCONTENTS, "h", CURLFORM_CONTENTHEADER, headers,
                                  CURLFORM_END));
  array[0].option = CURLFORM_COPYCONTENTS;
  array[0].value = "from an array";
  array[1].option = CURLFORM_CONTENTTYPE;
  array[1].value = "text/plain";
  array[2].option = CURLFORM_END;
  array[2].value = NULL;
  printf(" %d", (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "array", CURLFORM_ARRAY, array, CURLFORM_END));
  printf("; a name twice %d, no name %d, an unknown option %d\n",
         (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "twice", CURLFORM_COPYNAME, "again", CURLFORM_END),
         (int)curl_formadd(&first, &last, CURLFORM_COPYCONTENTS, "no name", CURLFORM_END),
         (int)curl_formadd(&first, &last, CURLFORM_COPYNAME, "unknown", (CURLformoption)9999, CURLFORM_END));
  printf("formget: %d\n", curl_formget(first, &form, appendForm));
  hideBoundaries(&form);
  printLines("form| ", form.data, form.size);
  bufferFree(&form);
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/formadd");
  curl_easy_setopt(curl, CURLOPT_HTTPPOST, first);
  finish(curl, &t, "the form formadd made");
  curl_formfree(first);
  curl_slist_free_all(headers);
}

static void authenticationTests(CURL* curl)
{
  struct Transfer t;
  char url[URL_SIZE];
  printf("\n== HTTP: passwords\n");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/basic");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  finish(curl, &t, "basic");
  get(curl, "basic, no password given", "127.0.0.1", "/auth/basic");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/basic");
  curl_easy_setopt(curl, CURLOPT_USERNAME, "user");
  curl_easy_setopt(curl, CURLOPT_PASSWORD, "pass");
  finish(curl, &t, "basic, the user and the password apart");
  transferStart(&t);
  snprintf(url, sizeof(url), "http://user:pass@127.0.0.1:%d/auth/basic", servers[PlainServer].port);
  gameOptions(curl, &t, url);
  finish(curl, &t, "basic, the password in the URL");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/digest");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_DIGEST);
  finish(curl, &t, "digest");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/any");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_ANY);
  finish(curl, &t, "any: curl picks digest");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/any");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:wrong");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_ANY);
  finish(curl, &t, "any, a wrong password");
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/digest");
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
  finish(curl, &t, "basic, where digest is asked for");
}

static void cookieTests(CURL* curl)
{
  struct Transfer t;
  struct Buffer jar = {NULL, 0, 0};
  printf("\n== HTTP: cookies\n");
  start(curl, &t, "127.0.0.1", PlainServer, "/cookies/set");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "cookies set by 127.0.0.1");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/cookies");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "the cookies sent back");
  start(curl, &t, "127.0.0.1", PlainServer, "/cookies/echo");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "and below /cookies");
  start(curl, &t, "www.example.test", PlainServer, "/cookies/set");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "cookies set by www.example.test, for domains");
  start(curl, &t, "www.example.test", PlainServer, "/echo/cookies");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "sent back to www.example.test");
  start(curl, &t, "deeper.www.example.test", PlainServer, "/echo/cookies");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "sent to a name below it");
  start(curl, &t, "other.test", PlainServer, "/echo/cookies");
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  finish(curl, &t, "to other.test, none");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/cookies");
  curl_easy_setopt(curl, CURLOPT_COOKIE, "set=by-hand; another=one");
  finish(curl, &t, "CURLOPT_COOKIE, the engine off");
  printCookies(curl, "the cookies the handle keeps");
  curl_easy_setopt(curl, CURLOPT_COOKIEJAR, jarFile);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "FLUSH");
  printf("the jar: %s\n", readFile(jarFile, &jar) ? "" : "(none)");
  printLines("jar| ", jar.data, jar.size);
  bufferFree(&jar);
  curl_easy_setopt(curl, CURLOPT_COOKIELIST, "ALL");
}

static void requestTests(CURL* curl)
{
  struct Transfer t;
  struct curl_slist* headers = NULL;
  struct curl_slist* connectTo = NULL;
  CURL* copy;
  CURLU* u;
  char url[URL_SIZE];
  printf("\n== HTTP: methods, headers and connections\n");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/custom");
  curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "patched data");
  headers = curl_slist_append(headers, "X-Custom: one");
  headers = curl_slist_append(headers, "Accept:");
  headers = curl_slist_append(headers, "X-Empty;");
  headers = curl_slist_append(headers, "User-Agent: replaced agent");
  headers = curl_slist_append(headers, "Host: virtual.test");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  finish(curl, &t, "PATCH, with headers of its own");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/delete");
  curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
  finish(curl, &t, "DELETE");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/old");
  curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_0);
  finish(curl, &t, "HTTP/1.0");
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/referer");
  curl_easy_setopt(curl, CURLOPT_REFERER, "http://referer.test/page");
  finish(curl, &t, "a Referer");
  get(curl, "a connection the server closes", "127.0.0.1", "/close");
  get(curl, "after it, a new one", "127.0.0.1", "/text");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_FORBID_REUSE, 1L);
  finish(curl, &t, "a connection not to be kept");
  get(curl, "after it, a new one", "127.0.0.1", "/text");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "a fresh connection asked for");
  start(curl, &t, "127.0.0.1", PlainServer, "/close");
  curl_easy_setopt(curl, CURLOPT_IGNORE_CONTENT_LENGTH, 1L);
  finish(curl, &t, "the length ignored: the body until the connection ends");
  transferStart(&t);
  snprintf(url, sizeof(url), "http://localhost:%d/echo/localhost", servers[PlainServer].port);
  gameOptions(curl, &t, url);
  curl_easy_setopt(curl, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
  finish(curl, &t, "a name the resolver looks up");
  transferStart(&t);
  gameOptions(curl, &t, "http://other.test/echo/connect-to");
  snprintf(url, sizeof(url), "other.test:80:127.0.0.1:%d", servers[PlainServer].port);
  connectTo = curl_slist_append(connectTo, url);
  curl_easy_setopt(curl, CURLOPT_CONNECT_TO, connectTo);
  finish(curl, &t, "CURLOPT_CONNECT_TO");
  curl_slist_free_all(connectTo);
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/not-this");
  u = curl_url();
  serverUrl(url, sizeof(url), "127.0.0.1", PlainServer, "/echo/from-a-url-handle");
  curl_url_set(u, CURLUPART_URL, url, 0);
  curl_url_set(u, CURLUPART_QUERY, "made=by parts", CURLU_URLENCODE);
  curl_easy_setopt(curl, CURLOPT_CURLU, u);
  finish(curl, &t, "CURLOPT_CURLU");
  curl_easy_setopt(curl, CURLOPT_CURLU, NULL);
  curl_url_cleanup(u);
  start(curl, &t, "127.0.0.1", PlainServer, "/echo/duplicated");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  copy = curl_easy_duphandle(curl);
  finish(copy, &t, "a handle curl_easy_duphandle made");
  curl_easy_cleanup(copy);
  curl_slist_free_all(headers);
}

static void failureTests(CURL* curl)
{
  struct Transfer t;
  printf("\n== HTTP: failures\n");
  transferStart(&t);
  gameOptions(curl, &t, "http://127.0.0.1:1/nobody-listens");
  finish(curl, &t, "a port nobody listens on");
  transferStart(&t);
  gameOptions(curl, &t, "nosuchscheme://www.example.test/");
  finish(curl, &t, "a scheme curl does not know");
  transferStart(&t);
  gameOptions(curl, &t, "http://[::1/");
  finish(curl, &t, "a URL that is not one");
  get(curl, "nothing in reply", "127.0.0.1", "/empty");
  get(curl, "a body cut short", "127.0.0.1", "/partial");
  get(curl, "a chunk's size that is not a number", "127.0.0.1", "/chunked-bad");
  get(curl, "HTTP/0.9", "127.0.0.1", "/http09");
  start(curl, &t, "127.0.0.1", PlainServer, "/http09");
  curl_easy_setopt(curl, CURLOPT_HTTP09_ALLOWED, 1L);
  finish(curl, &t, "HTTP/0.9, allowed");
  get(curl, "a status line that is not one", "127.0.0.1", "/weird-status");
  start(curl, &t, "127.0.0.1", PlainServer, "/huge-header");
  t.quiet = 1;
  finish(curl, &t, "a header too long");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  t.failWrite = 1;
  t.quiet = 1;
  finish(curl, &t, "the write function takes nothing");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  t.stopProgress = 1;
  finish(curl, &t, "the progress function stops it");
  start(curl, &t, "127.0.0.1", PlainServer, "/stall");
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 100L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 1L);
  finish(curl, &t, "too slow");
}

static void fileTests(CURL* curl)
{
  struct Transfer t;
  struct Source source;
  struct Buffer written = {NULL, 0, 0};
  char url[URL_SIZE];
  printf("\n== file: URLs\n");
  snprintf(url, sizeof(url), "%s/file.txt", fileUrlBase);
  transferStart(&t);
  t.localFile = 1;
  gameOptions(curl, &t, url);
  finish(curl, &t, "a file");
  transferStart(&t);
  t.localFile = 1;
  gameOptions(curl, &t, url);
  curl_easy_setopt(curl, CURLOPT_RANGE, "4-15");
  finish(curl, &t, "bytes 4 to 15 of it");
  snprintf(url, sizeof(url), "%s/missing.txt", fileUrlBase);
  transferStart(&t);
  t.localFile = 1;
  gameOptions(curl, &t, url);
  finish(curl, &t, "a file that is not there");
  snprintf(url, sizeof(url), "%s/written.txt", fileUrlBase);
  transferStart(&t);
  t.localFile = 1;
  gameOptions(curl, &t, url);
  sourceStart(&source, uploadText, strlen(uploadText), 10);
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readSource);
  curl_easy_setopt(curl, CURLOPT_READDATA, &source);
  finish(curl, &t, "a file written");
  printf("what it wrote: %s\n", readFile(writtenFile, &written) ? "" : "(none)");
  printLines("file| ", written.data, written.size);
  bufferFree(&written);
}

/* ---- the multi interface, as CurlManager drives it ---- */

static void multiTests(void)
{
  static const char* const paths[] = {"/text", "/gzip", "/large-chunked", "/redirect/302", "/status/404", "/echo/multi", "/chunked", "/partial"};
  enum
  {
    Count = 8
  };
  CURLM* multi = curl_multi_init();
  CURL* handles[Count];
  struct Transfer transfers[Count];
  int round, i;
  printf("\n== a multi handle, as CurlManager drives it\n");
  for (i = 0; i < Count; i++)
    handles[i] = curl_easy_init();
  for (round = 0; round < 3; round++)
  {
    int running = 1;
    if (round == 2)
      printf("at most 2 connections: %d\n", (int)curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 2L));
    for (i = 0; i < Count; i++)
    {
      start(handles[i], &transfers[i], "127.0.0.1", PlainServer, paths[i]);
      transfers[i].concurrent = 1;
      transfers[i].hashOnly = strcmp(paths[i], "/large-chunked") == 0;
      curl_easy_setopt(handles[i], CURLOPT_PRIVATE, (void*)&transfers[i]);
      curl_multi_add_handle(multi, handles[i]);
    }
    if (round == 0)
      printf("a handle added twice: %d\n", (int)curl_multi_add_handle(multi, handles[0]));
    while (running)
    {
      CURLMcode code = curl_multi_perform(multi, &running);
      CURLMsg* message;
      int queued = 0;
      if (code != CURLM_OK && code != CURLM_CALL_MULTI_PERFORM)
      {
        printf("curl_multi_perform: %s\n", curl_multi_strerror(code));
        break;
      }
      while ((message = curl_multi_info_read(multi, &queued)) != NULL)
        if (message->msg == CURLMSG_DONE)
        {
          char* data = NULL;
          struct Transfer* t;
          CURL* handle = message->easy_handle;
          curl_easy_getinfo(handle, CURLINFO_PRIVATE, &data);
          t = (struct Transfer*)(void*)data;
          t->result = message->data.result;
          t->done = 1;
          curl_multi_remove_handle(multi, handle);
        }
      if (running)
      {
        if (round == 1)
          curl_multi_poll(multi, NULL, 0, 1000, NULL);
        else
          curl_multi_wait(multi, NULL, 0, 1000, NULL);
      }
    }
    for (i = 0; i < Count; i++)
    {
      char title[128];
      snprintf(title, sizeof(title), "round %d, transfer %d: %s", round + 1, i + 1, paths[i]);
      if (transfers[i].done)
        report(title, handles[i], &transfers[i], transfers[i].result);
      else
      {
        printf("-- %s\nnot done\n", title);
        curl_multi_remove_handle(multi, handles[i]);
      }
      transferEnd(&transfers[i]);
    }
  }
  printf("a handle the multi handle does not have, removed: %d\n", (int)curl_multi_remove_handle(multi, handles[0]));
  for (i = 0; i < Count; i++)
    curl_easy_cleanup(handles[i]);
  printf("curl_multi_cleanup: %d\n", (int)curl_multi_cleanup(multi));
}

/* ---- a share handle, curl_easy_send and curl_easy_recv, curl's own log ---- */

static void shareTests(void)
{
  CURLSH* share = curl_share_init();
  CURL* first = curl_easy_init();
  CURL* second = curl_easy_init();
  struct Transfer t;
  printf("\n== a share handle\n");
  printf("share cookies %d, names %d, TLS sessions %d, connections %d\n",
         (int)curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE), (int)curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS),
         (int)curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION),
         (int)curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT));
  start(first, &t, "127.0.0.1", PlainServer, "/cookies/set");
  curl_easy_setopt(first, CURLOPT_COOKIEFILE, "");
  curl_easy_setopt(first, CURLOPT_SHARE, share);
  finish(first, &t, "the first handle: cookies set");
  start(second, &t, "127.0.0.1", PlainServer, "/echo/shared");
  curl_easy_setopt(second, CURLOPT_COOKIEFILE, "");
  curl_easy_setopt(second, CURLOPT_SHARE, share);
  finish(second, &t, "the second: the first's cookies, on its connection");
#ifdef HARNESS_TLS
  start(first, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(first, CURLOPT_SHARE, share);
  finish(first, &t, "the first handle over TLS");
  start(second, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(second, CURLOPT_SHARE, share);
  curl_easy_setopt(second, CURLOPT_FRESH_CONNECT, 1L);
  finish(second, &t, "the second, a connection of its own: the first's session");
#endif
  printf("cleaned up while in use: %d\n", (int)curl_share_cleanup(share));
  curl_easy_cleanup(first);
  curl_easy_cleanup(second);
  printf("cleaned up: %d\n", (int)curl_share_cleanup(share));
}

static void rawTests(void)
{
  static const char request[] = "GET /close HTTP/1.1\r\nHost: raw.test\r\n\r\n";
  CURL* curl = curl_easy_init();
  struct Buffer response = {NULL, 0, 0};
  char url[URL_SIZE];
  size_t sent = 0;
  int tries = 0;
  CURLcode code;
  printf("\n== curl_easy_send and curl_easy_recv\n");
  serverUrl(url, sizeof(url), "127.0.0.1", PlainServer, "/");
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_PROXY, "");
  curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 1L);
  printf("connect: %d\n", (int)curl_easy_perform(curl));
  while (sent < sizeof(request) - 1 && tries < 1000)
  {
    size_t n = 0;
    code = curl_easy_send(curl, request + sent, sizeof(request) - 1 - sent, &n);
    if (code == CURLE_AGAIN)
      sleepMilliseconds(5);
    else if (code != CURLE_OK)
      break;
    sent += n;
    tries++;
  }
  printf("sent %d of %d bytes\n", (int)sent, (int)(sizeof(request) - 1));
  for (tries = 0; tries < 2000; tries++)
  {
    char chunk[1024];
    size_t n = 0;
    code = curl_easy_recv(curl, chunk, sizeof(chunk), &n);
    if (code == CURLE_AGAIN)
    {
      sleepMilliseconds(5);
      continue;
    }
    if (code != CURLE_OK || n == 0)
      break;
    bufferAppend(&response, chunk, n);
  }
  printf("received to the end: %d\n", (int)code);
  printLines("raw| ", response.data, response.size);
  bufferFree(&response);
  curl_easy_cleanup(curl);
}

static int isHexDigit(char c)
{
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* curl's log through CURLOPT_DEBUGFUNCTION: its text and the headers each way (not the data, whose pieces depend on
   timing), each line after a mark of its kind. An address in its text (`Found bundle for host 127.0.0.1: %p`) is
   written ADDRESS, as the system places the memory. */
static int debugCallback(CURL* handle, curl_infotype type, char* data, size_t size, void* user)
{
  struct Buffer* log = (struct Buffer*)user;
  const char* mark = type == CURLINFO_TEXT ? "* " : type == CURLINFO_HEADER_IN ? "< " : "> ";
  size_t i;
  (void)handle;
  if (type != CURLINFO_TEXT && type != CURLINFO_HEADER_IN && type != CURLINFO_HEADER_OUT)
    return 0;
  for (i = 0; i < size; i++)
  {
    if (i == 0 || data[i - 1] == '\n')
      bufferText(log, mark);
    if (type == CURLINFO_TEXT && data[i] == '0' && i + 2 < size && data[i + 1] == 'x' && isHexDigit(data[i + 2]))
    {
      bufferText(log, "ADDRESS");
      for (i += 2; i + 1 < size && isHexDigit(data[i + 1]); i++)
        ;
      continue;
    }
    bufferAppend(log, data + i, 1);
  }
  if (size && data[size - 1] != '\n')
    bufferText(log, "\n");
  return 0;
}

/* (each logged transfer resolves only the name it uses, and names no hosts past the proxy, so that curl's log has no
   line of each name the harness resolves, nor the environment's no_proxy) */
static void logged(CURL* curl, struct Buffer* log)
{
  curl_easy_setopt(curl, CURLOPT_RESOLVE, NULL);
  curl_easy_setopt(curl, CURLOPT_NOPROXY, "");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  curl_easy_setopt(curl, CURLOPT_VERBOSE, 1L);
  curl_easy_setopt(curl, CURLOPT_DEBUGFUNCTION, debugCallback);
  curl_easy_setopt(curl, CURLOPT_DEBUGDATA, log);
}

/* (on a handle of its own, whose connection cache holds the 5 connections the logged transfers make: a full cache
   closes the connection used longest ago, by milliseconds, and of two used in the same one the first its hash of
   their hosts and ports gives, which the system's ports choose) */
static void logTests(void)
{
  CURL* curl = curl_easy_init();
  struct Transfer t;
  struct Buffer log = {NULL, 0, 0};
  printf("\n== curl's log\n");
  start(curl, &t, "127.0.0.1", PlainServer, "/text");
  logged(curl, &log);
  finish(curl, &t, "a GET, logged");
  printLines("log| ", log.data, log.size);
  bufferClear(&log);
  start(curl, &t, "127.0.0.1", PlainServer, "/chunked");
  logged(curl, &log);
  finish(curl, &t, "a chunked response, logged");
  printLines("log| ", log.data, log.size);
  bufferClear(&log);
  /* (basic, which curl picks only once the server asks: the POST went whole, and curl sends it again) */
  start(curl, &t, "127.0.0.1", PlainServer, "/auth/basic");
  logged(curl, &log);
  curl_easy_setopt(curl, CURLOPT_USERPWD, "user:pass");
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_ANY);
  curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, "{\"posted\": true}");
  finish(curl, &t, "a POST that the server asks a password for, logged");
  printLines("log| ", log.data, log.size);
  bufferClear(&log);
#ifdef HARNESS_TLS
  {
    struct curl_slist* name;
    char entry[URL_SIZE];
    snprintf(entry, sizeof(entry), "www.example.test:%d:127.0.0.1", servers[TlsServer].port);
    name = curl_slist_append(NULL, entry);
    start(curl, &t, "www.example.test", TlsServer, "/tls");
    logged(curl, &log);
    curl_easy_setopt(curl, CURLOPT_RESOLVE, name);
    curl_easy_setopt(curl, CURLOPT_SSL_SESSIONID_CACHE, 0L);
    finish(curl, &t, "over TLS, logged");
    printLines("log| ", log.data, log.size);
    bufferClear(&log);
    curl_slist_free_all(name);
  }
#endif
  curl_easy_cleanup(curl);
  bufferFree(&log);
}

/* ---- the proxy ---- */

static void proxyOptions(CURL* curl, const char* user, const char* password)
{
  char proxy[URL_SIZE];
  serverUrl(proxy, sizeof(proxy), "127.0.0.1", ProxyServer, "");
  /* CurlHandle::setProxy's options, and no hosts the environment's no_proxy would take past the proxy */
  curl_easy_setopt(curl, CURLOPT_PROXY, proxy);
  curl_easy_setopt(curl, CURLOPT_PROXYAUTH, CURLAUTH_ANY);
  if (user)
    curl_easy_setopt(curl, CURLOPT_PROXYUSERNAME, user);
  if (password)
    curl_easy_setopt(curl, CURLOPT_PROXYPASSWORD, password);
  curl_easy_setopt(curl, CURLOPT_NOPROXY, "");
}

static void proxyTests(CURL* curl)
{
  struct Transfer t;
  char proxy[URL_SIZE];
  CURL* refused;
  printf("\n== the proxy\n");
  start(curl, &t, "www.example.test", PlainServer, "/echo/proxied");
  proxyOptions(curl, "proxyuser", "proxypass");
  finish(curl, &t, "through the proxy, as CurlHandle::setProxy sets it");
  start(curl, &t, "www.example.test", PlainServer, "/echo/proxied");
  proxyOptions(curl, "proxyuser", "wrong");
  finish(curl, &t, "a wrong password");
  start(curl, &t, "www.example.test", PlainServer, "/echo/proxied");
  proxyOptions(curl, NULL, NULL);
  finish(curl, &t, "no password");
  start(curl, &t, "www.example.test", PlainServer, "/echo/proxied");
  proxyOptions(curl, NULL, NULL);
  snprintf(proxy, sizeof(proxy), "http://proxyuser:proxypass@127.0.0.1:%d", servers[ProxyServer].port);
  curl_easy_setopt(curl, CURLOPT_PROXY, proxy);
  finish(curl, &t, "the password in the proxy's URL");
  start(curl, &t, "www.example.test", PlainServer, "/echo/proxied");
  proxyOptions(curl, NULL, NULL);
  curl_easy_setopt(curl, CURLOPT_PROXYUSERPWD, "proxyuser:proxypass");
  curl_easy_setopt(curl, CURLOPT_PROXYAUTH, CURLAUTH_BASIC);
  finish(curl, &t, "CURLOPT_PROXYUSERPWD, basic");
  start(curl, &t, "www.example.test", PlainServer, "/echo/past-the-proxy");
  proxyOptions(curl, "proxyuser", "proxypass");
  curl_easy_setopt(curl, CURLOPT_NOPROXY, "example.test");
  finish(curl, &t, "a host CURLOPT_NOPROXY names");
  /* (on a handle of its own: curl 7.71.1 frees the Proxy-Authorization header it made for a CONNECT once the tunnel
     is made (http_proxy.c), not where the proxy refuses it, and the handle's next request may send it, to whichever
     server: the harness's first HTTPS request did in some runs) */
  refused = curl_easy_init();
  start(refused, &t, "www.example.test", PlainServer, "/echo/tunneled");
  proxyOptions(refused, "proxyuser", "proxypass");
  curl_easy_setopt(refused, CURLOPT_HTTPPROXYTUNNEL, 1L);
  finish(refused, &t, "a tunnel the proxy refuses");
  curl_easy_cleanup(refused);
}

#ifdef HARNESS_TLS

/* ---- HTTPS (OpenSSL) ---- */

static void tlsGet(CURL* curl, const char* title, const char* host, int kind)
{
  struct Transfer t;
  start(curl, &t, host, kind, "/tls");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, title);
}

static void printCertificates(CURL* curl)
{
  struct curl_certinfo* certificates = NULL;
  int i;
  CURLcode code = curl_easy_getinfo(curl, CURLINFO_CERTINFO, &certificates);
  printf("CURLINFO_CERTINFO: %d, %d certificates\n", (int)code, certificates ? certificates->num_of_certs : -1);
  for (i = 0; certificates && i < certificates->num_of_certs; i++)
  {
    struct curl_slist* field;
    printf("certificate %d:\n", i);
    for (field = certificates->certinfo[i]; field; field = field->next)
    {
      struct Buffer text = {NULL, 0, 0};
      bufferText(&text, field->data);
      if (!text.size || text.data[text.size - 1] != '\n')
        bufferText(&text, "\n");
      printLines("  ", text.data, text.size);
      bufferFree(&text);
    }
  }
}

static void tlsTests(CURL* curl)
{
  struct Transfer t;
  struct curl_blob certificate, key;
  printf("\n== HTTPS\n");
  tlsGet(curl, "the game's request, by name", "www.example.test", TlsServer);
  tlsGet(curl, "by address", "127.0.0.1", TlsServer);
  tlsGet(curl, "a name the certificate has by a wildcard", "x.wild.test", TlsServer);
  start(curl, &t, "localhost", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
  finish(curl, &t, "localhost, through the resolver");
  tlsGet(curl, "a name the certificate does not have", "wrong.test", TlsServer);
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_CAINFO, otherCaFile);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "a CA that did not sign it");
  /* CurlHandle::reset without verifyTLS */
  start(curl, &t, "wrong.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
  curl_easy_setopt(curl, CURLOPT_CAINFO, otherCaFile);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "not checked, as the game's verifyTLS false sets it");
  start(curl, &t, "wrong.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "the name not checked");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_CERTINFO, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "CURLOPT_CERTINFO");
  printCertificates(curl);
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLVERSION, (long)(CURL_SSLVERSION_TLSv1_2 | CURL_SSLVERSION_MAX_TLSv1_2));
  curl_easy_setopt(curl, CURLOPT_SSL_CIPHER_LIST, "ECDHE-RSA-AES128-GCM-SHA256");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "TLS 1.2 and one cipher");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_3);
  curl_easy_setopt(curl, CURLOPT_TLS13_CIPHERS, "TLS_CHACHA20_POLY1305_SHA256");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "TLS 1.3 and one of its ciphers");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSL_CIPHER_LIST, "NO-SUCH-CIPHER");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "a cipher OpenSSL does not have");
  tlsGet(curl, "the session again, on a new connection", "www.example.test", TlsServer);
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSL_SESSIONID_CACHE, 0L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "no session cache");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  finish(curl, &t, "again, without asking for a fresh connection");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_PINNEDPUBLICKEY, "sha256//k/+yE/bOPb1WSE1jqO9VyzFzMa1uph7nXhRbEbM6L/U=");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "the server's key pinned");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_PINNEDPUBLICKEY, "sha256//AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "another key pinned");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYSTATUS, 1L);
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "an OCSP response asked for");
  tlsGet(curl, "a server that asks for a client certificate, none given", "www.example.test", CertificateServer);
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLCERT, clientCertFile);
  curl_easy_setopt(curl, CURLOPT_SSLKEY, clientKeyFile);
  finish(curl, &t, "the client's certificate");
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLCERT, clientCertFile);
  curl_easy_setopt(curl, CURLOPT_SSLKEY, clientEncryptedKeyFile);
  curl_easy_setopt(curl, CURLOPT_KEYPASSWD, "secret");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "its key encrypted");
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLCERT, clientCertFile);
  curl_easy_setopt(curl, CURLOPT_SSLKEY, clientEncryptedKeyFile);
  curl_easy_setopt(curl, CURLOPT_KEYPASSWD, "wrong");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "its key with a wrong password");
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  certificate.data = (void*)clientPem;
  certificate.len = strlen(clientPem);
  certificate.flags = CURL_BLOB_COPY;
  key.data = (void*)clientKeyPem;
  key.len = strlen(clientKeyPem);
  key.flags = CURL_BLOB_NOCOPY;
  curl_easy_setopt(curl, CURLOPT_SSLCERT_BLOB, &certificate);
  curl_easy_setopt(curl, CURLOPT_SSLKEY_BLOB, &key);
  curl_easy_setopt(curl, CURLOPT_SSLKEYTYPE, "PEM");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "the certificate and key from memory");
  /* (curl finds the session it keeps for a certificate and key from memory by their bytes) */
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  curl_easy_setopt(curl, CURLOPT_SSLCERT_BLOB, &certificate);
  curl_easy_setopt(curl, CURLOPT_SSLKEY_BLOB, &key);
  curl_easy_setopt(curl, CURLOPT_SSLKEYTYPE, "PEM");
  curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L);
  finish(curl, &t, "the same from memory again, on a new connection");
  start(curl, &t, "www.example.test", TlsServer, "/tls");
  proxyOptions(curl, "proxyuser", "proxypass");
  finish(curl, &t, "through the proxy's tunnel");
  start(curl, &t, "www.example.test", CertificateServer, "/tls");
  proxyOptions(curl, "proxyuser", "proxypass");
  curl_easy_setopt(curl, CURLOPT_SSLCERT, clientCertFile);
  curl_easy_setopt(curl, CURLOPT_SSLKEY, clientKeyFile);
  curl_easy_setopt(curl, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
  finish(curl, &t, "through the tunnel with a client certificate, its CONNECT's headers left out");
}

#endif

/* curl's memory functions for curl_global_init_mem, counting their calls: malloc, free, realloc, strdup, calloc */
static int memoryCalls[5];

static void* countingMalloc(size_t size)
{
  memoryCalls[0]++;
  return malloc(size);
}

static void countingFree(void* pointer)
{
  memoryCalls[1]++;
  free(pointer);
}

static void* countingRealloc(void* pointer, size_t size)
{
  memoryCalls[2]++;
  return realloc(pointer, size);
}

static char* countingStrdup(const char* text)
{
  size_t size = strlen(text) + 1;
  char* copy = (char*)malloc(size);
  memoryCalls[3]++;
  if (copy)
    memcpy(copy, text, size);
  return copy;
}

static void* countingCalloc(size_t count, size_t size)
{
  memoryCalls[4]++;
  return calloc(count, size);
}

int main(int argc, char** argv)
{
  CURL* curl;
  int kind, waited;
  (void)argc;
  (void)argv;
#ifndef _WIN32
  signal(SIGPIPE, SIG_IGN);
#endif
  printf("curl harness\n");
  if (curl_global_init(CURL_GLOBAL_ALL) != CURLE_OK)
  {
    printf("curl_global_init failed\n");
    return 1;
  }
  initLock();
  makeTempDirectory();
  for (kind = 0; kind < ServerKinds; kind++)
  {
#ifndef HARNESS_TLS
    if (kind == TlsServer || kind == CertificateServer)
      continue;
#endif
    startServer(kind);
    snprintf(portTexts[kind], sizeof(portTexts[kind]), "%d", servers[kind].port);
    addRedaction(portTexts[kind], portNames[kind], 1);
  }
  writeFiles();
  makeResolveList();

  versionTests();
  curl = curl_easy_init();
  escapeTests(curl);
  printfTests();
  dateTests();
  urlTests();
  errorTexts();
  cookieEngineTests();
  basicTests(curl);
  redirectTests(curl);
  uploadTests(curl);
  formTests(curl);
  authenticationTests(curl);
  cookieTests(curl);
  requestTests(curl);
  failureTests(curl);
  fileTests(curl);
  proxyTests(curl);
#ifdef HARNESS_TLS
  tlsTests(curl);
#endif
  curl_easy_cleanup(curl);
  logTests();
  multiTests();
  shareTests();
  rawTests();

  /* the servers' connections end as curl's handles closed them */
  for (waited = 0; countOpenConnections() > 0 && waited < 3000; waited++)
    sleepMilliseconds(10);
  printf("\nconnections still open at the end: %d\n", countOpenConnections());
  curl_slist_free_all(resolve);
  removeFiles();
  curl_global_cleanup();
  /* curl counts its global inits: once the last is cleaned up, curl_global_init_mem sets curl's memory functions */
  if (curl_global_init_mem(CURL_GLOBAL_ALL, countingMalloc, countingFree, countingRealloc, countingStrdup, countingCalloc) == CURLE_OK)
  {
    char* escaped = curl_easy_escape(NULL, "a b", 3);
    printf("\ncurl_easy_escape after curl_global_init_mem: %s, through the harness's memory functions: %d mallocs, %d reallocs\n",
           escaped ? escaped : "(null)", memoryCalls[0], memoryCalls[2]);
    curl_free(escaped);
    printf("curl_free: %d frees\n", memoryCalls[1]);
    curl_global_cleanup();
  }
  else
    printf("\ncurl_global_init_mem failed\n");
  return 0;
}
