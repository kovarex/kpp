#include "server.hpp"
#include "lsp.hpp"
#include "source.hpp"

#include "host.hpp"
#include "allocator.hpp"
#include "Project/UserSettings.hpp"

// The compile server on Windows (a named pipe per key) and on POSIX hosts (a Unix domain socket per
// key, design.md "Targets and hosts" 5): one protocol, one session, each OS's primitives beside each
// other below, Windows' as they were.
#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>
#pragma comment(lib, "dbghelp.lib")
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <condition_variable>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <memory>
#include <sys/stat.h>
extern char** environ;

// Descriptors no child process inherits, and a file's modification time. Linux and FreeBSD make the
// descriptor so at once (SOCK_CLOEXEC, accept4, pipe2); macOS has none of those, so there it is marked
// right after: a child started by another thread in between may inherit it, which only keeps the
// descriptor open until that child ends.
namespace
{
  int notInherited(int fd)
  {
    if (fd >= 0)
      fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
  }

  int unixSocket()
  {
#if defined(__APPLE__)
    return notInherited(socket(AF_UNIX, SOCK_STREAM, 0));
#else
    return socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
#endif
  }

  int acceptNotInherited(int listener)
  {
#if defined(__APPLE__)
    return notInherited(accept(listener, nullptr, nullptr));
#else
    return accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
#endif
  }

  int pipeNotInherited(int ends[2])
  {
#if defined(__APPLE__)
    if (pipe(ends) != 0)
      return -1;
    notInherited(ends[0]);
    notInherited(ends[1]);
    return 0;
#else
    return pipe2(ends, O_CLOEXEC);
#endif
  }

  const timespec& modifiedTime(const struct stat& s)
  {
#if defined(__APPLE__)
    return s.st_mtimespec;
#else
    return s.st_mtim;
#endif
  }
}
#endif
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <regex>
#include <sys/stat.h>
#include <algorithm>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// The protocol (docs/compile-speed.md, "The compile server: protocol"). One named pipe per key,
// one client at a time. A request: "KPS1", a u32 kind (1 build, 2 stop, 3 query), then for a build the
// kpp path the client ran, its working directory, its arguments (a u32 count, then each) and its
// environment (UTF-16, as GetEnvironmentStringsW gives it); a query's as a build's, its arguments the
// cell's, then the tool's name and its arguments (JSON); a string is a u32 byte count and the
// bytes. The answer: frames of a u8 type (1 stdout, 2 stderr, 3 exit code, 4 the server's process
// id, sent first), a u32 byte count and the bytes, ending with the exit code's frame. The server
// logs what it does to %TEMP%\kpp-server\KEY.log: a client that loses its server says why.

namespace
{
  const uint32_t buildRequest = 1, stopRequest = 2, queryRequest = 3;
  const uint8_t stdoutFrame = 1, stderrFrame = 2, exitFrame = 3, processFrame = 4;
  // How long a server stays without a request: an hour, a project's cell as long as its build.kpp.user says
  // (read with the project's limit), and either as long as its last build's --server-idle asked.
  const int64_t defaultIdleSeconds = 3600;
  std::atomic<int64_t> settingIdleSeconds{-1}, askedIdleSeconds{-1};

  int64_t idleSeconds()
  {
    int64_t asked = askedIdleSeconds, setting = settingIdleSeconds;
    return asked >= 0 ? asked : setting >= 0 ? setting : defaultIdleSeconds;
  }

  std::string idleText(int64_t seconds)
  {
    return seconds == 3600 ? "an hour" : seconds == 60 ? "a minute" : std::to_string(seconds / 60) + " minutes";
  }

  // A channel to a server or to a client: Windows' pipe HANDLE, POSIX's socket descriptor.
#ifdef _WIN32
  using Channel = HANDLE;
  const Channel noChannel = INVALID_HANDLE_VALUE;
#else
  using Channel = int;
  const Channel noChannel = -1;
#endif

  std::string serverDirectory()
  {
#ifdef _WIN32
    char temp[MAX_PATH * 4];
    DWORD n = GetTempPathA(DWORD(sizeof temp), temp);
    return std::string(temp, n) + "kpp-server\\";
#else
    // (the user's own, not others': its sockets take requests to build and to run what a build runs)
    std::error_code ec;
    return (std::filesystem::temp_directory_path(ec) / ("kpp-server-" + std::to_string(getuid()))).string() + "/";
#endif
  }

  std::string logPath(const std::string& key) { return serverDirectory() + key + ".log"; }

#ifdef _WIN32
  // A server's copy of kpp, the image its process runs: kpp-server-KEY.exe, so that a process list names it a kpp
  // compile server (kovarex, 2026-11-16: a bare KEY.exe, "0ab01998d733abf5", read as a random hash). The copies an
  // older kpp made were KEY.exe; pruneServerDirectory and stopAllServers still know them.
  const char copyPrefix[] = "kpp-server-";
  std::string copyPath(const std::string& key) { return serverDirectory() + copyPrefix + key + ".exe"; }

  // The key a file of the server directory belongs to: KEY.log, KEY.args, KEY.exe.PID, kpp-server-KEY.exe.
  std::string keyOfFile(const std::string& name)
  {
    size_t from = name.compare(0, sizeof copyPrefix - 1, copyPrefix) == 0 ? sizeof copyPrefix - 1 : 0;
    return name.substr(from, name.find('.', from) - from);
  }
#endif

#ifdef _WIN32
  std::string errorText(DWORD error);
#endif

  // What a client did to get a server, step by step: printed when none could be reached, written into
  // the server's log when it started one.
  std::vector<std::string> startSteps;

  // How long a client waits for a server's pipe: 20 s for one it did not start, 120 s while the process it started runs (and
  // a stop, while the server it waits for is still starting). A server makes its pipe before anything else, so that wait is
  // the process's start alone, which a loaded machine can make long (Windows' scan of the new copy, the loader); building in
  // the client instead made the same cold full build and left the server cold, to make that build again at the next one (H,
  // 2026-11-12: servers.ps1's server came up after the client's 20 s, beside other work). A wait past waitNoteMs says so on
  // stderr, once.
  constexpr int connectWaitMs = 20000, startedServerWaitMs = 120000, waitNoteMs = 10000;

  // A wait for the server this client started, past waitNoteMs: one line on stderr saying what it waits for.
  void noteWaitingForServer(bool& told, std::chrono::steady_clock::time_point since, unsigned long process)
  {
    if (told || std::chrono::steady_clock::now() - since < std::chrono::milliseconds(waitNoteMs))
      return;
    told = true;
    fprintf(stderr, "kpp: waiting for the compile server this build started (process %lu), %d s so far\n", process, waitNoteMs / 1000);
    fflush(stderr);
  }

  // How long connectPipe sleeps before it asks for the server again: a started one is there after 5 to 20 ms (a sleep of 20 ms each
  // time, until 2026-12-30, was all of what the client waited for it), one that is not soon there is asked for less often.
  int pollMs(std::chrono::steady_clock::time_point start)
  {
    return std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100) ? 1 : 20;
  }

  // The seconds since start, as a log line has them ("1.25 s").
  std::string secondsSince(std::chrono::steady_clock::time_point start)
  {
    char text[32];
    snprintf(text, sizeof text, "%.2f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return text;
  }

  // KPP_SERVER_START_DELAY_MS (servers.ps1): a server waits that long before it makes its pipe, as a slow start on a loaded
  // machine does.
  void delayServerStartForTest()
  {
    if (const char* delay = getenv("KPP_SERVER_START_DELAY_MS"))
      std::this_thread::sleep_for(std::chrono::milliseconds(atoi(delay)));
  }

  // KEY.args: what a server builds, its working directory and arguments, each ended by a zero byte,
  // written by the client that starts it; stopServers finds a project's servers by them.
  std::string argumentsPath(const std::string& key) { return serverDirectory() + key + ".args"; }

  // The server's log: a line per event, with the time. Opened and closed per line, so that a crash
  // loses nothing (and the line about the crash is written from the crash handler).
  std::string serverLog;
  void logLine(const char* format, ...)
  {
    if (serverLog.empty())
      return;
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
#ifdef _WIN32
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (FILE* f = fopen(serverLog.c_str(), "ab"))
    {
      fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%lu] %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
              GetCurrentProcessId(), text);
      fclose(f);
    }
#else
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    tm t{};
    localtime_r(&now.tv_sec, &t);
    if (FILE* f = fopen(serverLog.c_str(), "ab"))
    {
      fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%d] %s\n", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec,
              int(now.tv_nsec / 1000000), host::processId(), text);
      fclose(f);
    }
#endif
  }

#ifdef _WIN32
  // The stack of a crash, a frame a line: the module and offset (resolvable with the module's map or
  // PDB later) and the function's name when the module has symbols.
  void logStack(CONTEXT* context)
  {
    HANDLE process = GetCurrentProcess(), thread = GetCurrentThread();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    CONTEXT c = *context;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = c.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = c.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = c.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    for (int n = 0; n < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &c, nullptr, SymFunctionTableAccess64,
                                          SymGetModuleBase64, nullptr) && frame.AddrPC.Offset; ++n)
    {
      DWORD64 address = frame.AddrPC.Offset;
      char module[MAX_PATH] = "?";
      HMODULE handle = nullptr;
      if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)address, &handle))
        GetModuleFileNameA(handle, module, sizeof module);
      const char* base = strrchr(module, '\\');
      char symbolBuffer[sizeof(SYMBOL_INFO) + 256] = {};
      auto* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolBuffer);
      symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
      symbol->MaxNameLen = 255;
      DWORD64 displacement = 0;
      bool named = SymFromAddr(process, address, &displacement, symbol);
      logLine("  %s+0x%llx %s", base ? base + 1 : module, (unsigned long long)(address - DWORD64(handle)), named ? symbol->Name : "");
    }
  }
#endif

  // The last line of a log, for a client whose server ended.
  std::string lastLogLine(const std::string& path)
  {
    std::string text;
    if (FILE* f = fopen(path.c_str(), "rb"))
    {
      char buffer[1 << 16];
      fseek(f, 0, SEEK_END);
      long size = ftell(f);
      fseek(f, std::max(0L, size - long(sizeof buffer)), SEEK_SET);
      size_t n = fread(buffer, 1, sizeof buffer, f);
      fclose(f);
      text.assign(buffer, n);
    }
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
      text.pop_back();
    size_t start = text.rfind('\n');
    return start == std::string::npos ? text : text.substr(start + 1);
  }

#ifdef _WIN32
  bool writeAll(HANDLE h, const void* data, size_t size)
  {
    const char* p = static_cast<const char*>(data);
    while (size)
    {
      DWORD n = 0;
      if (!WriteFile(h, p, DWORD(std::min<size_t>(size, 1 << 20)), &n, nullptr) || n == 0)
        return false;
      p += n;
      size -= n;
    }
    return true;
  }

  bool readAll(HANDLE h, void* data, size_t size)
  {
    char* p = static_cast<char*>(data);
    while (size)
    {
      DWORD n = 0;
      if (!ReadFile(h, p, DWORD(std::min<size_t>(size, 1 << 20)), &n, nullptr) || n == 0)
        return false;
      p += n;
      size -= n;
    }
    return true;
  }

  void closeChannel(Channel c) { CloseHandle(c); }
  int lastError() { return int(GetLastError()); }
#else
  // (MSG_NOSIGNAL: a client gone is a failed write, not SIGPIPE's end of the server)
  bool writeAll(int fd, const void* data, size_t size)
  {
    const char* p = static_cast<const char*>(data);
    while (size)
    {
      ssize_t n = send(fd, p, std::min<size_t>(size, 1 << 20), MSG_NOSIGNAL);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return false;
      p += n;
      size -= size_t(n);
    }
    return true;
  }

  bool readAll(int fd, void* data, size_t size)
  {
    char* p = static_cast<char*>(data);
    while (size)
    {
      ssize_t n = read(fd, p, std::min<size_t>(size, 1 << 20));
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return false;
      p += n;
      size -= size_t(n);
    }
    return true;
  }

  void closeChannel(Channel c) { close(c); }
  int lastError() { return errno; }
#endif

  void putU32(std::string& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
  void putString(std::string& out, const std::string& s)
  {
    putU32(out, uint32_t(s.size()));
    out += s;
  }
  bool readU32(Channel h, uint32_t& v) { return readAll(h, &v, 4); }
  bool readString(Channel h, std::string& s)
  {
    uint32_t n = 0;
    if (!readU32(h, n) || n > (1u << 28))
      return false;
    s.resize(n);
    return n == 0 || readAll(h, s.data(), n);
  }

#ifdef _WIN32
  std::string modulePath()
  {
    char path[MAX_PATH * 4];
    DWORD n = GetModuleFileNameA(nullptr, path, DWORD(sizeof path));
    return std::string(path, n);
  }

  std::string currentDirectory()
  {
    char path[MAX_PATH * 4];
    DWORD n = GetCurrentDirectoryA(DWORD(sizeof path), path);
    return std::string(path, n);
  }
#else
  std::string modulePath() { return host::executablePath().string(); }

  std::string currentDirectory()
  {
    std::error_code ec;
    return std::filesystem::current_path(ec).string();
  }
#endif

  // The key of a server: the kpp binary (path, size and time: a rebuilt kpp is another server),
  // the working directory and the arguments. A server only ever builds its own key's arguments,
  // so a changed flag or input list goes to another server, never to one holding older state.
  // --msvc-diagnostics is not in it: it changes no build, only the form the client prints a
  // diagnostic's place in (renderDiagnostics, source.hpp), so Visual Studio's builds and a terminal's
  // share one server and its kept build. Nor is --packages, a listing, whose build the server never
  // keeps or replays (main.cpp's compile).
  // A file's size and time of writing (or that it is missing): what tells a rebuilt or reinstalled
  // kpp from the one before, a changed output of a kept build from the one it left.
  std::string stampOf(const std::string& path)
  {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &a))
      return "missing";
    return std::to_string(a.nFileSizeLow) + " " + std::to_string(a.nFileSizeHigh) + " " + std::to_string(a.ftLastWriteTime.dwLowDateTime) + " " +
           std::to_string(a.ftLastWriteTime.dwHighDateTime);
#else
    struct stat a{};
    if (stat(path.c_str(), &a) != 0)
      return "missing";
    return std::to_string(a.st_size) + " " + std::to_string(modifiedTime(a).tv_sec) + " " + std::to_string(modifiedTime(a).tv_nsec);
#endif
  }

  // What kpp a client is, beside its file's stamp: its version and commit (docs/build.md, "Versions"). In the key, so
  // that a client never reaches a server of another kpp whatever the two files' stamps are: an install that keeps a
  // file's time, a copy of the same size (kovarex, 2026-11-21: Visual Studio's builds of a newly installed kpp kept
  // reaching the old one's server, which did not know qualifiednameof, until he ended it by hand).
  // KPP_SERVER_VERSION_TEST (servers.ps1) stands in for the version: another kpp of the same file.
  std::string kppIdentity()
  {
    const char* version = getenv("KPP_SERVER_VERSION_TEST");
    return std::string(version && *version ? version : kppVersion()) + " " + kppCommit();
  }

  std::string serverKey(const std::string& exe, const std::string& cwd, const std::vector<std::string>& args)
  {
    std::string text = "kpp server 2\n" + kppIdentity() + "\n" + exe + "\n" + stampOf(exe) + "\n";
    for (char c : cwd) // (Windows' file names ignore case; POSIX's do not: two directories there)
      text += host::pathsIgnoreCase ? char(tolower(static_cast<unsigned char>(c))) : c;
    for (size_t i = 0; i < args.size(); ++i)
    {
      const std::string& arg = args[i];
      if (arg == "--server-idle") // (how long the server stays: one server whatever it is)
        ++i;
      else if (arg != "--verify-incremental" && arg != "--msvc-diagnostics" && arg != "--packages") // a check of the server's build; the client's form; a listing
        text += std::string(1, '\0') + arg;
    }
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : text)
      h = (h ^ c) * 1099511628211ull;
    char hex[17];
    snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
    return hex;
  }

#ifdef _WIN32
  std::string pipeName(const std::string& key) { return "\\\\.\\pipe\\kpp-server-" + key; }

  // A Windows error in words, on one line.
  std::string errorText(DWORD error)
  {
    char text[256] = "";
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, text, sizeof text, nullptr);
    while (n > 0 && (text[n - 1] == '\r' || text[n - 1] == '\n' || text[n - 1] == '.'))
      text[--n] = 0;
    return "error " + std::to_string(error) + (n ? ", " + std::string(text) : std::string());
  }

  // Connects to the server's pipe, waiting while another client is being served. why, when given: the
  // reason it could not. server, when given: the process just started for it, whose early end (other
  // than losing the key to another server, exit 1) is the answer without waiting for the pipe; while it
  // runs, the wait is up to startedServerWaitMs, with a line on stderr past waitNoteMs.
  HANDLE connectPipe(const std::string& name, DWORD waitMs, std::string* why = nullptr, HANDLE server = nullptr)
  {
    auto start = std::chrono::steady_clock::now();
    bool told = false;
    for (;;)
    {
      HANDLE h = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (h != INVALID_HANDLE_VALUE)
        return h;
      DWORD error = GetLastError();
      if (error == ERROR_PIPE_BUSY)
      {
        WaitNamedPipeA(name.c_str(), NMPWAIT_WAIT_FOREVER); // a build is running: as long as it takes
        continue;
      }
      if (error == ERROR_ACCESS_DENIED && waitMs != 0)
      {
        // (no wait makes this one go away)
        if (why)
          *why = "access to the pipe " + name + " is denied: a server for these arguments runs as another user or elevated (a Visual Studio run as administrator?), and only it may use the pipe";
        return INVALID_HANDLE_VALUE;
      }
      if (server && WaitForSingleObject(server, 0) == WAIT_OBJECT_0)
      {
        DWORD code = 0;
        GetExitCodeProcess(server, &code);
        if (code != 1)
        {
          if (why)
          {
            char text[64];
            snprintf(text, sizeof text, "0x%lX", (unsigned long)code);
            *why = std::string("the server ended as it started, with exit code ") + text;
          }
          return INVALID_HANDLE_VALUE;
        }
        server = nullptr;
      }
      DWORD limit = server ? std::max<DWORD>(waitMs, startedServerWaitMs) : waitMs;
      if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(limit))
      {
        if (why)
          *why = "the pipe " + name + " could not be opened in " + std::to_string(limit / 1000) + " s (" + errorText(error) + "): the server did not create it";
        return INVALID_HANDLE_VALUE;
      }
      if (server)
        noteWaitingForServer(told, start, GetProcessId(server));
      Sleep(pollMs(start));
    }
  }

  // The server directory stays bounded: every key had its copy of kpp (kpp-server-KEY.exe, 42 MB with LLVM's
  // back end), and every rebuilt kpp and every set of arguments is a key, so nothing ever went: 4,044
  // copies, 53.3 GB, and 6,300 other files on 2026-11-04. Each server start removes what is more than
  // ten minutes old and in no one's use: a copy whose server has ended (a running server's copy is its
  // image, which Windows does not delete), then the files of a key whose copy is gone (KEY.log,
  // KEY.args) and what a verify or a copy left (verify.PID.out and .err, kpp-server-KEY.exe.PID). A copy that a
  // client is about to start is held open against deletion (startServer), and keep's files stay.
  void pruneServerDirectory(const std::string& dir, const std::string& keep)
  {
    const uint64_t margin = 10ull * 60 * 10000000; // ten minutes, in FILETIME's 100 ns
    FILETIME nowTime;
    GetSystemTimeAsFileTime(&nowTime);
    auto value = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
    uint64_t now = value(nowTime);
    std::vector<std::string> exes, others;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA((dir + "*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE)
    {
      startSteps.push_back("prune: the folder cannot be listed (" + errorText(GetLastError()) + ")");
      return;
    }
    size_t removed = 0, kept = 0;
    DWORD keptBecause = 0;
    auto remove = [&](const std::string& name)
    {
      if (DeleteFileA((dir + name).c_str()))
        ++removed;
      else
        ++kept, keptBecause = GetLastError();
    };
    do
    {
      if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        continue;
      std::string name = found.cFileName;
      std::string stem = keyOfFile(name);
      // (A copy's time of writing is its kpp's; when it was made is its creation.)
      if (stem == keep || now - std::max(value(found.ftCreationTime), value(found.ftLastWriteTime)) < margin)
        continue;
      bool exe = name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0;
      (exe ? exes : others).push_back(name);
    } while (FindNextFileA(search, &found));
    FindClose(search);
    for (const std::string& name : exes)
      remove(name);
    for (const std::string& name : others)
    {
      std::string stem = keyOfFile(name);
      if (GetFileAttributesA(copyPath(stem).c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesA((dir + stem + ".exe").c_str()) == INVALID_FILE_ATTRIBUTES) // (its server runs otherwise)
        remove(name);
    }
    startSteps.push_back("prune: " + std::to_string(removed) + " old file(s) removed, " + std::to_string(kept) + " not" + (kept ? " (a running server's copy is not; the last, " + errorText(keptBecause) + ")" : std::string()));
  }

  // Starts a server for the key. It runs from a copy of kpp in the temp directory, so that kpp
  // itself can be rebuilt while a server runs (Windows keeps a running executable locked).
  // why: the reason it could not start one. process: the server's, to be closed by the caller.
  bool startServer(const std::string& exe, const std::string& key, const std::string& cwd, std::string& why, HANDLE& process)
  {
    std::string dir = serverDirectory();
    if (CreateDirectoryA(dir.c_str(), nullptr))
      startSteps.push_back("folder: " + dir + ", created");
    else if (GetLastError() == ERROR_ALREADY_EXISTS)
      startSteps.push_back("folder: " + dir + ", already there");
    else
      startSteps.push_back("folder: " + dir + ", cannot be created (" + errorText(GetLastError()) + ")");
    pruneServerDirectory(dir, key);
    std::string copy = copyPath(key);
    // The copy is held open, without sharing its deletion, until its server runs from it: another
    // client's pruneServerDirectory cannot delete it in between.
    auto hold = [&] { return CreateFileA(copy.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); };
    HANDLE held = hold();
    // A copy already there is this kpp's (CopyFile keeps the file's size and time: the stamps are alike), else it goes:
    // never a server of another kpp from a copy an earlier one left under the key.
    if (held != INVALID_HANDLE_VALUE && stampOf(copy) != stampOf(exe))
    {
      CloseHandle(held);
      held = INVALID_HANDLE_VALUE;
      if (DeleteFileA(copy.c_str()))
        startSteps.push_back("copy: " + copy + " was another kpp's, deleted");
      else
      {
        why = copy + " is another kpp's and cannot be deleted (" + errorText(GetLastError()) + ")";
        startSteps.push_back("copy: " + why);
        return false;
      }
    }
    if (held != INVALID_HANDLE_VALUE)
      startSteps.push_back("copy: " + copy + " is already there");
    else
    {
      std::string part = copy + "." + std::to_string(GetCurrentProcessId());
      if (!CopyFileA(exe.c_str(), part.c_str(), FALSE))
      {
        why = "kpp could not be copied to " + part + " (" + errorText(GetLastError()) + ")";
        startSteps.push_back("copy: " + why);
        return false;
      }
      if (MoveFileA(part.c_str(), copy.c_str()))
        startSteps.push_back("copy: made " + copy);
      else
      {
        startSteps.push_back("copy: not moved into place (" + errorText(GetLastError()) + "; another client may have put it there first)");
        DeleteFileA(part.c_str()); // another client put it there first
      }
      held = hold();
      if (held == INVALID_HANDLE_VALUE)
        startSteps.push_back("copy: cannot be opened (" + errorText(GetLastError()) + ")");
    }
    // The kpp it was started from and that kpp's stamp, as the key has it: the server exits once
    // they differ (runServer).
    std::string command = "\"" + copy + "\" --serve " + key + " \"" + exe + "\" \"" + stampOf(exe) + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    // Out of the client's job if it may leave it: whatever waits for the client's process tree
    // (PowerShell's Start-Process -Wait) must not wait for the server too. A console of its own
    // without a window, not none (DETACHED_PROCESS): every process a build starts through
    // system() (cmd, clang, the linker) then shares it, where without one each was given a new
    // console, about 30 ms apiece (a small program's edit: clang 61 to 69 ms instead of 35 to 39,
    // the link 102 to 107 instead of 70 to 74).
    const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
    bool started = CreateProcessA(copy.c_str(), command.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, cwd.c_str(), &si, &pi);
    if (started)
      startSteps.push_back("start: process " + std::to_string(pi.dwProcessId) + ", out of the client's job");
    else
    {
      startSteps.push_back("start: out of the client's job refused (" + errorText(GetLastError()) + ")");
      started = CreateProcessA(copy.c_str(), command.data(), nullptr, nullptr, FALSE, flags, nullptr, cwd.c_str(), &si, &pi);
      if (started)
        startSteps.push_back("start: process " + std::to_string(pi.dwProcessId) + ", in the client's job");
    }
    DWORD startError = GetLastError();
    if (held != INVALID_HANDLE_VALUE)
      CloseHandle(held);
    if (!started)
    {
      why = copy + " could not be started (" + errorText(startError) + ")";
      startSteps.push_back("start: " + why);
      return false;
    }
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    return true;
  }
#else
  // KEY.sock: the server's socket. KEY.lock: held (flock, exclusive) by the key's server for as long
  // as it runs: the one server of a key, as Windows' first pipe instance is, and how a stop or a prune
  // tells a running server's files from an ended one's. KEY.starting: held by the client that starts
  // the server until it answers, so that a stop that comes meanwhile waits for it (stopKey).
  std::string pipeName(const std::string& key) { return serverDirectory() + key + ".sock"; }
  std::string lockPath(const std::string& key) { return serverDirectory() + key + ".lock"; }
  std::string startingPath(const std::string& key) { return serverDirectory() + key + ".starting"; }

  // Whether someone holds path's lock (a server running, a client starting one).
  bool lockHeld(const std::string& path)
  {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      return false;
    bool held = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    close(fd);
    return held;
  }

  // A server this client started: its process, and whether and how it ended (set by the thread that reaps it).
  struct StartedServer
  {
    pid_t pid = 0;
    std::atomic<bool> ended{false};
    std::atomic<int> status{0};
  };

  // Connects to the server's socket. A busy server accepts the next client when its build is done:
  // connect() is queued till then (listen's backlog), as Windows' WaitNamedPipe waits. why, when given:
  // the reason it could not. server, when given: the process just started for it, whose early end
  // (other than losing the key to another server, exit 1) is the answer without waiting; while it runs,
  // the wait is up to startedServerWaitMs, with a line on stderr past waitNoteMs.
  int connectPipe(const std::string& name, int waitMs, std::string* why = nullptr, const StartedServer* server = nullptr)
  {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (name.size() >= sizeof address.sun_path)
      return -1;
    memcpy(address.sun_path, name.c_str(), name.size() + 1);
    auto start = std::chrono::steady_clock::now();
    bool told = false;
    for (;;)
    {
      int fd = unixSocket();
      if (fd < 0)
        return -1;
      if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0)
        return fd;
      int error = errno;
      close(fd);
      if (server && server->ended)
      {
        int status = server->status;
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 1)
        {
          if (why)
            *why = WIFEXITED(status) ? "the server ended as it started, with exit code " + std::to_string(WEXITSTATUS(status))
                                     : "the server ended as it started, by signal " + std::to_string(WIFSIGNALED(status) ? WTERMSIG(status) : 0);
          return -1;
        }
        server = nullptr; // (another server has the key: its socket comes)
      }
      int limit = server ? std::max(waitMs, startedServerWaitMs) : waitMs;
      if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(limit))
      {
        if (why)
          *why = "the socket " + name + " could not be reached in " + std::to_string(limit / 1000) + " s (" + strerror(error) + "): the server did not create it";
        return -1;
      }
      if (server)
        noteWaitingForServer(told, start, (unsigned long)server->pid);
      std::this_thread::sleep_for(std::chrono::milliseconds(pollMs(start)));
    }
  }

  // What a prune removes (Windows' pruneServerDirectory): a key's files more than ten minutes old whose
  // server has ended (its KEY.lock held by no one), and what a verify left (verify.PID.*); keep's stay.
  void pruneServerDirectory(const std::string& dir, const std::string& keep)
  {
    std::error_code ec;
    auto now = std::filesystem::file_time_type::clock::now();
    std::vector<std::filesystem::path> gone;
    for (std::filesystem::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
    {
      std::string name = i->path().filename().string(), stem = name.substr(0, name.find('.'));
      std::error_code e2;
      if (stem == keep || now - i->last_write_time(e2) < std::chrono::minutes(10) || e2)
        continue;
      if (stem != "verify" && lockHeld(lockPath(stem)))
        continue;
      gone.push_back(i->path());
    }
    for (const std::filesystem::path& path : gone)
      std::filesystem::remove(path, ec);
  }

  // Starts a server for the key: kpp itself, in a session of its own (no copy: a running executable
  // can be replaced on POSIX), its streams the null device. The client holds KEY.starting meanwhile.
  // started: the process, for the client's wait (connectPipe).
  bool startServer(const std::string& exe, const std::string& key, const std::string& cwd, std::string& why, std::shared_ptr<StartedServer>& started)
  {
    std::string dir = serverDirectory();
    mkdir(dir.c_str(), 0700);
    pruneServerDirectory(dir, key);
    std::vector<std::string> argv{exe, "--serve", key, exe, stampOf(exe)};
    std::vector<char*> args;
    for (std::string& a : argv)
      args.push_back(a.data());
    args.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    for (int fd = 0; fd < 3; ++fd)
      posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", fd == 0 ? O_RDONLY : O_WRONLY, 0);
    posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    int error = posix_spawn(&pid, exe.c_str(), &actions, &attributes, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
      why = exe + " could not be started (" + strerror(error) + ")";
      startSteps.push_back("start: " + why);
      return false;
    }
    // (reaped by a thread of its own: the client may live on, and the server's end is no zombie)
    started = std::make_shared<StartedServer>();
    started->pid = pid;
    std::thread([started] {
      int status = 0;
      waitpid(started->pid, &status, 0);
      started->status = status;
      started->ended = true;
    }).detach();
    return true;
  }

  // The crash report's stack (Windows' logStack): a frame a line, its module and offset (resolvable
  // with addr2line later) and the function's name, demangled, where the module exports it (kpp is
  // linked with -rdynamic on POSIX). On an alternate stack each thread sets up (useCrashStack), so
  // that an overflowing build's stack is reported too.
  void useCrashStack()
  {
    static thread_local std::vector<char> alternate(size_t(1) << 16);
    stack_t s{};
    s.ss_sp = alternate.data();
    s.ss_size = alternate.size();
    sigaltstack(&s, nullptr);
  }

#endif

}

// A crash on purpose, for the test of the crash report (a request whose environment has
// KPP_SERVER_CRASH_TEST=1): a write through a null pointer in a function of its own, which the
// logged stack names (outside the anonymous namespace: its name is exported, -rdynamic).
[[gnu::noinline]] void kppServerCrashForTest()
{
  volatile int* nowhere = nullptr;
  *nowhere = 1;
}

namespace
{

#ifndef _WIN32
  // Whether process pid has ended. A server's parent is the system's first process, once the client that started it is gone; in a
  // container that is any program, which may never ask how its children ended: they stay as zombies, whose threads are all gone.
  bool hasEnded(pid_t pid)
  {
    if (kill(pid, 0) != 0 && errno == ESRCH)
      return true;
#ifdef __linux__
    std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
    std::string stat;
    std::getline(file, stat, '\0'); // (all of it; empty, not a throw, where the process has gone since it was asked for above)
    const size_t name = stat.rfind(')'); // (`PID (NAME) STATE`, sixteen numbers, then how many threads)
    if (name == std::string::npos)
      return false;
    std::istringstream fields(stat.substr(name + 1));
    std::string state, threads;
    fields >> state;
    for (int i = 0; i < 17; ++i)
      fields >> threads;
    return state == "Z" && threads == "1";
#else
    return false;
#endif
  }

  // Waits up to ms for process pid to end (another process's: polled); true when it has.
  bool waitForEnd(pid_t pid, int ms)
  {
    auto start = std::chrono::steady_clock::now();
    while (!hasEnded(pid))
    {
      if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(ms))
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
  }
#endif

  std::string requestHeader(uint32_t kind)
  {
    std::string out = "KPS1";
    putU32(out, kind);
    return out;
  }

  // What the server is doing for its current client: the pipe, and the build's stdout and stderr
  // redirected into pipes whose contents two threads forward as frames.
  struct Session
  {
#ifdef _WIN32
    ~Session() { CloseHandle(answeredEvent); }

    HANDLE client = INVALID_HANDLE_VALUE;
    std::mutex writeLock;
    HANDLE outRead = nullptr, errRead = nullptr;
#else
    int client = -1;
    std::mutex writeLock;
    int outRead = -1, errRead = -1;
    // answer()'s signal and the build thread's end, which runBuild waits for, whichever comes first;
    // shared with the thread, which may end after this session (a build's freeing goes on).
    struct Done
    {
      std::mutex mutex;
      std::condition_variable signal;
      bool answered = false;
    };
    std::shared_ptr<Done> done = std::make_shared<Done>();
#endif
    std::thread outForward, errForward;
    bool answered = false;
    bool clientLost = false; // a write to the client failed: it went away (the build goes on, unseen)
#ifdef _WIN32
    HANDLE answeredEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr); // set by answer()
#endif
    int exitCode = 0;
    std::string captured[2];     // what the build printed (stdout, stderr), kept for a replay (step 3a)
    bool muted = false;          // --verify-incremental's own build: captured, not sent
    bool verifying = false;      // that build is running: its end does not answer the client
    bool replayed = false;       // this request was answered from the kept build
    bool incremental = false;    // built from the kept build, its changed bodies checked again (step 3b)
    bool unchanged = false;      // that build found no file changed: the kept program left as it was
    bool verifyRequested = false; // --verify-incremental: the build's end does not answer, the check does
    bool drained = false;        // its output is all captured (the forwarders have ended)
    bool keep = false;           // this build's result is kept (replayBuild found nothing to replay)
    bool local = false;          // a build of this process's own (buildInThisProcess): no client
    std::vector<std::string> notes; // its logBuildNote lines (a local build has no log of its own)
    uint64_t fingerprint = 0;
    std::vector<std::string> outputs;
    std::function<std::vector<std::string>()> left; // the files the build leaves (replayBuild's)
  };
  Session* session = nullptr;
  size_t builds = 0, queries = 0;
  std::atomic<bool> busy{false};
  std::atomic<int64_t> lastActivity{0};
  std::atomic<size_t> arrivals{0}; // the clients that reached the server, counted before it takes each (runServer)

  // Once the server has waited this long after a request, the allocator's free memory goes back to the system
  // (allocator.hpp): what a build's threads freed stays mapped otherwise. After the request's own freeing, which
  // goes on for some seconds past its answer, and outside every lock: a client that comes does not wait for it.
  const int64_t trimAfterSeconds = 30;
  const size_t trimKeepBytes = size_t(256) << 20;
  std::atomic<int64_t> trimmedActivity{-1};

  int64_t nowSeconds();

  void trimWhenWaiting()
  {
    int64_t activity = lastActivity;
    if (busy || nowSeconds() - activity < trimAfterSeconds || trimmedActivity == activity)
      return;
    trimmedActivity = activity;
    size_t bytes = allocator::trim(trimKeepBytes);
    logLine("waited %llds: %zu MB of free memory given back", (long long)trimAfterSeconds, bytes >> 20);
  }

  int64_t nowSeconds()
  {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  bool sendFrame(Session& s, uint8_t type, const void* data, uint32_t size)
  {
    std::lock_guard lock(s.writeLock);
    if (s.local)
      return true;
    if (s.clientLost)
      return false;
    char head[5];
    head[0] = char(type);
    memcpy(head + 1, &size, 4);
    if (writeAll(s.client, head, 5) && (size == 0 || writeAll(s.client, data, size)))
      return true;
    s.clientLost = true;
    logLine("build %zu: the client went away (write failed, error %lu)", builds, (unsigned long)lastError());
    return false;
  }

#ifdef _WIN32
  void forward(Session& s, HANDLE from, uint8_t type)
  {
    char buffer[1 << 16];
    for (;;)
    {
      DWORD n = 0;
      if (!ReadFile(from, buffer, DWORD(sizeof buffer), &n, nullptr) || n == 0)
        return;
#else
  void forward(Session& s, int from, uint8_t type)
  {
    char buffer[1 << 16];
    for (;;)
    {
      ssize_t n = read(from, buffer, sizeof buffer);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return;
#endif
      {
        std::lock_guard lock(s.writeLock);
        s.captured[type == stderrFrame].append(buffer, n);
        if (s.muted)
          continue;
      }
      sendFrame(s, type, buffer, n);
    }
  }

  // Points stdout at descriptor out and stderr at err: the streams' own descriptors, descriptors 1
  // and 2 (which the CRT hands to the processes system() starts) and the process's standard
  // handles (which those processes inherit).
#ifdef _WIN32
  void pointStreams(int out, int err)
  {
    int outFd = _fileno(stdout), errFd = _fileno(stderr);
    _dup2(out, outFd);
    _dup2(err, errFd);
    if (outFd != 1 && errFd != 1)
      _dup2(out, 1);
    if (outFd != 2 && errFd != 2)
      _dup2(err, 2);
    SetStdHandle(STD_OUTPUT_HANDLE, HANDLE(_get_osfhandle(outFd)));
    SetStdHandle(STD_ERROR_HANDLE, HANDLE(_get_osfhandle(errFd)));
  }
  int openNull() { return _open("NUL", _O_WRONLY | _O_BINARY); }
#else
  // (descriptors 1 and 2: stdout's and stderr's, and what the processes system() starts inherit)
  void pointStreams(int out, int err)
  {
    dup2(out, 1);
    dup2(err, 2);
  }
  int openNull() { return open("/dev/null", O_WRONLY | O_CLOEXEC); }
#endif

  // Points the process's stdout and stderr (the CRT's descriptors 1 and 2 and the handles child
  // processes inherit, clang's included) at new pipes, and starts forwarding them.
  bool redirectOutput(Session& s)
  {
#ifndef _WIN32
    int outPipe[2], errPipe[2];
    if (pipeNotInherited(outPipe) != 0)
      return false;
    if (pipeNotInherited(errPipe) != 0)
    {
      close(outPipe[0]), close(outPipe[1]);
      return false;
    }
    s.outRead = outPipe[0], s.errRead = errPipe[0];
    pointStreams(outPipe[1], errPipe[1]); // (dup2's copies are inherited; the pipes' own ends are not)
    close(outPipe[1]);
    close(errPipe[1]);
    s.outForward = std::thread(forward, std::ref(s), s.outRead, stdoutFrame);
    s.errForward = std::thread(forward, std::ref(s), s.errRead, stderrFrame);
    return true;
#else
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE outWrite = nullptr, errWrite = nullptr;
    if (!CreatePipe(&s.outRead, &outWrite, &inherit, 1 << 16) || !CreatePipe(&s.errRead, &errWrite, &inherit, 1 << 16))
      return false;
    SetHandleInformation(s.outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(s.errRead, HANDLE_FLAG_INHERIT, 0);
    int out = _open_osfhandle(intptr_t(outWrite), _O_BINARY | _O_WRONLY);
    int err = _open_osfhandle(intptr_t(errWrite), _O_BINARY | _O_WRONLY);
    pointStreams(out, err);
    _close(out);
    _close(err);
    s.outForward = std::thread(forward, std::ref(s), s.outRead, stdoutFrame);
    s.errForward = std::thread(forward, std::ref(s), s.errRead, stderrFrame);
    return true;
#endif
  }

  // The previous build of this server's arguments, for a request whose inputs are as they were
  // (step 3a): what it printed, its exit code, and the stamps of the files it wrote.
  struct KeptBuild
  {
    bool valid = false;
    uint64_t fingerprint = 0;
    std::string out, err;
    int exitCode = 0;
    std::vector<std::string> outputs;
    std::vector<std::string> left, stamps; // every file it left, and each one's stamp then
    std::unordered_map<std::string, size_t> places; // each one's place by its path in normal form (leftAsKept, asked of every module's)
  };
  KeptBuild kept;
  bool replayOff = false; // --verify-incremental's build from scratch

  void keepBuild(Session& s, int exitCode)
  {
    kept.valid = true;
    kept.fingerprint = s.fingerprint;
    kept.out = s.captured[0];
    kept.err = s.captured[1];
    kept.exitCode = exitCode;
    kept.outputs = s.outputs;
    kept.left = s.left ? s.left() : s.outputs;
    kept.stamps.clear();
    kept.places.clear();
    for (const std::string& o : kept.left)
    {
      kept.places.emplace(std::filesystem::path(o).lexically_normal().string(), kept.stamps.size());
      kept.stamps.push_back(stampOf(o));
    }
  }

  // Ends the forwarding of the build's output once all of it is through (captured and sent).
  void drain(Session& s)
  {
    if (s.drained)
      return;
    s.drained = true;
    fflush(stdout);
    fflush(stderr);
    int nul = openNull();
    pointStreams(nul, nul);
#ifdef _WIN32
    _close(nul);
#else
    close(nul);
#endif
    // The pipes' last write ends are closed now (clang's closed with clang): the forwarders end.
    if (s.outForward.joinable())
      s.outForward.join();
    if (s.errForward.joinable())
      s.errForward.join();
#ifdef _WIN32
    CloseHandle(s.outRead);
    CloseHandle(s.errRead);
#else
    close(s.outRead);
    close(s.errRead);
#endif
  }

  // Sends the build's exit code once everything it printed is through, and lets the client go.
  void answer(Session& s, int exitCode)
  {
    if (s.answered)
      return;
    s.answered = true;
    drain(s);
    if (s.keep)
      keepBuild(s, exitCode);
    sendFrame(s, exitFrame, &exitCode, 4);
#ifdef _WIN32
    if (!s.local)
    {
      FlushFileBuffers(s.client);
      DisconnectNamedPipe(s.client);
    }
    s.exitCode = exitCode;
    SetEvent(s.answeredEvent);
#else
    if (!s.local)
      shutdown(s.client, SHUT_RDWR); // (the client has its exit code; the socket closes once served)
    std::lock_guard lock(s.done->mutex);
    s.exitCode = exitCode;
    s.done->answered = true;
    s.done->signal.notify_all();
#endif
  }

  // The client's environment for the build (TMP, which holds the C import cache, LIB and INCLUDE
  // for clang's link, KPP_CLANG...): what the server has and the client has not is removed.
#ifndef _WIN32
  // POSIX: the block is NAME=VALUE entries, each ended by a zero byte (clientEnvironment).
  void applyEnvironment(const std::string& block)
  {
    std::vector<std::string> wanted;
    for (size_t at = 0, end; at < block.size() && (end = block.find('\0', at)) != std::string::npos; at = end + 1)
      if (end > at && block[at] != '=')
        wanted.push_back(block.substr(at, end - at));
    std::vector<std::string> present;
    for (char** e = environ; e && *e; ++e)
      present.push_back(std::string(*e).substr(0, std::string(*e).find('=')));
    for (const std::string& name : present)
    {
      bool kept = false;
      for (const std::string& w : wanted)
        kept = kept || w.compare(0, w.find('='), name) == 0;
      if (!kept)
        unsetenv(name.c_str());
    }
    for (const std::string& entry : wanted)
    {
      size_t eq = entry.find('=');
      if (eq != std::string::npos)
        setenv(entry.substr(0, eq).c_str(), entry.c_str() + eq + 1, 1);
    }
  }

  // This process's environment as a request carries it.
  std::string clientEnvironment()
  {
    std::string out;
    for (char** e = environ; e && *e; ++e)
      out.append(*e).push_back('\0');
    return out;
  }
#else
  void applyEnvironment(const std::string& block)
  {
    std::vector<std::wstring> wanted;
    const wchar_t* p = reinterpret_cast<const wchar_t*>(block.data());
    const wchar_t* end = p + block.size() / sizeof(wchar_t);
    while (p < end && *p)
    {
      std::wstring entry(p);
      p += entry.size() + 1;
      if (!entry.empty() && entry[0] != L'=')
        wanted.push_back(entry);
    }
    std::vector<std::wstring> present;
    if (wchar_t* own = GetEnvironmentStringsW())
    {
      for (const wchar_t* q = own; *q; q += wcslen(q) + 1)
        if (*q != L'=')
          present.push_back(q);
      FreeEnvironmentStringsW(own);
    }
    auto nameOf = [](const std::wstring& entry) { return entry.substr(0, entry.find(L'=')); };
    for (const std::wstring& entry : present)
    {
      std::wstring name = nameOf(entry);
      bool kept = false;
      for (const std::wstring& w : wanted)
        kept = kept || _wcsicmp(nameOf(w).c_str(), name.c_str()) == 0;
      if (!kept)
      {
        _wputenv_s(name.c_str(), L"");
        SetEnvironmentVariableW(name.c_str(), nullptr);
      }
    }
    for (const std::wstring& entry : wanted)
    {
      size_t eq = entry.find(L'=');
      if (eq == std::wstring::npos)
        continue;
      std::wstring name = entry.substr(0, eq), value = entry.substr(eq + 1);
      _wputenv_s(name.c_str(), value.c_str());
      SetEnvironmentVariableW(name.c_str(), value.c_str());
    }
  }

  std::string clientEnvironment()
  {
    std::string environment;
    if (wchar_t* block = GetEnvironmentStringsW())
    {
      const wchar_t* q = block;
      while (*q)
        q += wcslen(q) + 1;
      environment.assign(reinterpret_cast<const char*>(block), (q - block + 1) * sizeof(wchar_t));
      FreeEnvironmentStringsW(block);
    }
    return environment;
  }
#endif

  struct BuildJob
  {
    CompileFunction compile;
    std::vector<std::string> args;
    int result = 1;
    std::atomic<bool> released{false};
  };

  // One build, on a thread of its own: thread-local state (the resolver's, the evaluator's) starts
  // fresh as in a new process, and the stack is the compiler's (host::compilerStack), as every thread's.
  // When the build has answered its client (buildDone), what is left is freeing what it built
  // (about 10 s on the full game): the next request is served meanwhile, the thread finishing on
  // its own. Whoever of the two lets go of the job last deletes it.
#ifndef _WIN32
  // POSIX: a pthread of the compiler's stack; the build's end and answer() each signal the session.
  int runBuild(CompileFunction compile, std::vector<std::string> args, Session& s)
  {
    struct Run
    {
      BuildJob* job;
      std::shared_ptr<Session::Done> done;
      std::shared_ptr<bool> finished; // (this run's own: --verify-incremental runs a second build in the session)
    };
    BuildJob* job = new BuildJob{compile, std::move(args)};
    auto finished = std::make_shared<bool>(false);
    auto* run = new Run{job, s.done, finished};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, host::compilerStack);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    int error = pthread_create(&thread, &attributes, [](void* p) -> void*
    {
      Run* r = static_cast<Run*>(p);
      useCrashStack(); // (its own: a build's stack overflow is reported)
      BuildJob* j = r->job;
      std::vector<char*> argv;
      for (std::string& a : j->args)
        argv.push_back(a.data());
      argv.push_back(nullptr);
      j->result = j->compile(int(argv.size() - 1), argv.data());
      {
        std::lock_guard lock(r->done->mutex);
        *r->finished = true;
        r->done->signal.notify_all();
      }
      if (j->released.exchange(true))
        delete j;
      delete r;
      return nullptr;
    }, run);
    pthread_attr_destroy(&attributes);
    if (error != 0)
    {
      delete run;
      delete job;
      return 1;
    }
    int result;
    {
      std::unique_lock lock(s.done->mutex);
      s.done->signal.wait(lock, [&] { return *finished || (!s.verifying && s.done->answered); });
      result = *finished ? job->result : s.exitCode;
    }
    if (job->released.exchange(true))
      delete job;
    return result;
  }
#else
  int runBuild(CompileFunction compile, std::vector<std::string> args, Session& s)
  {
    BuildJob* job = new BuildJob{compile, std::move(args)};
    HANDLE thread = CreateThread(nullptr, host::compilerStack, [](void* p) -> DWORD
    {
      BuildJob* j = static_cast<BuildJob*>(p);
      std::vector<char*> argv;
      for (std::string& a : j->args)
        argv.push_back(a.data());
      argv.push_back(nullptr);
      j->result = j->compile(int(argv.size() - 1), argv.data());
      if (j->released.exchange(true))
        delete j;
      return 0;
    }, job, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread)
    {
      delete job;
      return 1;
    }
    HANDLE both[2] = {thread, s.answeredEvent};
    DWORD which = WaitForMultipleObjects(s.verifying ? 1 : 2, both, FALSE, INFINITE);
    int result = which == WAIT_OBJECT_0 ? job->result : s.exitCode;
    CloseHandle(thread);
    if (job->released.exchange(true))
      delete job;
    return result;
  }
#endif

  // What a build printed, without what differs from run to run by design (timings and rates, wait
  // counts, the interned types' count, whether the C import came from its cache, how many objects the
  // back end made while codegen ran, how many objects came from KPP_OBJECT_CACHE or the build's earlier
  // objects (EXE.versions), and so how many functions TPDE and LLVM compiled, the AST's memory: a kept file
  // reports the bytes of its parse, a few more or less than a fresh one's, and the sum then rounds the other way).
  std::string normalized(const std::string& text)
  {
    static const std::regex seconds("[0-9]+\\.[0-9]+ s\\b"), rates("\\([0-9.]+ [MG]?B/s[^)]*\\)"), lines("\\([0-9.]+ M lines/s\\)"),
      waits("\\([0-9]+ requests, [0-9]+ waits\\)"), unchanged("[0-9]+ unchanged"), during(", [0-9]+ during codegen"), types("^check: +[0-9]+ distinct types"),
      cached(" \\(cached\\)$"), astMemory("AST memory: [0-9.]+ MB"),
      taken(", [0-9]+ of them (from KPP_OBJECT_CACHE|an earlier build's \\([^)]*\\))"), compiled("TPDE [0-9]+ functions, LLVM [0-9]+");
    std::string out;
    size_t start = 0;
    while (start < text.size())
    {
      size_t end = text.find('\n', start);
      std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
      start = end == std::string::npos ? text.size() : end + 1;
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      line = std::regex_replace(line, seconds, "_ s");
      line = std::regex_replace(line, rates, "(_)");
      line = std::regex_replace(line, lines, "(_)");
      line = std::regex_replace(line, waits, "(_)");
      line = std::regex_replace(line, unchanged, "_ unchanged"); // the object cache's state, not the build's
      line = std::regex_replace(line, taken, ""); // (and where they came from: the caches' state too)
      line = std::regex_replace(line, compiled, "TPDE _ functions, LLVM _"); // (those of the modules compiled)
      line = std::regex_replace(line, during, ""); // (step 4's P2; a server's incremental build streams none)
      line = std::regex_replace(line, types, "check:");
      line = std::regex_replace(line, cached, "");
      line = std::regex_replace(line, astMemory, "AST memory: _ MB");
      out += line + "\n";
    }
    return out;
  }

  // What a build wrote, for comparing two builds: an IR file's bytes, an executable's modules'
  // hashes (the executable itself carries the link's time).
  std::string writtenContents(const std::vector<std::string>& outputs)
  {
    std::string out;
    auto read = [](const std::string& path, std::string& into)
    {
      FILE* f = fopen(path.c_str(), "rb");
      if (!f)
        return false;
      char buffer[1 << 16];
      for (size_t n; (n = fread(buffer, 1, sizeof buffer, f)) > 0;)
        into.append(buffer, n);
      fclose(f);
      return true;
    };
    for (const std::string& o : outputs)
    {
      out += o + "\n";
      if (o.size() > 3 && o.compare(o.size() - 3, 3, ".ll") == 0)
        read(o, out);
      else
        for (int k = 0; read(o + "." + std::to_string(k) + ".hash", out); ++k)
          out += "\n";
    }
    return out;
  }

  // The first line two texts differ in, for the report.
  std::string firstDifference(const std::string& a, const std::string& b)
  {
    size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i])
      ++i;
    size_t from = a.rfind('\n', i == 0 ? 0 : i - 1);
    from = from == std::string::npos ? 0 : from + 1;
    auto lineAt = [&](const std::string& t) { size_t e = t.find('\n', from); return t.substr(from, e == std::string::npos ? std::string::npos : e - from); };
    return "kept: \"" + lineAt(a) + "\", from scratch: \"" + lineAt(b) + "\"";
  }

  // --verify-incremental after a replayed build: builds the same arguments from scratch in this
  // server (its output into files, not to the client) and compares what both printed and wrote.
  bool verifyReplay(Session& s, CompileFunction compile, std::vector<std::string> args, int builtExit)
  {
    // What the request's build printed: the kept build's when it was replayed, else its own (drained).
    const std::string& printedOut = s.replayed ? kept.out : s.captured[0];
    const std::string& printedErr = s.replayed ? kept.err : s.captured[1];
    std::vector<std::string> outputs = s.replayed ? kept.outputs : s.outputs;
    std::string before = writtenContents(outputs);
    fflush(stdout);
    fflush(stderr);
    // (Named by the server's process: other servers verify at the same time, in other threads' builds.)
    std::string own = serverDirectory() + "verify." + std::to_string(host::processId());
    std::string outPath = own + ".out", errPath = own + ".err";
#ifdef _WIN32
    int savedOut = _dup(_fileno(stdout)), savedErr = _dup(_fileno(stderr));
    int out = _open(outPath.c_str(), _O_CREAT | _O_TRUNC | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    int err = _open(errPath.c_str(), _O_CREAT | _O_TRUNC | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    pointStreams(out, err);
    _close(out);
    _close(err);
#else
    int savedOut = fcntl(1, F_DUPFD_CLOEXEC, 3), savedErr = fcntl(2, F_DUPFD_CLOEXEC, 3);
    int out = open(outPath.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
    int err = open(errPath.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
    pointStreams(out, err);
    close(out);
    close(err);
#endif
    replayOff = true;
    s.verifying = true;
    int fresh = runBuild(compile, std::move(args), s);
    s.verifying = false;
    replayOff = false;
    fflush(stdout);
    fflush(stderr);
    pointStreams(savedOut, savedErr);
#ifdef _WIN32
    _close(savedOut);
    _close(savedErr);
#else
    close(savedOut);
    close(savedErr);
#endif
    auto slurp = [](const std::string& path)
    {
      std::string text;
      if (FILE* f = fopen(path.c_str(), "rb"))
      {
        char buffer[1 << 16];
        for (size_t n; (n = fread(buffer, 1, sizeof buffer, f)) > 0;)
          text.append(buffer, n);
        fclose(f);
      }
      return text;
    };
    std::string problem;
    std::string keptOut = normalized(printedOut), freshOut = normalized(slurp(outPath));
    std::string keptErr = normalized(printedErr), freshErr = normalized(slurp(errPath));
    remove(outPath.c_str()); // (read: 868 pairs were left in the server directory)
    remove(errPath.c_str());
    std::string after = writtenContents(outputs);
    if (fresh != builtExit)
      problem = "exit code " + std::to_string(builtExit) + " kept, " + std::to_string(fresh) + " from scratch; " + firstDifference(keptErr, freshErr);
    else if (keptOut != freshOut)
      problem = "stdout differs: " + firstDifference(keptOut, freshOut);
    else if (keptErr != freshErr)
      problem = "stderr differs: " + firstDifference(keptErr, freshErr);
    else if (before != after)
      problem = "what it wrote differs (" + std::to_string(before.size()) + " and " + std::to_string(after.size()) + " bytes compared)";
    logLine("build %zu: --verify-incremental: %s", builds, problem.empty() ? "the same as from scratch" : problem.c_str());
    if (problem.empty())
      return true;
    std::string message = "kpp: --verify-incremental: the server's build is not what a build from scratch gives: " + problem + "\n";
    sendFrame(s, stderrFrame, message.data(), uint32_t(message.size())); // (the build's streams are drained)
    return false;
  }

  // Serves one client. Returns false when the client asked the server to stop.
  bool serveClient(Channel client, CompileFunction compile)
  {
    Session s;
    s.client = client;
    char magic[4];
    uint32_t kind = 0;
    if (!readAll(client, magic, 4) || memcmp(magic, "KPS1", 4) != 0 || !readU32(client, kind))
    {
      logLine("a client sent no request");
      return true;
    }
    uint32_t self = uint32_t(host::processId());
    sendFrame(s, processFrame, &self, 4); // so that a client that loses the server can wait for it to end
    if (kind == stopRequest)
    {
      logLine("stopped by a client");
      int zero = 0;
      sendFrame(s, exitFrame, &zero, 4);
#ifdef _WIN32
      FlushFileBuffers(client);
#endif
      return false;
    }
    std::string exe, cwd, environment;
    uint32_t argc = 0;
    if (!readString(client, exe) || !readString(client, cwd) || !readU32(client, argc) || argc > 100000)
      return true;
    std::vector<std::string> args{exe};
    for (uint32_t i = 0; i < argc; ++i)
    {
      std::string a;
      if (!readString(client, a))
        return true;
      args.push_back(std::move(a));
    }
    std::string tool, toolArguments; // (a query's)
    if (!readString(client, environment) || (kind == queryRequest && (!readString(client, tool) || !readString(client, toolArguments))))
    {
      logLine("a client's request was cut short");
      return true;
    }
    if (kind == queryRequest)
      logLine("query %zu: %s %.300s, in %s", ++queries, tool.c_str(), toolArguments.c_str(), cwd.c_str());
    else
    {
      logLine("build %zu: %u arguments, in %s, the last %s", ++builds, argc, cwd.c_str(), args.back().c_str());
      // --server-idle MINUTES: this build's, until the next build's (one without it: the setting's, or an hour). The
      // build checks the value itself.
      int64_t asked = -1;
      for (size_t i = 1; i + 1 < args.size(); ++i)
        if (args[i] == "--server-idle")
        {
          char* end = nullptr;
          long minutes = strtol(args[i + 1].c_str(), &end, 10);
          asked = end != args[i + 1].c_str() && !*end && minutes >= 0 && minutes <= 10080 ? int64_t(minutes) * 60 : -1;
        }
      askedIdleSeconds = asked;
    }
    applyEnvironment(environment);
    if (const char* crash = getenv("KPP_SERVER_CRASH_TEST"); crash && strcmp(crash, "1") == 0)
    {
      logLine("build %zu: KPP_SERVER_CRASH_TEST: crashing on purpose", builds);
      kppServerCrashForTest();
    }
#ifdef _WIN32
    SetCurrentDirectoryA(cwd.c_str());
#else
    if (chdir(cwd.c_str()) != 0) // (never a build in another directory)
    {
      logLine("build %zu: cannot enter %s", builds, cwd.c_str());
      std::string message = "kpp server: cannot enter " + cwd + ": " + strerror(errno) + "\n";
      sendFrame(s, stderrFrame, message.data(), uint32_t(message.size()));
      int one = 1;
      sendFrame(s, exitFrame, &one, 4);
      return true;
    }
#endif
    // A query (docs/code-queries.md): its check is a build of this process's own (buildInThisProcess, its
    // output kept for the answer), and the answer is sent as the client's stdout.
    if (kind == queryRequest)
    {
      auto started = std::chrono::steady_clock::now();
      std::string self = args[0], answer;
      args.erase(args.begin());
      // kpp's own files (stdlib, projectlib: the project's description and its check read them) are beside the kpp
      // the client ran, not beside this server's copy of it (Windows: startServer). Set once, before any of its
      // queries' checks runs: every client of a server runs the one kpp its key names.
      if (compilerPath() != std::filesystem::path(self))
        setCompilerPath(self);
      int code = answerQuery(compile, self, args, tool, toolArguments, answer);
      for (size_t at = 0; at < answer.size(); at += 1 << 20) // (in frames of up to a MB)
        sendFrame(s, stdoutFrame, answer.data() + at, uint32_t(std::min<size_t>(answer.size() - at, 1 << 20)));
      sendFrame(s, exitFrame, &code, 4);
      logLine("query %zu done, exit %d, %s", queries, code, secondsSince(started).c_str());
      return true;
    }
    if (!redirectOutput(s))
    {
      const char* message = "kpp server: cannot redirect the build's output\n";
      sendFrame(s, stderrFrame, message, uint32_t(strlen(message)));
      int one = 1;
      sendFrame(s, exitFrame, &one, 4);
      return true;
    }
    session = &s;
    bool verify = std::find(args.begin(), args.end(), "--verify-incremental") != args.end();
    s.verifyRequested = verify;
    std::vector<std::string> again = args;
    int result = runBuild(compile, std::move(args), s);
    if (verify && (s.replayed || s.incremental))
    {
      drain(s);
      if (!verifyReplay(s, compile, std::move(again), result))
        result = 1;
    }
    answer(s, result); // if the build did not answer itself (usage errors, --dump, a replay)
    session = nullptr;
    logLine("build %zu done, exit %d%s", builds, result, s.clientLost ? " (its client went away before the answer)" : "");
    return true;
  }

  std::vector<std::string> argumentsOf(int argc, char** argv)
  {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
      args.push_back(argv[i]);
    return args;
  }
}

bool servingBuild() { return session != nullptr; }

int buildInThisProcess(CompileFunction compile, std::vector<std::string> args, std::string& out, std::string& err, std::vector<std::string>* notes,
                       bool* programKept)
{
  Session s;
  s.local = true;
  s.muted = true; // what it prints is captured for the caller, sent to no client
  if (!redirectOutput(s))
  {
    err = "kpp: cannot redirect the build's output\n";
    return 1;
  }
  session = &s;
  ++builds;
  int result = runBuild(compile, std::move(args), s);
  answer(s, result); // if the build did not answer itself (usage errors, a replay)
  session = nullptr;
  out = s.captured[0];
  err = s.captured[1];
  if (notes)
  {
    std::lock_guard lock(s.writeLock);
    *notes = s.notes;
  }
  if (programKept)
    *programKept = s.replayed || s.unchanged;
  return result;
}

void logServerLine(const std::string& line) { logLine("%s", line.c_str()); }

bool replayDisabled() { return replayOff; }

void noteIncrementalBuild(bool unchanged)
{
  if (!session)
    return;
  session->incremental = true;
  session->unchanged = unchanged;
}

void logBuildNote(const std::string& note)
{
  if (session && session->local)
  {
    std::lock_guard lock(session->writeLock);
    session->notes.push_back(note);
  }
  else if (session)
    logLine("build %zu: %s", builds, plainDiagnostic(note).c_str()); // (a place in it, marked: as a terminal writes it)
}

// The variables no build reads that change between builds anyway: Visual Studio's own, which it sets
// for each build (VSTEL_CurrentSolutionBuildID) or each devenv (VSTEL_SolutionSessionID,
// ServiceHub*, VsPerMonitorDpiAwarenessEnabled.<pid>). With them in the fingerprint, no build from
// Visual Studio was ever a replay: each one with nothing changed checked and linked again, about 0.5 s
// instead of 0.08 s (thread K on PC-OBYVAK, 2026-11-05). Every other variable counts (TMP, PATH, LIB,
// INCLUDE, KPP_*...): one left out wrongly would make a replay of a build that differs.
#ifdef _WIN32
static bool readByNoBuild(const wchar_t* entry)
{
  auto startsWith = [&](const wchar_t* prefix) { return _wcsnicmp(entry, prefix, wcslen(prefix)) == 0; };
  return startsWith(L"VSTEL_") || startsWith(L"ServiceHub") || startsWith(L"VsPerMonitorDpiAwarenessEnabled");
}

std::string environmentBlock()
{
  std::string out;
  if (wchar_t* block = GetEnvironmentStringsW())
  {
    for (const wchar_t* q = block; *q; q += wcslen(q) + 1)
      if (!readByNoBuild(q))
        out.append(reinterpret_cast<const char*>(q), (wcslen(q) + 1) * sizeof(wchar_t));
    FreeEnvironmentStringsW(block);
  }
  return out;
}
#else
std::string environmentBlock() { return clientEnvironment(); } // (every variable counts)
#endif

bool replayBuild(uint64_t fingerprint, const std::vector<std::string>& outputs, const std::function<std::vector<std::string>()>& left,
                 bool headersUnchanged, int& exitCode)
{
  if (!session || replayOff)
    return false;
  // Every file the kept build left, as it left it: one removed (an output directory deleted under a
  // live server, one module's object) is built again, never reported built (kovarex, 2026-11-02).
  bool same = kept.valid && kept.fingerprint == fingerprint && headersUnchanged && kept.outputs == outputs;
  if (same)
    same = (left ? left() : outputs) == kept.left;
  for (size_t i = 0; same && i < kept.left.size(); ++i)
    same = stampOf(kept.left[i]) == kept.stamps[i];
  if (!same)
  {
    session->keep = true; // this build's result is what the next one compares with
    session->fingerprint = fingerprint;
    session->outputs = outputs;
    session->left = left;
    return false;
  }
  fwrite(kept.out.data(), 1, kept.out.size(), stdout);
  fwrite(kept.err.data(), 1, kept.err.size(), stderr);
  fflush(stdout);
  fflush(stderr);
  session->replayed = true;
  logLine("build %zu: no input changed, the previous build's output sent again", builds);
  exitCode = kept.exitCode;
  return true;
}

void forgetReplay() { kept.valid = false; }

bool leftAsKept(const std::string& path)
{
  if (!kept.valid)
    return false;
  auto place = kept.places.find(std::filesystem::absolute(path).lexically_normal().string());
  if (place == kept.places.end())
    return false;
  const std::string& stamp = kept.stamps[place->second];
  return stamp != "missing" && stampOf(kept.left[place->second]) == stamp; // (one that was gone already when the build ended is not left)
}

void buildDone(int exitCode)
{
  if (session && (session->verifying || session->verifyRequested))
  {
    fflush(stdout); // --verify-incremental's build from scratch: the request's own build answers
    fflush(stderr);
    return;
  }
  if (session)
  {
    answer(*session, exitCode);
    return;
  }
  fflush(stdout);
  fflush(stderr);
  host::sayDone(exitCode); // (a project build's --no-server compile: the project build goes on while this ends)
  _exit(exitCode);
}

namespace
{
  // The server of key (exe's, for args in cwd), reached, or started first when none runs (runClient's, a query's):
  // noChannel, with noServer saying why (startSteps the steps), when none could be.
  Channel reachServer(const std::string& exe, const std::string& cwd, const std::vector<std::string>& args, const std::string& key,
                      std::string& noServer)
  {
    std::string name = pipeName(key);
    Channel pipe = connectPipe(name, 0, &noServer);
    if (pipe != noChannel)
      return pipe;
    std::chrono::steady_clock::time_point startedAt; // (when this client began to start one)
    startSteps.push_back("connect, before starting one: " + noServer);
    noServer.clear();
    // KEY.args before the server starts: a stop of its project that comes meanwhile finds it (and
    // waits for its pipe, stopKey); it goes again when no server could be started.
    std::string record = cwd + '\0';
    for (const std::string& a : args)
      record += a + '\0';
#ifdef _WIN32
    CreateDirectoryA(serverDirectory().c_str(), nullptr);
#else
    mkdir(serverDirectory().c_str(), 0700);
    // KEY.starting, held until the server answers: a stop meanwhile waits for it (stopKey).
    int starting = open(startingPath(key).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (starting >= 0)
      flock(starting, LOCK_EX);
#endif
    if (FILE* f = fopen(argumentsPath(key).c_str(), "wb"))
      fwrite(record.data(), 1, record.size(), f), fclose(f);
    startedAt = std::chrono::steady_clock::now();
#ifdef _WIN32
    HANDLE started = nullptr;
    if (startServer(exe, key, cwd, noServer, started))
    {
      pipe = connectPipe(name, connectWaitMs, &noServer, started);
      CloseHandle(started);
    }
#else
    std::shared_ptr<StartedServer> started;
    if (startServer(exe, key, cwd, noServer, started))
      pipe = connectPipe(name, connectWaitMs, &noServer, started.get());
#endif
    else
      remove(argumentsPath(key).c_str());
#ifndef _WIN32
    if (starting >= 0)
      close(starting);
#endif
    // A server this client started: the steps go into its log, not to the build's output (whose stderr
    // a build with a server and one without must print alike).
    // (in the log's own form: a time and the client's process id)
    if (pipe != noChannel)
    {
      startSteps.push_back("connect: reached, " + secondsSince(startedAt) + " after starting the server");
      std::string own = serverLog;
      serverLog = logPath(key);
      for (const std::string& step : startSteps)
        logLine("client: %s", step.c_str());
      serverLog = own;
    }
    return pipe;
  }
}

int runClient(int argc, char** argv, CompileFunction compile, const std::function<int()>& withoutServer)
{
  std::string exe = modulePath(), cwd = currentDirectory();
  // The build when no server builds it: in this process, or the caller's way (a project's build: a kpp process of its
  // own, whose end is not the project build's, so that the link follows it; in the project build's process the build's
  // end, buildDone's exit, came first: no link, exit code 0, the executable the one before or none, 2026-12-06).
  auto buildWithout = [&] { return withoutServer ? withoutServer() : compile(argc, argv); };
  const char* where = withoutServer ? "in a kpp process of its own" : "in this process";
  std::vector<std::string> args = argumentsOf(argc, argv);
  std::string key = serverKey(exe, cwd, args);
  std::string noServer; // why no server could be reached
  Channel pipe = reachServer(exe, cwd, args, key, noServer);
  // The steps, when no server was reached.
  auto printSteps = [&]
  {
    std::error_code ec;
    uintmax_t logSize = std::filesystem::file_size(logPath(key), ec);
    startSteps.push_back("connect: " + std::string(pipe != noChannel ? "reached" : noServer.empty() ? "no reason known" : noServer));
    startSteps.push_back("log: " + logPath(key) + (ec ? ", no such file" : ", " + std::to_string(logSize) + " bytes"));
    fprintf(stderr, "kpp: the compile server, step by step (key %s):\n", key.c_str());
    for (const std::string& step : startSteps)
      fprintf(stderr, "  %s\n", step.c_str());
  };
  if (pipe == noChannel)
  {
    fprintf(stderr, "kpp: no compile server could be reached (%s; its log, if it wrote one: %s); building %s\n",
            noServer.empty() ? "no reason known" : noServer.c_str(), logPath(key).c_str(), where);
    printSteps();
    return buildWithout();
  }
  std::string request = requestHeader(buildRequest);
  putString(request, exe);
  putString(request, cwd);
  putU32(request, uint32_t(args.size()));
  for (const std::string& a : args)
    putString(request, a);
  putString(request, clientEnvironment());
  uint32_t serverProcess = 0;
  // The server marks each diagnostic's place (source.hpp, markDiagnosticLocations): written here in
  // this client's form. A mark that a frame cuts is held until its end comes.
  bool msvc = std::find(args.begin(), args.end(), "--msvc-diagnostics") != args.end();
  std::string held[2]; // stdout's, stderr's
  auto print = [&](int stream, const char* data, size_t size, bool last)
  {
    std::string& h = held[stream];
    h.append(data, size);
    size_t keep = h.size();
    if (!last)
      if (size_t mark = h.rfind('\1'); mark != std::string::npos && h.find('\3', mark) == std::string::npos && h.size() - mark < (1 << 16))
        keep = mark;
    if (keep == 0)
      return;
    std::string text = renderDiagnostics(std::string_view(h).substr(0, keep), msvc);
    FILE* to = stream ? stderr : stdout;
    fwrite(text.data(), 1, text.size(), to);
    fflush(to);
    h.erase(0, keep);
  };
  if (writeAll(pipe, request.data(), request.size()))
  {
    std::string data;
    for (;;)
    {
      char head[5];
      uint32_t size = 0;
      if (!readAll(pipe, head, 5))
        break;
      memcpy(&size, head + 1, 4);
      data.resize(size);
      if (size && !readAll(pipe, data.data(), size))
        break;
      if (head[0] == exitFrame && size == 4)
      {
        int code = 0;
        memcpy(&code, data.data(), 4);
        closeChannel(pipe);
        print(0, nullptr, 0, true);
        print(1, nullptr, 0, true);
        return code;
      }
      if (head[0] == processFrame && size == 4)
      {
        memcpy(&serverProcess, data.data(), 4);
        continue;
      }
      print(head[0] == stderrFrame, data.data(), size, false);
    }
  }
  print(0, nullptr, 0, true); // (what came before the server went)
  print(1, nullptr, 0, true);
  unsigned long readError = (unsigned long)lastError();
  closeChannel(pipe);
  // The server is gone or going: before building here, wait until it has ended (its job ends
  // the clang and link it started with it), so that nothing of its build still writes the outputs;
  // one that does not end is ended.
#ifdef _WIN32
  if (serverProcess)
    if (HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, serverProcess))
    {
      if (WaitForSingleObject(process, 30000) != WAIT_OBJECT_0)
      {
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 30000);
      }
      CloseHandle(process);
    }
#else
  if (serverProcess && !waitForEnd(pid_t(serverProcess), 30000))
  {
    kill(pid_t(serverProcess), SIGKILL);
    waitForEnd(pid_t(serverProcess), 30000);
  }
#endif
  std::string why = lastLogLine(logPath(key));
  fprintf(stderr, "kpp: the compile server ended without finishing the build (read error %lu; its log, %s, ends: %s); building %s\n",
          readError, logPath(key).c_str(), why.empty() ? "(nothing)" : why.c_str(), where);
  return buildWithout();
}

bool queryThroughServer(const std::string& cwd, const std::vector<std::string>& args, const std::string& tool, const std::string& arguments,
                        std::string& answer, int& exitCode, std::string& why)
{
  std::string exe = modulePath();
  std::string key = serverKey(exe, cwd, args);
  Channel pipe = reachServer(exe, cwd, args, key, why);
  if (pipe == noChannel)
  {
    why = (why.empty() ? std::string("no reason known") : why) + "; its log, if it wrote one: " + logPath(key);
    return false;
  }
  std::string request = requestHeader(queryRequest);
  putString(request, exe);
  putString(request, cwd);
  putU32(request, uint32_t(args.size()));
  for (const std::string& a : args)
    putString(request, a);
  putString(request, clientEnvironment());
  putString(request, tool);
  putString(request, arguments);
  answer.clear();
  if (writeAll(pipe, request.data(), request.size()))
  {
    std::string data;
    for (;;)
    {
      char head[5];
      uint32_t size = 0;
      if (!readAll(pipe, head, 5))
        break;
      memcpy(&size, head + 1, 4);
      data.resize(size);
      if (size && !readAll(pipe, data.data(), size))
        break;
      if (head[0] == exitFrame && size == 4)
      {
        memcpy(&exitCode, data.data(), 4);
        closeChannel(pipe);
        return true;
      }
      if (head[0] == stdoutFrame)
        answer += data;
    }
  }
  closeChannel(pipe);
  answer.clear();
  std::string last = lastLogLine(logPath(key));
  why = "the compile server ended without answering (its log, " + logPath(key) + ", ends: " + (last.empty() ? "(nothing)" : last) + ")";
  return false;
}

namespace
{
  // A server's record, KEY.args: the working directory of its builds and their arguments (runClient writes it). False
  // when there is none.
  bool readRecord(const std::string& key, std::string& directory, std::vector<std::string>& args)
  {
    std::string record;
    if (FILE* f = fopen(argumentsPath(key).c_str(), "rb"))
    {
      char buffer[4096];
      for (size_t n; (n = fread(buffer, 1, sizeof buffer, f)) > 0;)
        record.append(buffer, n);
      fclose(f);
    }
    args.clear();
    for (size_t at = 0, end; (end = record.find('\0', at)) != std::string::npos; at = end + 1)
      args.push_back(record.substr(at, end - at));
    if (args.empty())
      return false;
    directory = args[0];
    args.erase(args.begin());
    return true;
  }

  // Which servers run: on POSIX, those whose KEY.lock is held (or a client's KEY.starting, as it starts one); on Windows,
  // those a process runs from their copy, kpp-server-KEY.exe (startServer), the name a process list gives it. Not by the
  // copy's being in use, as a stop tells a server that is starting (stopKey): Windows opens a running image for
  // deletion, and refuses only the deletion, so that check sees only the client's hold before the server starts (a
  // project's limit counted no running server on Windows, CI of 2026-12-02). The list is made once, at the first key.
  class RunningServers
  {
  public:
    bool runs(const std::string& key)
    {
#ifdef _WIN32
      if (!this->listed)
      {
        this->listed = true;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof entry;
        for (BOOL more = snapshot != INVALID_HANDLE_VALUE && Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        {
          std::string name; // (the image's file name, ASCII as a copy's is)
          for (const wchar_t* c = entry.szExeFile; *c; ++c)
            name += *c < 128 ? char(tolower(*c)) : '?';
          std::string found = keyOfFile(name);
          if (found.size() == 16 && name == copyPrefix + found + ".exe")
            this->keys.push_back(found);
        }
        if (snapshot != INVALID_HANDLE_VALUE)
          CloseHandle(snapshot);
      }
      return std::find(this->keys.begin(), this->keys.end(), key) != this->keys.end();
#else
      return lockHeld(lockPath(key)) || lockHeld(startingPath(key));
#endif
    }

  private:
#ifdef _WIN32
    bool listed = false;
    std::vector<std::string> keys;
#endif
  };

  // When a server was last used is its record's time of writing: its client writes the record as it starts it, and the
  // server touches it as each build starts and ends, and every 2 s while one runs. A record a stop removed is not made
  // again.
  void touchRecord(const std::string& key)
  {
    std::error_code ec;
    std::filesystem::last_write_time(argumentsPath(key), std::filesystem::file_time_type::clock::now(), ec);
  }

  // The project and the configuration of the cell whose builds a server's record gives: they run in the project's
  // directory (runProject makes it theirs) and write the executable into its build/CONFIGURATION (a cell's --exe,
  // Project/Build.cpp's exeOf). False for any other server: build.kpp's description's, a kpp --test run's (which builds
  // in kpp's run cache, run.cpp), a build of files. project: the directory as host::pathKey has it.
  bool cellOf(const std::string& directory, const std::vector<std::string>& args, std::string& project, std::string& configuration)
  {
    auto keyOf = [](const std::filesystem::path& path) { return host::pathKey(path.lexically_normal().make_preferred()); };
    size_t exe = args.size();
    for (size_t i = 0; i + 1 < args.size(); ++i)
      if (args[i] == "--exe")
        exe = i + 1;
    if (exe == args.size())
      return false;
    std::filesystem::path written = std::filesystem::path(args[exe]).parent_path();
    if (keyOf(written.parent_path()) != keyOf(std::filesystem::path(directory) / "build"))
      return false;
    project = keyOf(directory);
    configuration = written.filename().string();
    return true;
  }

  // A project's configurations kept within its build.kpp.user's maxConfigurationsInMemory (Project/UserSettings.hpp;
  // docs/build.md, "build.kpp.user"). A configuration was used when the last of its cells' servers that run was (their
  // records' times, touchRecord). The server of a cell (cellOf) is beyond the limit once that many of the project's other
  // configurations were used since its own was, and then exits: the servers of the configuration used least recently go,
  // all of them, each at its own check. Each server checks itself between its builds (runServer), so none goes in the
  // middle of one, and a project that builds more configurations at once than its limit comes back to it as their builds
  // end. why: the log's line.
  bool beyondProjectLimit(const std::string& key, std::string& why)
  {
    static bool known = false, ours = false;
    static std::string directory, project, configuration, lastError;
    static uint32_t limit = UserSettings().maxConfigurationsInMemory;
    if (!known)
    {
      known = true;
      std::vector<std::string> args;
      std::error_code ec;
      ours = readRecord(key, directory, args) && cellOf(directory, args, project, configuration) &&
             std::filesystem::is_regular_file(std::filesystem::path(directory) / "build.kpp", ec);
    }
    if (!ours)
      return false;
    // (read at each check: an edit holds from the next one; a file with an error keeps the limit read last, and the
    // project's commands build nothing until it is fixed)
    UserSettings settings;
    std::vector<std::string> errors;
    if (settings.read(directory, errors))
    {
      limit = settings.maxConfigurationsInMemory;
      settingIdleSeconds = int64_t(settings.serverIdleMinutes) * 60;
      lastError.clear();
    }
    else if (errors[0] != lastError)
    {
      lastError = errors[0];
      logLine("%s (the limit stays %u)", lastError.c_str(), limit);
    }
    std::error_code ec;
    std::filesystem::file_time_type mine = std::filesystem::last_write_time(argumentsPath(key), ec);
    if (ec)
      return false; // (no record: a stop removed it, and ends this server)
    // Each configuration's time, the latest of its servers' records: a record older than this server's is passed over,
    // as none such can make a configuration later than this one's.
    std::vector<std::pair<std::string, std::filesystem::file_time_type>> used = {{configuration, mine}};
    RunningServers running;
    for (std::filesystem::directory_iterator i(serverDirectory(), ec), end; !ec && i != end; i.increment(ec))
    {
      std::string name = i->path().filename().string(), other = name.substr(0, 16);
      std::error_code noTime;
      std::filesystem::file_time_type at = i->last_write_time(noTime);
      // (KEY.args, KEY 16 digits: serverKey's)
      if (name.size() != 21 || name.compare(16, 5, ".args") != 0 || other == key || noTime || at < mine)
        continue;
      std::string otherDirectory, otherProject, otherConfiguration;
      std::vector<std::string> otherArgs;
      if (!readRecord(other, otherDirectory, otherArgs) || !cellOf(otherDirectory, otherArgs, otherProject, otherConfiguration) ||
          otherProject != project || !running.runs(other))
        continue;
      auto entry = std::find_if(used.begin(), used.end(), [&](const auto& u) { return u.first == otherConfiguration; });
      if (entry == used.end())
        used.emplace_back(otherConfiguration, at);
      else if (entry->second < at)
        entry->second = at;
    }
    std::filesystem::file_time_type own = used[0].second;
    std::string since;
    size_t count = 0;
    std::sort(used.begin(), used.end());
    for (const auto& [other, at] : used)
      if (other != configuration && (at > own || (at == own && other > configuration))) // (at one time, the greater name is the later)
        since += (count++ ? ", " : "") + other;
    if (count < limit)
      return false;
    why = "the project's configuration " + configuration + " was used before " + std::to_string(count) + " of its others (" + since +
          "), and its build.kpp.user keeps " + std::to_string(limit) + " (maxConfigurationsInMemory)";
    return true;
  }
}

#ifndef _WIN32
static void crashLogged(int sig, siginfo_t* info, void*)
{
  logLine("crashed in build %zu: signal %d (%s) at %p", builds, sig, strsignal(sig), info ? info->si_addr : nullptr);
  void* frames[48];
  int n = backtrace(frames, 48);
  for (int i = 1; i < n; ++i) // (from the handler's caller: the frame that faulted)
  {
    Dl_info where{};
    if (!dladdr(frames[i], &where))
    {
      logLine("  ? %p", frames[i]);
      continue;
    }
    const char* module = where.dli_fname ? strrchr(where.dli_fname, '/') : nullptr;
    int status = 0;
    char* demangled = where.dli_sname ? abi::__cxa_demangle(where.dli_sname, nullptr, nullptr, &status) : nullptr;
    logLine("  %s+0x%llx %s", module ? module + 1 : (where.dli_fname ? where.dli_fname : "?"),
            (unsigned long long)(static_cast<char*>(frames[i]) - static_cast<char*>(where.dli_fbase)),
            demangled ? demangled : where.dli_sname ? where.dli_sname : "");
    free(demangled);
  }
  raise(sig); // (SA_RESETHAND: the default action now, the process ends as it would have)
}

// POSIX: KEY.lock held for the server's life makes it the key's one server; the socket bound after
// it (a stale one from a server that crashed is removed first: the lock says no one serves it).
int runServer(const char* key, const char* origin, const char* stamp, CompileFunction compile)
{
  delayServerStartForTest();
  std::string dir = serverDirectory();
  mkdir(dir.c_str(), 0700);
  int lock = open(lockPath(key).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0)
    return 1; // another server has the key
  std::string name = pipeName(key);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (name.size() >= sizeof address.sun_path)
    return 1;
  memcpy(address.sun_path, name.c_str(), name.size() + 1);
  unlink(name.c_str());
  int listener = unixSocket();
  if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 || listen(listener, 64) != 0)
    return 1;
  serverLog = logPath(key);
  logLine("started");
  markDiagnosticLocations(); // each client prints them in its own form
  // Why it ended, for the client that loses it: the signal, the build, the address and the stack
  // (crashLogged; an alternate stack per thread, so that a stack overflow is reported too).
  useCrashStack();
  for (int sig : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT})
  {
    struct sigaction action{};
    action.sa_sigaction = crashLogged;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    sigaction(sig, &action, nullptr);
  }
  signal(SIGPIPE, SIG_IGN); // (a client gone is a failed write)
  setvbuf(stdout, nullptr, _IONBF, 0);
  lastActivity = nowSeconds();
  static std::mutex idleMutex; // the checks and the start of a client's service exclude each other
  // Between builds: exits once idle for as long as it stays (idleSeconds), once the kpp it was started from has changed, or once as many of its
  // project's other configurations were used since its own as the project's build.kpp.user keeps (beyondProjectLimit).
  // While a build runs, its record is touched: the project's other servers see it in use.
  std::thread([origin = std::string(origin), stamp = std::string(stamp), name, key = std::string(key)]
  {
    for (;;)
    {
      std::this_thread::sleep_for(std::chrono::seconds(2));
      // (the project's servers are looked at outside the lock, which a client that comes meanwhile waits for: one that
      // came, counted in arrivals, keeps this server, and its build makes it the one used last)
      trimWhenWaiting();
      size_t seen = arrivals;
      std::string beyond;
      bool limited = !busy && beyondProjectLimit(key, beyond);
      std::lock_guard lock(idleMutex);
      if (busy)
      {
        touchRecord(key);
        continue;
      }
      if (stampOf(origin) != stamp)
      {
        logLine("the kpp it was started from (%s) changed: exiting", origin.c_str());
        unlink(name.c_str());
        _exit(0);
      }
      if (int64_t idle = idleSeconds(); nowSeconds() - lastActivity >= idle)
      {
        logLine("idle for %s: exiting", idleText(idle).c_str());
        unlink(name.c_str());
        _exit(0);
      }
      if (limited && arrivals == seen)
      {
        logLine("%s: exiting", beyond.c_str());
        remove(argumentsPath(key).c_str());
        unlink(name.c_str());
        _exit(0);
      }
    }
  }).detach();
  for (;;)
  {
    int client = acceptNotInherited(listener);
    if (client < 0)
    {
      if (errno == EINTR)
        continue;
      logLine("accept failed (error %d): exiting", errno);
      _exit(1);
    }
    ++arrivals;
    {
      std::lock_guard lock(idleMutex);
      busy = true;
    }
    touchRecord(key);
    bool goOn = serveClient(client, compile);
    close(client);
    lastActivity = nowSeconds();
    touchRecord(key);
    busy = false;
    // Stopped: it ends at once (its socket's name first: the next build of the key starts another).
    if (!goOn)
    {
      logLine("exiting");
      unlink(name.c_str());
      _exit(0);
    }
  }
}
#else
int runServer(const char* key, const char* origin, const char* stamp, CompileFunction compile)
{
  delayServerStartForTest();
  std::string name = pipeName(key);
  HANDLE pipe = CreateNamedPipeA(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                 PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr);
  if (pipe == INVALID_HANDLE_VALUE)
  {
    DWORD error = GetLastError();
    serverLog = logPath(key);
    logLine("another process has this key's pipe (%s): this server ends", errorText(error).c_str());
    return 1; // another server has the key
  }
  serverLog = logPath(key);
  logLine("started");
  markDiagnosticLocations(); // each client prints them in its own form
  // The processes a build starts (clang, its link) end with the server, whatever ends it: a client
  // that lost its server must not find the server's link still writing the executable.
  if (HANDLE job = CreateJobObjectA(nullptr, nullptr))
  {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    if (!AssignProcessToJobObject(job, GetCurrentProcess()))
      logLine("cannot put itself in a job (error %lu): a crash may leave a build's clang running", GetLastError());
  }
  // Why it ended, for the client that loses it.
  SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG
  {
    logLine("crashed in build %zu: exception 0x%08lX at %p", builds, e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    logStack(e->ContextRecord);
    return EXCEPTION_EXECUTE_HANDLER;
  });
  signal(SIGABRT, [](int) { logLine("aborted in build %zu", builds); });
  // A detached process has no console, so its streams have no descriptors: give them some.
  freopen("NUL", "wb", stdout);
  freopen("NUL", "wb", stderr);
  setvbuf(stdout, nullptr, _IONBF, 0);
  lastActivity = nowSeconds();
  static std::mutex idleMutex; // the checks and the start of a client's service exclude each other
  // Between builds: exits once idle for as long as it stays (idleSeconds), once the kpp it was started from has changed (a
  // rebuild, an install), whose clients have another key: nothing would reach this server again, or
  // once as many of its project's other configurations were used since its own as the project's
  // build.kpp.user keeps (beyondProjectLimit). While a build runs, its record is touched: the
  // project's other servers see it in use.
  std::thread([origin = std::string(origin), stamp = std::string(stamp), key = std::string(key)]
  {
    for (;;)
    {
      Sleep(2000);
      // (the project's servers are looked at outside the lock, which a client that comes meanwhile
      // waits for: one that came, counted in arrivals, keeps this server, and its build makes it the
      // one used last)
      trimWhenWaiting();
      size_t seen = arrivals;
      std::string beyond;
      bool limited = !busy && beyondProjectLimit(key, beyond);
      std::lock_guard lock(idleMutex);
      if (busy)
      {
        touchRecord(key);
        continue;
      }
      if (stampOf(origin) != stamp)
      {
        logLine("the kpp it was started from (%s) changed: exiting", origin.c_str());
        ExitProcess(0);
      }
      if (int64_t idle = idleSeconds(); nowSeconds() - lastActivity >= idle)
      {
        logLine("idle for %s: exiting", idleText(idle).c_str());
        ExitProcess(0);
      }
      if (limited && arrivals == seen)
      {
        logLine("%s: exiting", beyond.c_str());
        remove(argumentsPath(key).c_str());
        ExitProcess(0);
      }
    }
  }).detach();
  for (;;)
  {
    bool connected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
    ++arrivals;
    {
      std::lock_guard lock(idleMutex);
      busy = true;
    }
    touchRecord(key);
    bool goOn = !connected || serveClient(pipe, compile);
    // DisconnectNamedPipe drops what the client has not read yet: a build's answer() waits for it, but a query's answer
    // did not, and its client, missing the exit frame, answered again in its own process (Windows CI, 2026-12-03).
    if (connected)
      FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    lastActivity = nowSeconds();
    touchRecord(key);
    busy = false;
    // Stopped: it ends at once, its pipe with it. Returning freed the kept program first, minutes
    // for the game's, while the pipe kept its name: the next build of the key found no server to
    // start (the pipe is the first instance's) and waited for this one to end (2026-11-03).
    if (!goOn)
    {
      logLine("exiting");
      CloseHandle(pipe);
      ExitProcess(0);
    }
  }
}

#endif
namespace
{
  // Stops the server of key if one runs (its KEY.args goes with it); false when none does.
  bool stopKey(const std::string& key)
  {
    Channel pipe = connectPipe(pipeName(key), 0);
    // A server still starting (its client wrote KEY.args before starting it, runClient) has no pipe
    // yet: its copy of kpp, kpp-server-KEY.exe, is in use (running, or held by the client that starts it), so
    // that it cannot be opened for deletion. It is waited for as its client waits, never left
    // running unseen (thread H, 2026-11-05: a stop could miss a server that came up a moment later).
    // (as long as it is still starting, up to startedServerWaitMs)
#ifdef _WIN32
    auto starting = [&]
    {
      HANDLE copy = CreateFileA(copyPath(key).c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
      if (copy == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION;
      CloseHandle(copy);
      return false;
    };
#else
    // (POSIX: its KEY.lock held, or KEY.starting by the client that starts it)
    auto starting = [&] { return lockHeld(lockPath(key)) || lockHeld(startingPath(key)); };
#endif
    for (auto start = std::chrono::steady_clock::now();
         pipe == noChannel && std::chrono::steady_clock::now() - start < std::chrono::milliseconds(startedServerWaitMs) && starting();)
      pipe = connectPipe(pipeName(key), 1000);
    remove(argumentsPath(key).c_str());
    if (pipe == noChannel)
      return false;
    std::string request = requestHeader(stopRequest);
    writeAll(pipe, request.data(), request.size());
    // Its process id, then the exit code: read up to the exit code, so that the server's last write
    // finds the client still there. Then it waits for the process to end: stopped means gone, and a
    // build right after starts a server of its own.
    uint32_t server = 0;
    for (char frame[9]; readAll(pipe, frame, 9) && frame[0] != char(exitFrame);)
      if (frame[0] == char(processFrame))
        memcpy(&server, frame + 5, 4);
    closeChannel(pipe);
#ifdef _WIN32
    if (HANDLE process = server ? OpenProcess(SYNCHRONIZE, FALSE, server) : nullptr)
    {
      WaitForSingleObject(process, 60000);
      CloseHandle(process);
    }
#else
    if (server)
      waitForEnd(pid_t(server), 60000);
#endif
    return true;
  }
}

bool serverRuns(const std::vector<std::string>& args)
{
  std::vector<std::string> own = args;
  std::vector<char*> argv;
  for (std::string& a : own)
    argv.push_back(a.data());
  const std::string key = serverKey(modulePath(), currentDirectory(), argumentsOf(int(argv.size()), argv.data()));
#ifdef _WIN32
  return WaitNamedPipeA(pipeName(key).c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT; // (one that builds for another client is busy)
#else
  return lockHeld(lockPath(key));
#endif
}

bool stopServerQuietly(int argc, char** argv)
{
  return stopKey(serverKey(modulePath(), currentDirectory(), argumentsOf(argc, argv)));
}

int stopServer(int argc, char** argv)
{
  printf(stopServerQuietly(argc, argv) ? "compile server stopped\n" : "no compile server runs for these arguments\n");
  return 0;
}

int stopAllServers()
{
  // Every server runs from its copy, kpp-server-KEY.exe (startServer; KEY.exe from an older kpp), whatever kpp started
  // it and whether its KEY.args is there or not.
  std::vector<std::string> keys;
#ifdef _WIN32
  WIN32_FIND_DATAA found;
  HANDLE search = FindFirstFileA((serverDirectory() + "*.exe").c_str(), &found);
  if (search != INVALID_HANDLE_VALUE)
  {
    do
    {
      std::string name = found.cFileName;
      std::string key = keyOfFile(name);
      if (key.size() == 16 && name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0 && std::find(keys.begin(), keys.end(), key) == keys.end())
        keys.push_back(key);
    } while (FindNextFileA(search, &found));
    FindClose(search);
  }
#else
  // (POSIX: every server holds its KEY.lock)
  std::error_code ec;
  for (std::filesystem::directory_iterator i(serverDirectory(), ec), end; !ec && i != end; i.increment(ec))
  {
    std::string name = i->path().filename().string();
    if (name.size() == 21 && name.compare(16, 5, ".lock") == 0 && lockHeld(i->path().string()))
      keys.push_back(name.substr(0, 16));
  }
#endif
  size_t stopped = 0;
  for (const std::string& key : keys)
    stopped += stopKey(key);
  if (stopped == 0)
    printf("no compile server runs\n");
  else
    printf("%zu compile server%s stopped\n", stopped, stopped == 1 ? "" : "s");
  return 0;
}

std::vector<std::vector<std::string>> stopServers(const std::function<bool(const std::vector<std::string>& args, const std::string& directory)>& whose)
{
  std::vector<std::vector<std::string>> stopped;
  std::vector<std::string> keys;
#ifdef _WIN32
  WIN32_FIND_DATAA found;
  HANDLE search = FindFirstFileA((serverDirectory() + "*.args").c_str(), &found);
  if (search == INVALID_HANDLE_VALUE)
    return stopped;
  do
    keys.push_back(std::string(found.cFileName, strlen(found.cFileName) - 5));
  while (FindNextFileA(search, &found));
  FindClose(search);
#else
  std::error_code ec;
  for (std::filesystem::directory_iterator i(serverDirectory(), ec), end; !ec && i != end; i.increment(ec))
  {
    std::string name = i->path().filename().string();
    if (name.size() > 5 && name.compare(name.size() - 5, 5, ".args") == 0)
      keys.push_back(name.substr(0, name.size() - 5));
  }
#endif
  for (const std::string& key : keys)
  {
    std::string directory;
    std::vector<std::string> args;
    if (!readRecord(key, directory, args))
      continue;
    if (whose(args, directory) && stopKey(key))
      stopped.push_back(std::move(args));
  }
  return stopped;
}
