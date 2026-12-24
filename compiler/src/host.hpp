#pragma once

// The host kpp runs on (docs/design.md, "Targets and hosts", 5): what Windows and POSIX (Linux,
// FreeBSD, macOS) do differently, behind one interface, so that the rest of kpp has no #ifdef. The
// Windows side is what kpp did before, moved here unchanged; host.cpp has both.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace host
{
  // The platform kpp runs on as `--target` names it (windows, linux, freebsd): the default target
  // (design.md, "Targets and hosts", 1: the host's own platform).
  const char* platformName();

  // Whether kpp has its compile server on this host (server.cpp: Windows' named pipes, Linux's and
  // FreeBSD's and macOS's Unix sockets). A build that would go through it builds in its own process instead
  // (kpp, --run).
#if defined(_WIN32) || defined(__linux__) || defined(__FreeBSD__) || defined(__APPLE__)
  constexpr bool compileServer = true;
#else
  constexpr bool compileServer = false;
#endif

  // This executable's path.
  std::filesystem::path executablePath();
  int processId();

  // An executable's file name suffix: ".exe", "".
  const char* executableSuffix();
  // The program name finds on PATH (name with executableSuffix); empty when none.
  std::filesystem::path findOnPath(const std::string& name);
  // Starts fn(arg) on a thread of its own whose stack is `bytes` (reserved, committed as used: the code
  // generator recurses as deep as the code it walks), without waiting; false when no thread started.
  // joinThread waits for the one started.
  struct LargeStackThread
  {
    void* handle = nullptr;
  };
  bool startOnLargeStack(size_t bytes, void (*fn)(void*), void* arg, LargeStackThread& thread);
  void joinThread(LargeStackThread& thread);

  // The stack of every thread of kpp's (reserved, committed as used): the front end's evaluator and
  // the code generator recurse as deep as the code they read, and the evaluator's bounds (1024
  // nested constants, 512 calls, GlobalScope::Impl::enterName) must come before any thread's stack
  // ends, the same on each: an answer never depends on which thread computed it. On Windows the
  // executable's own (/STACK, CMakeLists.txt), the main thread's and every thread's default; on a
  // POSIX host the threads' default from useCompilerStackForThreads on (glibc's), and main runs on
  // one of its own (runOnCompilerStack).
  constexpr size_t compilerStack = size_t(1) << 30;
  void useCompilerStackForThreads();
  int runOnCompilerStack(int (*fn)(int, char**), int argc, char** argv);

  // A crash of kpp's ends it at once with the exception's code as its exit code, after a line on
  // stderr: on Windows without Windows Error Reporting, whose WerFault writes a dump of the whole
  // process first (minutes for a server holding gigabytes) while the build waits on it, and without
  // an abort's report. The programs kpp starts keep their own error mode. Nothing on a POSIX host.
  void noCrashReports();

  // Whether the host's file names ignore case (Windows'), and the key two spellings of one path share
  // (lower-cased there; its text as it is on POSIX).
#ifdef _WIN32
  constexpr bool pathsIgnoreCase = true;
#else
  constexpr bool pathsIgnoreCase = false;
#endif
  std::string pathKey(const std::filesystem::path& path);

  // A path from its UTF-8 text (Windows' paths are UTF-16; POSIX's are the bytes).
  std::filesystem::path pathOfUtf8(const std::string& text);

  // This process's arguments from first on as UTF-8 text, as a kpp program's argv is (kpp --run's
  // program arguments): on Windows the C runtime's wide argv, split from the command line as the
  // narrow argv was (that one is the ANSI code page's: U+017E as 9e in 1250, Japanese as `??`); POSIX's
  // as they are. False, with why, for an argument that has no UTF-8 form (a lone surrogate), named by
  // its place counted from first (1).
  bool argumentsAsUtf8(int argc, char** argv, int first, std::vector<std::string>& out, std::string& why);

  // fopen of a path of any characters (Windows: its UTF-16 form; POSIX: its bytes).
  FILE* openFile(const std::filesystem::path& path, const char* mode);
  // A command line run by the shell (cmd.exe, /bin/sh), read or written through a pipe: popen and
  // pclose (pclose's result is the command's exit code, as Windows' _pclose gives it). On Windows
  // the command line is quoted whole for cmd /c, which takes those quotes off.
  FILE* openPipe(const std::string& command, const char* mode);
  int closePipe(FILE* pipe);

  // A command line run by the shell to its end, its exit code (system's, the wait status decoded on
  // POSIX): on Windows cmd /c with the whole line quoted (so that one starting with a quoted program
  // path keeps its quotes), in directory first when given (cd /d DIR && ...; POSIX: cd DIR && ...).
  // lowered: the shell and what it starts in that group (a whole build's C library compiles beside kpp).
  class PriorityGroup;
  int shell(const std::string& command, const std::filesystem::path& directory = {}, PriorityGroup* lowered = nullptr);
  // Processes shell starts below this process's threads, until raise() puts them all, running ones too,
  // at the normal priority (a whole build's C library compiles: below kpp's threads while kpp builds,
  // normal once it is done and the link waits for them). Windows: a job object's priority class (the
  // below-normal class). POSIX: nothing yet, the processes at this process's priority (nice could not
  // be raised again by an unprivileged process, so a compile could starve behind another load until
  // its end; not measured there).
  class PriorityGroup
  {
  public:
    PriorityGroup();
    ~PriorityGroup();
    PriorityGroup(const PriorityGroup&) = delete;
    PriorityGroup& operator=(const PriorityGroup&) = delete;
    void raise();
    void* job = nullptr; // (Windows: the job object's handle)
  };
  // A command line as given (a build step build.kpp wrote): system's, the line not quoted again.
  int shellAsIs(const std::string& line);

  // The null device as a shell command line names it: NUL, /dev/null.
  const char* nullDevice();

  // A stream of bytes the language server talks through (lsp.cpp): a pipe, a file. readStream gives
  // what came, up to size: 0 at the end of the input or on an error.
  using Stream = intptr_t;
  constexpr Stream noStream = -1;
  size_t readStream(Stream stream, char* buffer, size_t size);
  void writeStream(Stream stream, const char* data, size_t size);
  // A file written from its start (--lsp-log), shared for reading; noStream when it cannot be made.
  Stream createLog(const std::filesystem::path& path);
  // stdin, stdout and stderr for the caller alone: duplicated into in, out and err, and the
  // process's own replaced by the null device, so that what a build prints reaches no protocol.
  void takeStandardStreams(Stream& in, Stream& out, Stream& err);

  // Whether a person answers on stdin: a terminal (on Windows also the pipe a Cygwin or MSYS
  // terminal gives its programs, which _isatty does not take for one).
  bool interactiveInput();

  // A process run to its end: program with its arguments (no shell between; Windows quotes them as
  // CommandLineToArgvW reads them back), in directory ("": this one's). Its stdout and stderr:
  // appended to appendTo when given (emptied first when emptied; and no stdin, or the file inputFrom as its
  // stdin), else this process's (its stdin too), passed through seen too (each piece as it comes; k 0 stdout,
  // 1 stderr) when given. The exit code; -1, with why set, when it could not be started.
  struct Run
  {
    std::filesystem::path directory;
    std::filesystem::path appendTo;
    bool emptied = false;
    std::filesystem::path inputFrom;
    std::function<void(int k, const char* data, size_t size)> seen;
    PriorityGroup* group = nullptr; // (Windows: started in the group's job, which what it starts joins too)
  };
  int run(const std::string& program, const std::vector<std::string>& arguments, const Run& how, std::string& why);
  // A command line run as run runs a program: on Windows CreateProcess reads it (its first word the
  // program, no cmd.exe between), on POSIX /bin/sh does, or no shell where it would only split the line into words.
  int runCommandLine(const std::string& commandLine, const Run& how, std::string& why);

  // A build's own compile process (a project build's under --no-server): program with its arguments, waited for
  // until it says it is done, not until it ends. The compile ends with _exit, without freeing what it built, and the
  // kernel's taking back of that memory (many GB for the game) held the project build's link after it on one CPU,
  // with nothing else running. The child says done through a pipe (KPP_DONE_FD) just before it ends: its exit code,
  // returned at once, the process reaped beside what comes next. A child that ends without saying it: its exit code,
  // as run gives it. Windows: run's (its processes end as before).
  int runUntilDone(const std::string& program, const std::vector<std::string>& arguments, std::string& why);
  // The same of a kpp process whose output is read (a build.kpp's description): command, the program and its arguments,
  // its stdout into out, its stderr into the file errorsTo when given, else this process's. Its exit code; -1 when it
  // could not be started. Windows: read and waited for to its end.
  int readUntilDone(const std::vector<std::string>& command, const std::filesystem::path& errorsTo, std::string& out);
  // A program started before its arguments are known, so that it has loaded itself by then: `PROGRAM FIRST... @/dev/fd/N`, whose
  // response file is a pipe (a linker beside the build whose objects it links). The end of one that finish gave no
  // arguments ends the program. Windows: none is started.
  class EarlyProgram
  {
  public:
    EarlyProgram() = default;
    EarlyProgram(const EarlyProgram&) = delete;
    EarlyProgram& operator=(const EarlyProgram&) = delete;
    ~EarlyProgram();
    void start(const std::string& program, const std::vector<std::string>& first);
    // Whether program was started and waits.
    bool waits(const std::string& program) const { return process_ != -1 && program == program_; }
    // The response file's text for it: runs it to its end, its exit code.
    int finish(const std::string& response);

  private:
    std::string program_;
    intptr_t process_ = -1;
    [[maybe_unused]] int arguments_ = -1; // (the pipe's end to write to)
  };
  // A program loaded once and copied for each of its runs (docs/build.md, "How a project builds"): clang spends as long on
  // loading itself and its libraries as on a small file. The program is started with library (librarySource(), compiled) in
  // LD_PRELOAD, which takes the place of its main and calls it in a copy of the process (fork) for each run. On Linux alone:
  // elsewhere, and with a program that does not come to it (one linked statically, a script), run takes nothing.
  class LoadedProgram
  {
  public:
    LoadedProgram(const std::string& program, const std::filesystem::path& library);
    LoadedProgram(const LoadedProgram&) = delete;
    LoadedProgram& operator=(const LoadedProgram&) = delete;
    ~LoadedProgram(); // (no run is under way)
    // Waits until the program is loaded or known not to be: whether it is.
    bool waitUntilLoaded();
    // commandLine as runCommandLine runs it, its messages in how.appendTo, emptied first: its exit code; -1 when no copy ran it
    // to its end (none does before the program is loaded).
    int run(const std::string& commandLine, const Run& how);
    // The library's C source; "" on a host that has none.
    static const char* librarySource();

  private:
    struct State;
    std::unique_ptr<State> state_;
  };
  // The child's side: takeDoneChannel at its start (the pipe kept from the processes it starts), sayDone(code) once
  // everything it writes is closed, right before it ends (its stdout and stderr let go too). Nothing without a channel.
  void takeDoneChannel();
  void sayDone(int code);

  // fn on Ctrl+C (and on a closed console window on Windows), before the process ends.
  void onInterrupt(void (*fn)());

  // The machine as `kpp measure`'s table names it: the processor, its cores and threads, the memory.
  std::string machineDescription();
  // How busy the machine is, every core, over the next second, in percent; -1 where kpp cannot
  // tell (macOS so far).
  int machineLoad();
  // CPU time the machine's cores have been busy since it started, in seconds, every core summed; -1
  // where kpp cannot tell (macOS, FreeBSD so far). Two readings give how busy it was between them.
  double machineBusySeconds();
  // CPU time every process in group's job has used, ended ones included, in seconds; -1 where kpp
  // cannot tell (POSIX: a group has no job).
  double groupCpuSeconds(const PriorityGroup& group);

  // A file held open: shared by every holder (a run in its directory, run.cpp), or alone (the
  // cleanup, which deletes the directory only then). release() lets it go; the destructor too.
  class FileLock
  {
  public:
    FileLock() = default;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&& other) noexcept;
    ~FileLock() { release(); }
    // Opens (making) path, shared with other shared holders: false while one holds it alone.
    bool shared(const std::filesystem::path& path);
    // Opens path alone: false while anyone else holds it. Windows deletes it when let go.
    bool alone(const std::filesystem::path& path);
    // The same, waiting while anyone else holds it, for at most so long: false after that, and at once where it cannot be made.
    bool aloneWithin(const std::filesystem::path& path, std::chrono::milliseconds wait);
    // Sets the file's last write time to now (the time of last use run.cpp's cleanup orders by).
    void touch();
    void release();
    bool held() const { return handle_ != -1; }

  private:
    std::filesystem::path path_;
    intptr_t handle_ = -1;
  };
}
