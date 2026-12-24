#include "host.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <corecrt_startup.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__FreeBSD__) || defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif
#if defined(__APPLE__)
#include <atomic>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#endif
#if defined(__linux__)
#include <condition_variable>
#include <mutex>
#include <sys/socket.h>
#include <unordered_map>
#endif
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace host
{
  const char* platformName()
  {
#if defined(_WIN32)
    return "windows";
#elif defined(__linux__)
    return "linux";
#elif defined(__FreeBSD__)
    return "freebsd";
#elif defined(__APPLE__)
    return "macos";
#else
#error kpp does not know this host
#endif
  }

#ifdef _WIN32
  namespace
  {
    std::wstring wide(const std::string& text)
    {
      std::wstring out(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0), L'\0');
      MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()));
      return out;
    }

    // A command line argument as CommandLineToArgvW and the C runtime read it back.
    std::string quoted(const std::string& arg)
    {
      if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos)
        return arg;
      std::string out = "\"";
      size_t backslashes = 0;
      for (char c : arg)
      {
        if (c == '\\')
        {
          ++backslashes;
          continue;
        }
        out.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        backslashes = 0;
        out += c;
      }
      out.append(backslashes * 2, '\\');
      return out + "\"";
    }

    // CreateProcessW of application (empty: the command line's first word) and the command line,
    // as run describes.
    int runProcess(const std::wstring& application, const std::string& commandLine, const Run& how, std::string& why)
    {
      STARTUPINFOW si{};
      si.cb = sizeof si;
      HANDLE log = nullptr, input = nullptr, reads[2] = {nullptr, nullptr}, writes[2] = {nullptr, nullptr};
      std::string seen[2];
      std::thread readers[2];
      if (!how.appendTo.empty())
      {
        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        // (written from its end, not opened with FILE_APPEND_DATA alone: a Cygwin or MSYS program, Git for Windows'
        // ssh-keygen for one, writes nothing to such a handle and still exits with 0)
        log = CreateFileW(how.appendTo.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                          how.emptied ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log == INVALID_HANDLE_VALUE)
        {
          why = "cannot open " + how.appendTo.string() + " (error " + std::to_string(GetLastError()) + ")";
          return -1;
        }
        SetFilePointerEx(log, LARGE_INTEGER{}, nullptr, FILE_END);
        si.dwFlags = STARTF_USESTDHANDLES; // (and no stdin, but a file's)
        si.hStdOutput = si.hStdError = log;
        if (!how.inputFrom.empty())
        {
          input = CreateFileW(how.inputFrom.c_str(), GENERIC_READ, FILE_SHARE_READ, &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
          if (input == INVALID_HANDLE_VALUE)
          {
            CloseHandle(log);
            why = "cannot open " + how.inputFrom.string() + " (error " + std::to_string(GetLastError()) + ")";
            return -1;
          }
          si.hStdInput = input;
        }
      }
      else if (how.seen)
      {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        HANDLE* outputs[2] = {&si.hStdOutput, &si.hStdError};
        for (int k = 0; k < 2; ++k)
        {
          *outputs[k] = GetStdHandle(k == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
          if (CreatePipe(&reads[k], &writes[k], nullptr, 1 << 16))
          {
            SetHandleInformation(writes[k], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
            *outputs[k] = writes[k];
          }
        }
      }
      PROCESS_INFORMATION pi{};
      std::wstring line = wide(commandLine);
      std::wstring directory = how.directory.empty() ? std::wstring() : how.directory.wstring();
      // (in a group: started suspended and put in its job before it runs, so that what it starts is in the job too)
      HANDLE job = how.group ? HANDLE(how.group->job) : nullptr;
      bool started = CreateProcessW(application.empty() ? nullptr : application.c_str(), line.data(), nullptr, nullptr, TRUE, job ? CREATE_SUSPENDED : 0,
                                    nullptr, directory.empty() ? nullptr : directory.c_str(), &si, &pi);
      DWORD startError = GetLastError();
      if (started && job)
      {
        AssignProcessToJobObject(job, pi.hProcess); // (failing, it runs at this process's priority)
        ResumeThread(pi.hThread);
      }
      for (int k = 0; k < 2; ++k)
        if (writes[k])
        {
          CloseHandle(writes[k]);
          readers[k] = std::thread([&, k]
          {
            char buffer[1 << 14];
            DWORD n;
            HANDLE to = GetStdHandle(k == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
            DWORD written;
            while (ReadFile(reads[k], buffer, sizeof buffer, &n, nullptr) && n > 0)
            {
              how.seen(k, buffer, n);
              WriteFile(to, buffer, n, &written, nullptr);
            }
            CloseHandle(reads[k]);
          });
        }
      for (std::thread& t : readers)
        if (t.joinable() && !started)
          t.join();
      if (input)
        CloseHandle(input);
      if (!started)
      {
        if (log)
          CloseHandle(log);
        why = "error " + std::to_string(startError);
        return -1;
      }
      CloseHandle(pi.hThread);
      WaitForSingleObject(pi.hProcess, INFINITE);
      for (std::thread& t : readers)
        if (t.joinable())
          t.join();
      DWORD code = 1;
      GetExitCodeProcess(pi.hProcess, &code);
      CloseHandle(pi.hProcess);
      if (log)
        CloseHandle(log);
      return int(code);
    }

    void (*interrupted)() = nullptr;
    BOOL WINAPI onConsoleControl(DWORD)
    {
      if (interrupted)
        interrupted();
      return FALSE; // and the process ends as it would have
    }
  }

  fs::path executablePath()
  {
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    path.resize(n);
    return fs::path(path);
  }

  int processId() { return int(GetCurrentProcessId()); }

  fs::path pathOfUtf8(const std::string& text) { return fs::path(wide(text)); }

  bool argumentsAsUtf8(int argc, char** argv, int first, std::vector<std::string>& out, std::string& why)
  {
    // Arguments another caller made (kpp's --test of a project) are taken as they are: they are not the
    // command line's.
    if (argv != __argv)
    {
      out.assign(argv + std::min(first, argc), argv + argc);
      return true;
    }
    // The C runtime parses the wide command line as it parsed the narrow one (and sets __argc again
    // to the same count).
    if (_configure_wide_argv(_crt_argv_unexpanded_arguments) != 0 || !__wargv || __argc != argc)
    {
      why = "the C runtime gave no wide arguments";
      return false;
    }
    out.clear();
    for (int i = first; i < argc; ++i)
    {
      // (WC_ERR_INVALID_CHARS: a lone surrogate fails, where it would be written as U+FFFD)
      int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, __wargv[i], -1, nullptr, 0, nullptr, nullptr);
      if (n <= 0)
      {
        why = "argument " + std::to_string(i - first + 1) + " holds a lone surrogate, which has no UTF-8 form";
        return false;
      }
      std::string text(size_t(n), '\0');
      WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, __wargv[i], -1, text.data(), n, nullptr, nullptr);
      text.resize(size_t(n) - 1);
      out.push_back(std::move(text));
    }
    return true;
  }

  const char* executableSuffix() { return ".exe"; }

  std::string pathKey(const fs::path& path)
  {
    std::wstring w = path.wstring();
    CharLowerBuffW(w.data(), DWORD(w.size()));
    return fs::path(w).string();
  }

  bool startOnLargeStack(size_t bytes, void (*fn)(void*), void* arg, LargeStackThread& thread)
  {
    struct Start
    {
      void (*fn)(void*);
      void* arg;
    };
    Start* start = new Start{fn, arg};
    HANDLE h = CreateThread(nullptr, bytes, [](void* p) -> DWORD
    {
      Start s = *static_cast<Start*>(p);
      delete static_cast<Start*>(p);
      s.fn(s.arg);
      return 0;
    }, start, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h)
    {
      delete start;
      return false;
    }
    thread.handle = h;
    return true;
  }

  void joinThread(LargeStackThread& thread)
  {
    WaitForSingleObject(thread.handle, INFINITE);
    CloseHandle(thread.handle);
    thread.handle = nullptr;
  }

  void useCompilerStackForThreads() {} // (the executable's /STACK is every thread's default)

  void noCrashReports()
  {
    // (A top-level filter that returns EXCEPTION_EXECUTE_HANDLER ends the process with the
    // exception's code; WerFault runs only for EXCEPTION_CONTINUE_SEARCH. The server sets its own,
    // which logs the stack, the same way.)
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG
    {
      char line[128];
      int n = snprintf(line, sizeof line, "kpp crashed: exception 0x%08lX at %p\n", e->ExceptionRecord->ExceptionCode,
                       e->ExceptionRecord->ExceptionAddress);
      DWORD written = 0;
      if (n > 0)
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, DWORD(n), &written, nullptr);
      return EXCEPTION_EXECUTE_HANDLER;
    });
    _set_abort_behavior(0, _CALL_REPORTFAULT); // (abort's __fastfail goes to WerFault whatever the filter)
  }
  int runOnCompilerStack(int (*fn)(int, char**), int argc, char** argv) { return fn(argc, argv); }

  FILE* openFile(const fs::path& path, const char* mode) { return _wfopen(path.c_str(), wide(mode).c_str()); }
  // (cmd /c takes the first and the last quote off a command line that starts with one: the whole is
  // quoted, so that one starting with a quoted program path keeps its quotes)
  FILE* openPipe(const std::string& command, const char* mode) { return _popen(("\"" + command + "\"").c_str(), mode); }
  int closePipe(FILE* pipe) { return _pclose(pipe); }
  const char* nullDevice() { return "NUL"; }

  PriorityGroup::PriorityGroup()
  {
    job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_BASIC_LIMIT_INFORMATION limits{};
    limits.LimitFlags = JOB_OBJECT_LIMIT_PRIORITY_CLASS;
    limits.PriorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    if (job && !SetInformationJobObject(HANDLE(job), JobObjectBasicLimitInformation, &limits, sizeof limits))
    {
      CloseHandle(HANDLE(job));
      job = nullptr; // (then shell starts its processes as without a group)
    }
  }

  PriorityGroup::~PriorityGroup()
  {
    if (job)
      CloseHandle(HANDLE(job)); // (its processes run on: no kill-on-close)
  }

  void PriorityGroup::raise()
  {
    JOBOBJECT_BASIC_LIMIT_INFORMATION limits{};
    limits.LimitFlags = JOB_OBJECT_LIMIT_PRIORITY_CLASS;
    limits.PriorityClass = NORMAL_PRIORITY_CLASS; // (the job's running processes take it at once)
    if (job)
      SetInformationJobObject(HANDLE(job), JobObjectBasicLimitInformation, &limits, sizeof limits);
  }

  int shell(const std::string& command, const fs::path& directory, PriorityGroup* lowered)
  {
    std::string line = command;
    if (!directory.empty())
    {
      // (quoted as generate.cpp's quoteArg quotes an argument for cmd)
      std::string dir = directory.string();
      if (dir.empty() || dir.find_first_of(" \t&|<>^") != std::string::npos)
        dir = "\"" + dir + "\"";
      line = "cd /d " + dir + " && " + command;
    }
    if (!lowered || !lowered->job)
      return system(("\"" + line + "\"").c_str());
    // (cmd /c as system runs it, in the group's job, which cmd's children join)
    wchar_t comspec[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH);
    std::wstring cmd = n > 0 && n < MAX_PATH ? std::wstring(comspec, n) : std::wstring(L"C:\\Windows\\System32\\cmd.exe");
    Run how;
    how.group = lowered;
    std::string why;
    return runProcess(cmd, "cmd /c \"" + line + "\"", how, why);
  }

  int shellAsIs(const std::string& line) { return system(line.c_str()); }

  size_t readStream(Stream stream, char* buffer, size_t size)
  {
    DWORD n = 0;
    return ReadFile(HANDLE(stream), buffer, DWORD(size), &n, nullptr) ? size_t(n) : 0;
  }

  void writeStream(Stream stream, const char* data, size_t size)
  {
    for (size_t done = 0; done < size;)
    {
      DWORD n = 0;
      if (!WriteFile(HANDLE(stream), data + done, DWORD(size - done), &n, nullptr) || n == 0)
        return;
      done += n;
    }
  }

  Stream createLog(const fs::path& path)
  {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? noStream : Stream(h);
  }

  void takeStandardStreams(Stream& in, Stream& out, Stream& err)
  {
    HANDLE process = GetCurrentProcess(), handles[3] = {};
    DuplicateHandle(process, GetStdHandle(STD_INPUT_HANDLE), process, &handles[0], 0, FALSE, DUPLICATE_SAME_ACCESS);
    DuplicateHandle(process, GetStdHandle(STD_OUTPUT_HANDLE), process, &handles[1], 0, FALSE, DUPLICATE_SAME_ACCESS);
    DuplicateHandle(process, GetStdHandle(STD_ERROR_HANDLE), process, &handles[2], 0, FALSE, DUPLICATE_SAME_ACCESS);
    in = Stream(handles[0]), out = Stream(handles[1]), err = Stream(handles[2]);
    fflush(stdout);
    fflush(stderr);
    int nul = _open("NUL", _O_RDWR | _O_BINARY);
    _dup2(nul, 0);
    _dup2(nul, 1);
    _dup2(nul, 2);
    _close(nul);
    SetStdHandle(STD_INPUT_HANDLE, HANDLE(_get_osfhandle(0)));
    SetStdHandle(STD_OUTPUT_HANDLE, HANDLE(_get_osfhandle(1)));
    SetStdHandle(STD_ERROR_HANDLE, HANDLE(_get_osfhandle(2)));
  }

  // A console, or the pipe a Cygwin or MSYS terminal gives its programs (Git Bash's mintty:
  // \msys-<hash>-pty0-from-master, Cygwin's \cygwin-<hash>-pty0-...), which _isatty does not take for
  // one (kovarex, 2026-11-04: `kpp` alone in Git Bash showed no menu).
  bool interactiveInput()
  {
    if (_isatty(_fileno(stdin)))
      return true;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in == nullptr || in == INVALID_HANDLE_VALUE || GetFileType(in) != FILE_TYPE_PIPE)
      return false;
    std::vector<char> buffer(sizeof(FILE_NAME_INFO) + MAX_PATH * sizeof(wchar_t));
    FILE_NAME_INFO* info = reinterpret_cast<FILE_NAME_INFO*>(buffer.data());
    if (!GetFileInformationByHandleEx(in, FileNameInfo, info, DWORD(buffer.size())))
      return false;
    std::wstring name(info->FileName, info->FileNameLength / sizeof(wchar_t));
    bool terminal = name.rfind(L"\\msys-", 0) == 0 || name.rfind(L"\\cygwin-", 0) == 0;
    return terminal && name.find(L"-pty") != std::wstring::npos && name.find(L"-from-master") != std::wstring::npos;
  }

  int run(const std::string& program, const std::vector<std::string>& arguments, const Run& how, std::string& why)
  {
    std::string command = quoted(program);
    for (const std::string& a : arguments)
      command += " " + quoted(a);
    return runProcess(wide(program), command, how, why);
  }

  int runCommandLine(const std::string& commandLine, const Run& how, std::string& why) { return runProcess(std::wstring(), commandLine, how, why); }

  void EarlyProgram::start(const std::string&, const std::vector<std::string>&) {}
  int EarlyProgram::finish(const std::string&) { return -1; }
  EarlyProgram::~EarlyProgram() {}

  int runUntilDone(const std::string& program, const std::vector<std::string>& arguments, std::string& why) { return run(program, arguments, Run{}, why); }

  int readUntilDone(const std::vector<std::string>& command, const fs::path& errorsTo, std::string& out)
  {
    std::string line; // (cmd's: a word in quotes where cmd would read it as more than a word)
    for (const std::string& word : command)
      line += (line.empty() ? "" : " ") + (word.empty() || word.find_first_of(" \t&|<>^") != std::string::npos ? "\"" + word + "\"" : word);
    if (!errorsTo.empty())
      line += " 2>\"" + errorsTo.string() + "\"";
    FILE* pipe = openPipe(line, "rb");
    if (!pipe)
      return -1;
    char buffer[4096];
    for (size_t n; (n = fread(buffer, 1, sizeof buffer, pipe)) > 0;)
      out.append(buffer, n);
    return closePipe(pipe);
  }

  void takeDoneChannel() {}
  void sayDone(int) {}

  void onInterrupt(void (*fn)())
  {
    interrupted = fn;
    SetConsoleCtrlHandler(onConsoleControl, TRUE);
  }

  std::string machineDescription()
  {
    std::string cpu = "an unknown processor";
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
      char name[256] = {};
      DWORD size = sizeof name - 1, type = 0;
      if (RegQueryValueExA(key, "ProcessorNameString", nullptr, &type, reinterpret_cast<BYTE*>(name), &size) == ERROR_SUCCESS && type == REG_SZ)
        cpu = name;
      RegCloseKey(key);
      while (!cpu.empty() && cpu.back() == ' ')
        cpu.pop_back();
    }
    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
    std::vector<char> buffer(length);
    unsigned cores = 0;
    if (length && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &length))
      for (DWORD at = 0; at < length; ++cores)
        at += reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data() + at)->Size;
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    char line[512];
    snprintf(line, sizeof line, "%s, %u cores, %lu threads, %.0f GB", cpu.c_str(), cores, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
             double(memory.ullTotalPhys) / (1024.0 * 1024 * 1024));
    return line;
  }

  int machineLoad()
  {
    FILETIME idle[2], kernel[2], user[2];
    GetSystemTimes(&idle[0], &kernel[0], &user[0]);
    Sleep(1000);
    GetSystemTimes(&idle[1], &kernel[1], &user[1]);
    auto ticks = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    uint64_t idled = ticks(idle[1]) - ticks(idle[0]), all = ticks(kernel[1]) - ticks(kernel[0]) + ticks(user[1]) - ticks(user[0]); // (kernel time includes idle)
    return all ? int(100.0 * double(all - idled) / double(all) + 0.5) : 0;
  }

  double machineBusySeconds()
  {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user))
      return -1;
    auto ticks = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user) - ticks(idle)) / 1e7; // (kernel time includes idle; 100 ns ticks)
  }

  double groupCpuSeconds(const PriorityGroup& group)
  {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    if (!group.job || !QueryInformationJobObject(HANDLE(group.job), JobObjectBasicAccountingInformation, &info, sizeof info, nullptr))
      return -1;
    return double(info.TotalUserTime.QuadPart + info.TotalKernelTime.QuadPart) / 1e7;
  }

  bool FileLock::shared(const fs::path& path)
  {
    release();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
      return false;
    handle_ = intptr_t(h), path_ = path;
    return true;
  }

  bool FileLock::alone(const fs::path& path)
  {
    release();
    HANDLE h = CreateFileW(path.c_str(), DELETE | GENERIC_READ, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE)
      return false;
    handle_ = intptr_t(h), path_ = path;
    return true;
  }

  bool FileLock::aloneWithin(const fs::path& path, std::chrono::milliseconds wait)
  {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point until = Clock::now() + wait;
    std::optional<Clock::time_point> denied; // since when ERROR_ACCESS_DENIED
    while (!alone(path))
    {
      // ERROR_SHARING_VIOLATION: held. ERROR_ACCESS_DENIED: let go, but not deleted yet, which is over in a moment, or a
      // directory where no file can be made.
      const DWORD why = GetLastError();
      const Clock::time_point now = Clock::now();
      if (why != ERROR_ACCESS_DENIED)
        denied.reset();
      else if (!denied)
        denied = now;
      if (now >= until || (denied ? now - *denied > std::chrono::seconds(1) : why != ERROR_SHARING_VIOLATION))
        return false;
      Sleep(5);
    }
    return true;
  }

  void FileLock::touch()
  {
    if (handle_ == -1)
      return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    SetFileTime(HANDLE(handle_), nullptr, nullptr, &now);
  }

  void FileLock::release()
  {
    if (handle_ != -1)
      CloseHandle(HANDLE(handle_));
    handle_ = -1;
  }
#else
  namespace
  {
    void (*interrupted)() = nullptr;
    void onSignal(int signal)
    {
      if (interrupted)
        interrupted();
      ::signal(signal, SIG_DFL); // and the process ends as it would have
      ::raise(signal);
    }

    // posix_spawn of argv, as run describes.
    int spawnAndWait(const std::vector<std::string>& argv, const Run& how, std::string& why)
    {
      posix_spawn_file_actions_t actions;
      posix_spawn_file_actions_init(&actions);
      int pipes[2][2] = {{-1, -1}, {-1, -1}};
      if (!how.appendTo.empty())
      {
        posix_spawn_file_actions_addopen(&actions, 0, how.inputFrom.empty() ? "/dev/null" : how.inputFrom.c_str(), O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 1, how.appendTo.c_str(), O_WRONLY | O_CREAT | O_APPEND | (how.emptied ? O_TRUNC : 0), 0644);
        posix_spawn_file_actions_adddup2(&actions, 1, 2);
      }
      else if (how.seen)
        for (int k = 0; k < 2; ++k)
          if (pipe(pipes[k]) == 0)
          {
            posix_spawn_file_actions_adddup2(&actions, pipes[k][1], k + 1);
            posix_spawn_file_actions_addclose(&actions, pipes[k][0]);
            posix_spawn_file_actions_addclose(&actions, pipes[k][1]);
          }
      if (!how.directory.empty())
        posix_spawn_file_actions_addchdir_np(&actions, how.directory.c_str());
      std::vector<char*> args;
      for (const std::string& a : argv)
        args.push_back(const_cast<char*>(a.c_str()));
      args.push_back(nullptr);
      pid_t pid = 0;
      int error = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);
      posix_spawn_file_actions_destroy(&actions);
      std::thread readers[2];
      for (int k = 0; k < 2; ++k)
        if (pipes[k][1] != -1)
        {
          close(pipes[k][1]);
          readers[k] = std::thread([&, k]
          {
            char buffer[1 << 14];
            ssize_t n;
            while ((n = read(pipes[k][0], buffer, sizeof buffer)) > 0)
            {
              how.seen(k, buffer, size_t(n));
              for (ssize_t at = 0; at < n;)
              {
                ssize_t w = write(k + 1, buffer + at, size_t(n - at));
                if (w <= 0)
                  break;
                at += w;
              }
            }
            close(pipes[k][0]);
          });
        }
      for (std::thread& t : readers)
        if (t.joinable() && error != 0)
          t.join();
      if (error != 0)
      {
        why = strerror(error);
        return -1;
      }
      int status = 0;
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
      {
      }
      for (std::thread& t : readers)
        if (t.joinable())
          t.join();
      if (WIFEXITED(status))
        return WEXITSTATUS(status);
      return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    }
  }

  fs::path executablePath()
  {
#if defined(__linux__)
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#elif defined(__FreeBSD__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    char path[4096];
    size_t size = sizeof path;
    return sysctl(mib, 4, path, &size, nullptr, 0) == 0 ? fs::path(path) : fs::path();
#elif defined(__APPLE__)
    char path[4096];
    uint32_t size = sizeof path;
    return _NSGetExecutablePath(path, &size) == 0 ? fs::weakly_canonical(path) : fs::path();
#endif
  }

  int processId() { return int(getpid()); }

  fs::path pathOfUtf8(const std::string& text) { return fs::path(text); }

  bool argumentsAsUtf8(int argc, char** argv, int first, std::vector<std::string>& out, std::string&)
  {
    out.assign(argv + std::min(first, argc), argv + argc);
    return true;
  }

  const char* executableSuffix() { return ""; }

  std::string pathKey(const fs::path& path) { return path.string(); }

  // (glibc's and FreeBSD's thread stacks are mappings that take memory as they are touched, as a
  // Windows reservation does: the default 8 MB is less than the game's deepest code needs)
  bool startOnLargeStack(size_t bytes, void (*fn)(void*), void* arg, LargeStackThread& thread)
  {
    struct Start
    {
      void (*fn)(void*);
      void* arg;
    };
    Start* start = new Start{fn, arg};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, bytes);
    pthread_t* t = new pthread_t;
    int error = pthread_create(t, &attributes, [](void* p) -> void*
    {
      Start s = *static_cast<Start*>(p);
      delete static_cast<Start*>(p);
      s.fn(s.arg);
      return nullptr;
    }, start);
    pthread_attr_destroy(&attributes);
    if (error != 0)
    {
      delete start;
      delete t;
      return false;
    }
    thread.handle = t;
    return true;
  }

  void joinThread(LargeStackThread& thread)
  {
    pthread_t* t = static_cast<pthread_t*>(thread.handle);
    pthread_join(*t, nullptr);
    delete t;
    thread.handle = nullptr;
  }

#if defined(__APPLE__)
  // macOS has no default stack size for new threads (glibc's pthread_setattr_default_np): a thread is
  // given 512 KB, and the compiler's deep recursions (a template nested thousands deep, an if constexpr
  // chain) overflowed it (spec on CI's macOS runner, 2026-11-13). kpp's own pthread_create, below, which
  // its std::threads call (the executable's definition is the one its code links), gives a thread
  // started without attributes compilerStack once useCompilerStackForThreads has run.
  std::atomic<bool> compilerStackForThreads{false};
#endif

  void useCompilerStackForThreads()
  {
#if defined(__APPLE__)
    compilerStackForThreads = true;
#endif
#if defined(__GLIBC__)
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, compilerStack);
    pthread_setattr_default_np(&attributes);
    pthread_attr_destroy(&attributes);
#endif
  }

  void noCrashReports() {}

  int runOnCompilerStack(int (*fn)(int, char**), int argc, char** argv)
  {
    struct Run
    {
      int (*fn)(int, char**);
      int argc;
      char** argv;
      int result;
    } run{fn, argc, argv, 0};
    LargeStackThread thread;
    if (!startOnLargeStack(compilerStack, [](void* p)
    {
      Run* r = static_cast<Run*>(p);
      r->result = r->fn(r->argc, r->argv);
    }, &run, thread))
      return fn(argc, argv); // (no thread: the main one's stack, which the evaluator's stack check still guards)
    joinThread(thread);
    return run.result;
  }

  FILE* openFile(const fs::path& path, const char* mode) { return fopen(path.c_str(), mode); }
  // (popen takes "r" or "w" alone: a pipe has no text mode to leave)
  FILE* openPipe(const std::string& command, const char* mode) { return popen(command.c_str(), std::string(mode).find('w') != std::string::npos ? "w" : "r"); }

  int closePipe(FILE* pipe)
  {
    int status = pclose(pipe);
    if (status == -1)
      return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
  }

  const char* nullDevice() { return "/dev/null"; }

  namespace
  {
    int exitCodeOf(int status)
    {
      if (status == -1)
        return -1;
      return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
  }

  PriorityGroup::PriorityGroup() {}
  PriorityGroup::~PriorityGroup() {}
  void PriorityGroup::raise() {}

  int shell(const std::string& command, const fs::path& directory, PriorityGroup*)
  {
    if (directory.empty())
      return exitCodeOf(system(command.c_str()));
    std::string dir = directory.string(), quoted = "'";
    for (char c : dir)
      quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return exitCodeOf(system(("cd " + quoted + "' && " + command).c_str()));
  }

  int shellAsIs(const std::string& line) { return exitCodeOf(system(line.c_str())); }

  size_t readStream(Stream stream, char* buffer, size_t size)
  {
    for (;;)
    {
      ssize_t n = read(int(stream), buffer, size);
      if (n >= 0)
        return size_t(n);
      if (errno != EINTR)
        return 0;
    }
  }

  void writeStream(Stream stream, const char* data, size_t size)
  {
    for (size_t done = 0; done < size;)
    {
      ssize_t n = write(int(stream), data + done, size - done);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        return;
      done += size_t(n);
    }
  }

  Stream createLog(const fs::path& path)
  {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    return fd < 0 ? noStream : Stream(fd);
  }

  void takeStandardStreams(Stream& in, Stream& out, Stream& err)
  {
    fflush(stdout);
    fflush(stderr);
    in = Stream(fcntl(0, F_DUPFD_CLOEXEC, 3));
    out = Stream(fcntl(1, F_DUPFD_CLOEXEC, 3));
    err = Stream(fcntl(2, F_DUPFD_CLOEXEC, 3));
    int nul = open("/dev/null", O_RDWR);
    dup2(nul, 0);
    dup2(nul, 1);
    dup2(nul, 2);
    if (nul > 2)
      close(nul);
  }

  bool interactiveInput() { return isatty(fileno(stdin)); }

  int run(const std::string& program, const std::vector<std::string>& arguments, const Run& how, std::string& why)
  {
    std::vector<std::string> argv{program};
    argv.insert(argv.end(), arguments.begin(), arguments.end());
    return spawnAndWait(argv, how, why);
  }

  // The words of a command line, where /bin/sh would only split it: into words of letters, digits and the signs options and
  // paths have, parts of them in double quotes or after a backslash. False where the shell would do more with it (a
  // redirection, a variable, a pattern, another command).
  static bool plainWords(const std::string& line, std::vector<std::string>& words)
  {
    std::string word;
    bool started = false, quoted = false;
    for (size_t i = 0; i < line.size(); ++i)
    {
      const char c = line[i];
      if (!quoted && (c == ' ' || c == '\t'))
      {
        if (started)
          words.push_back(word);
        word.clear();
        started = false;
        continue;
      }
      if (c == '"')
        quoted = !quoted;
      else if (c == '\\')
      {
        if (++i == line.size() || line[i] == '\n')
          return false;
        if (quoted && !strchr("\"\\$`", line[i])) // (a backslash in quotes before another character is one)
          word += c;
        word += line[i];
      }
      else if (isalnum((unsigned char)c) || strchr("_-+./:,@%^", c) || (c == '=' && !words.empty()) || (c == '~' && started) || (c & 0x80) ||
               (quoted && !strchr("$`!", c)))
        word += c;
      else
        return false;
      started = true;
    }
    if (started)
      words.push_back(word);
    return !quoted && !words.empty();
  }

  int runCommandLine(const std::string& commandLine, const Run& how, std::string& why)
  {
    std::vector<std::string> words;
    if (plainWords(commandLine, words))
      if (int code = spawnAndWait(words, how, why); code != -1)
        return code;
    // (also where its first word is no program: one of the shell's own commands, or neither, which the shell says)
    return spawnAndWait({"/bin/sh", "-c", commandLine}, how, why);
  }

  static bool closedInChildren(int (&ends)[2]) // (a pipe, neither end of which a process started meanwhile keeps)
  {
#if defined(__APPLE__)
    return pipe(ends) == 0 && fcntl(ends[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(ends[1], F_SETFD, FD_CLOEXEC) == 0;
#else
    return pipe2(ends, O_CLOEXEC) == 0;
#endif
  }

  // runUntilDone and readUntilDone (out: what the process prints, read until it lets its stdout go, as sayDone does).
  static int untilDone(const std::string& program, const std::vector<std::string>& arguments, std::string* out, const fs::path& errorsTo, std::string& why)
  {
    int done[2], printed[2] = {-1, -1};
    if (!closedInChildren(done))
      return out ? -1 : run(program, arguments, Run{}, why);
    if (out && !closedInChildren(printed))
    {
      close(done[0]);
      close(done[1]);
      return -1;
    }
    // The write end, and only it, goes to the child (posix_spawn's dup2 onto a descriptor without O_CLOEXEC), its number
    // in the child's environment; the parent's copy closed once it is started, so that the read below ends with the
    // child (and with whatever it started that kept the pipe, which takeDoneChannel prevents).
    constexpr int childEnd = 199;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, done[1], childEnd);
    if (out)
      posix_spawn_file_actions_adddup2(&actions, printed[1], 1);
    if (!errorsTo.empty())
      posix_spawn_file_actions_addopen(&actions, 2, errorsTo.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    std::vector<std::string> variables;
    for (char** e = environ; *e; ++e)
      if (strncmp(*e, "KPP_DONE_FD=", 12) != 0)
        variables.push_back(*e);
    variables.push_back("KPP_DONE_FD=" + std::to_string(childEnd));
    std::vector<char*> env, args{const_cast<char*>(program.c_str())};
    for (std::string& v : variables)
      env.push_back(v.data());
    env.push_back(nullptr);
    for (const std::string& a : arguments)
      args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    pid_t pid = 0;
    int error = posix_spawnp(&pid, program.c_str(), &actions, nullptr, args.data(), env.data());
    posix_spawn_file_actions_destroy(&actions);
    close(done[1]);
    if (out)
      close(printed[1]);
    if (error != 0)
    {
      close(done[0]);
      if (out)
        close(printed[0]);
      why = strerror(error);
      return -1;
    }
    if (out)
    {
      char buffer[65536];
      for (size_t n; (n = readStream(Stream(printed[0]), buffer, sizeof buffer)) > 0;)
        out->append(buffer, n);
      close(printed[0]);
    }
    unsigned char said[4];
    size_t got = 0;
    for (ssize_t n; got < sizeof said && ((n = read(done[0], said + got, sizeof said - got)) > 0 || (n < 0 && errno == EINTR));)
      got += n > 0 ? size_t(n) : 0;
    close(done[0]);
    auto reap = [pid]
    {
      int status = 0;
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
      {
      }
      return status;
    };
    if (got == sizeof said)
    {
      std::thread(reap).detach(); // (its exit, which only gives its memory back, beside what comes next)
      return int(uint32_t(said[0]) | uint32_t(said[1]) << 8 | uint32_t(said[2]) << 16 | uint32_t(said[3]) << 24);
    }
    int status = reap();
    if (WIFEXITED(status))
      return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
  }

  void EarlyProgram::start(const std::string& program, const std::vector<std::string>& first)
  {
    int ends[2];
    if (process_ != -1 || access("/dev/fd/0", F_OK) != 0 || !closedInChildren(ends))
      return;
    constexpr int childEnd = 199;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[0], childEnd);
    std::vector<std::string> words{program};
    words.insert(words.end(), first.begin(), first.end());
    words.push_back("@/dev/fd/" + std::to_string(childEnd));
    std::vector<char*> args;
    for (std::string& w : words)
      args.push_back(w.data());
    args.push_back(nullptr);
    pid_t pid = 0;
    int error = posix_spawnp(&pid, program.c_str(), &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[0]);
    if (error != 0)
    {
      close(ends[1]);
      return;
    }
    program_ = program;
    process_ = pid;
    arguments_ = ends[1];
  }

  int EarlyProgram::finish(const std::string& response)
  {
    // (a program that ended meanwhile reads nothing: the write fails, with a SIGPIPE taken here, and its exit code tells)
    sigset_t broken, before;
    sigemptyset(&broken);
    sigaddset(&broken, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &broken, &before);
    for (size_t at = 0; at < response.size();)
    {
      ssize_t n = write(arguments_, response.data() + at, response.size() - at);
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0 && errno == EPIPE)
      {
        int signal = 0;
        sigwait(&broken, &signal);
      }
      if (n <= 0)
        break;
      at += size_t(n);
    }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    close(arguments_);
    int status = 0;
    while (waitpid(pid_t(process_), &status, 0) < 0 && errno == EINTR)
    {
    }
    process_ = -1;
    return exitCodeOf(status);
  }

  EarlyProgram::~EarlyProgram()
  {
    if (process_ == -1)
      return;
    kill(pid_t(process_), SIGKILL);
    close(arguments_);
    std::thread([pid = pid_t(process_)]
    {
      int status = 0;
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
      {
      }
    }).detach(); // (its end beside what comes next)
  }

  int runUntilDone(const std::string& program, const std::vector<std::string>& arguments, std::string& why)
  {
    return untilDone(program, arguments, nullptr, {}, why);
  }

  int readUntilDone(const std::vector<std::string>& command, const fs::path& errorsTo, std::string& out)
  {
    std::string why;
    return untilDone(command[0], {command.begin() + 1, command.end()}, &out, errorsTo, why);
  }

  namespace
  {
    int doneChannel = -1;
  }

  void takeDoneChannel()
  {
    const char* fd = getenv("KPP_DONE_FD");
    if (!fd)
      return;
    int channel = atoi(fd);
    unsetenv("KPP_DONE_FD"); // (and closed in what it starts: a compile server's process must not hold its parent's pipe)
    if (channel > 2 && fcntl(channel, F_SETFD, FD_CLOEXEC) == 0)
      doneChannel = channel;
  }

  void sayDone(int code)
  {
    if (doneChannel < 0)
      return;
    // Its stdout and stderr let go first (flushed by the caller): what reads the build through a pipe sees its end
    // with the project build's, not once this process has ended.
    if (int nul = open("/dev/null", O_RDWR); nul >= 0)
    {
      dup2(nul, 1);
      dup2(nul, 2);
      if (nul > 2)
        close(nul);
    }
    unsigned char said[4] = {uint8_t(code), uint8_t(code >> 8), uint8_t(code >> 16), uint8_t(code >> 24)};
    for (size_t at = 0; at < sizeof said;)
    {
      ssize_t n = write(doneChannel, said + at, sizeof said - at);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        break;
      at += size_t(n);
    }
    close(doneChannel);
    doneChannel = -1;
  }

  void onInterrupt(void (*fn)())
  {
    interrupted = fn;
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    signal(SIGHUP, onSignal);
  }

  std::string machineDescription()
  {
    std::string cpu = "an unknown processor";
    unsigned threads = std::thread::hardware_concurrency(), cores = 0;
    double memory = 0;
#if defined(__linux__)
    if (FILE* f = fopen("/proc/cpuinfo", "r"))
    {
      char line[1024];
      std::string physical, core;
      std::vector<std::string> seenCores;
      while (fgets(line, sizeof line, f))
      {
        std::string text = line;
        auto value = [&] { size_t colon = text.find(':'); std::string v = colon == std::string::npos ? "" : text.substr(colon + 1); while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(0, 1); while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back(); return v; };
        if (text.rfind("model name", 0) == 0 && cpu == "an unknown processor")
          cpu = value();
        else if (text.rfind("physical id", 0) == 0)
          physical = value();
        else if (text.rfind("core id", 0) == 0)
        {
          std::string id = physical + ":" + value();
          if (std::find(seenCores.begin(), seenCores.end(), id) == seenCores.end())
            seenCores.push_back(id);
        }
      }
      fclose(f);
      cores = unsigned(seenCores.size());
    }
    if (FILE* f = fopen("/proc/meminfo", "r"))
    {
      unsigned long long kb = 0;
      if (fscanf(f, "MemTotal: %llu kB", &kb) == 1)
        memory = double(kb) / (1024.0 * 1024);
      fclose(f);
    }
#elif defined(__FreeBSD__) || defined(__APPLE__)
    char name[256] = {};
    size_t size = sizeof name - 1;
    if (sysctlbyname("hw.model", name, &size, nullptr, 0) == 0)
      cpu = name;
    unsigned long long bytes = 0;
    size = sizeof bytes;
    if (sysctlbyname(
#if defined(__APPLE__)
          "hw.memsize",
#else
          "hw.physmem",
#endif
          &bytes, &size, nullptr, 0) == 0)
      memory = double(bytes) / (1024.0 * 1024 * 1024);
#endif
    char line[512];
    if (cores)
      snprintf(line, sizeof line, "%s, %u cores, %u threads, %.0f GB", cpu.c_str(), cores, threads, memory);
    else
      snprintf(line, sizeof line, "%s, %u threads, %.0f GB", cpu.c_str(), threads, memory);
    return line;
  }

  double machineBusySeconds()
  {
#if defined(__linux__)
    FILE* f = fopen("/proc/stat", "r");
    if (!f)
      return -1;
    unsigned long long v[8] = {};
    int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    fclose(f);
    if (n < 4)
      return -1;
    unsigned long long busy = 0;
    for (int i = 0; i < n; ++i)
      if (i != 3 && i != 4) // (idle, iowait)
        busy += v[i];
    long hz = sysconf(_SC_CLK_TCK);
    return hz > 0 ? double(busy) / double(hz) : -1;
#else
    return -1;
#endif
  }

  double groupCpuSeconds(const PriorityGroup&) { return -1; }

  int machineLoad()
  {
#if defined(__linux__)
    // /proc/stat's first line: the jiffies of user, nice, system, idle, iowait, irq, softirq, steal.
    auto sample = [](unsigned long long& idle, unsigned long long& all)
    {
      idle = all = 0;
      FILE* f = fopen("/proc/stat", "r");
      if (!f)
        return false;
      unsigned long long v[8] = {};
      int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
      fclose(f);
      if (n < 4)
        return false;
      for (int i = 0; i < n; ++i)
        all += v[i];
      idle = v[3] + (n > 4 ? v[4] : 0);
      return true;
    };
    unsigned long long idle[2], all[2];
    if (!sample(idle[0], all[0]))
      return -1;
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (!sample(idle[1], all[1]))
      return -1;
    unsigned long long total = all[1] - all[0], idled = idle[1] - idle[0];
    return total ? int(100.0 * double(total - idled) / double(total) + 0.5) : 0;
#elif defined(__FreeBSD__)
    // kern.cp_time: user, nice, system, interrupt, idle.
    auto sample = [](unsigned long long& idle, unsigned long long& all)
    {
      long times[5] = {};
      size_t size = sizeof times;
      if (sysctlbyname("kern.cp_time", times, &size, nullptr, 0) != 0)
        return false;
      all = 0;
      for (long t : times)
        all += (unsigned long long)t;
      idle = (unsigned long long)times[4];
      return true;
    };
    unsigned long long idle[2], all[2];
    if (!sample(idle[0], all[0]))
      return -1;
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (!sample(idle[1], all[1]))
      return -1;
    unsigned long long total = all[1] - all[0], idled = idle[1] - idle[0];
    return total ? int(100.0 * double(total - idled) / double(total) + 0.5) : 0;
#else
    return -1;
#endif
  }

  // flock: shared by every run, exclusive for the cleanup. A lock taken on a file the cleanup deleted
  // meanwhile (the path now another file, or none) is let go and taken again. errno is EWOULDBLOCK where another holds it.
  namespace
  {
    intptr_t lockFile(const fs::path& path, int how)
    {
      for (int attempt = 0; attempt < 2; ++attempt)
      {
        int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd < 0)
          return -1;
        if (flock(fd, how | LOCK_NB) != 0)
        {
          const int why = errno;
          close(fd);
          errno = why;
          return -1;
        }
        struct stat held{}, now{};
        if (fstat(fd, &held) == 0 && stat(path.c_str(), &now) == 0 && held.st_ino == now.st_ino && held.st_dev == now.st_dev)
          return fd;
        close(fd);
      }
      errno = EWOULDBLOCK; // (others take it and let it go, one after the other)
      return -1;
    }
  }

  bool FileLock::shared(const fs::path& path)
  {
    release();
    handle_ = lockFile(path, LOCK_SH);
    if (handle_ == -1)
      return false;
    path_ = path;
    return true;
  }

  // Alone, the file goes when let go, as Windows' FILE_FLAG_DELETE_ON_CLOSE has it: remembered by a
  // negative handle.
  bool FileLock::alone(const fs::path& path)
  {
    release();
    intptr_t fd = lockFile(path, LOCK_EX);
    if (fd == -1)
      return false;
    handle_ = -2 - fd, path_ = path;
    return true;
  }

  bool FileLock::aloneWithin(const fs::path& path, std::chrono::milliseconds wait)
  {
    for (const auto until = std::chrono::steady_clock::now() + wait; !alone(path);)
    {
      if (errno != EWOULDBLOCK || std::chrono::steady_clock::now() >= until)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }

  void FileLock::touch()
  {
    if (handle_ >= 0)
      futimens(int(handle_), nullptr);
  }

  void FileLock::release()
  {
    if (handle_ >= 0)
      close(int(handle_));
    else if (handle_ < -1)
    {
      unlink(path_.c_str());
      close(int(-2 - handle_));
    }
    handle_ = -1;
  }
#endif

  fs::path findOnPath(const std::string& name)
  {
    const char* path = getenv("PATH");
    if (!path)
      return {};
#ifdef _WIN32
    const char separator = ';';
#else
    const char separator = ':';
#endif
    std::string list = path, file = name + executableSuffix();
    for (size_t at = 0; at <= list.size();)
    {
      size_t end = std::min(list.find(separator, at), list.size());
      if (end > at)
      {
        std::error_code ec;
        fs::path candidate = fs::path(list.substr(at, end - at)) / file;
        if (fs::is_regular_file(candidate, ec))
          return candidate;
      }
      at = end + 1;
    }
    return {};
  }

#if defined(__linux__)
  // (KPP_LOADED_FD is a socket that keeps messages apart. A request: its number, then the file its messages go to and main's
  // arguments, each ended by a zero. An answer: the number, and the copy's status as waitpid gives it; number 0 says first
  // that the program is loaded.)
  const char* LoadedProgram::librarySource()
  {
    return R"(/* host::LoadedProgram's library (kpp, host.cpp): takes the place of a program's main. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

typedef int Main(int, char**, char**);
typedef struct Answer { uint32_t number; int32_t status; } Answer;
enum { most = 1024 };
static Main* program;
static struct { pid_t process; uint32_t number; } copies[most];
static int count;
static char request[1 << 18];
extern char** environ;

static int copy(char* at, char* end)
{
  int log = open(at, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644), words = 0;
  if (log < 0 || dup2(log, 1) < 0 || dup2(log, 2) < 0)
    _exit(127);
  close(log);
  char** arguments = malloc(sizeof(char*) * (size_t)(end - at));
  while ((at += strlen(at) + 1) < end)
    arguments[words++] = at;
  arguments[words] = 0;
  return program(words, arguments, environ);
}

static int serve(int argc, char** argv, char** variables)
{
  const char* channel = getenv("KPP_LOADED_FD");
  if (!channel)
    return program(argc, argv, variables);
  int from = atoi(channel);
  const char* others = getenv("KPP_LOADED_PRELOAD");
  if (others)
    setenv("LD_PRELOAD", others, 1);
  else
    unsetenv("LD_PRELOAD");
  unsetenv("KPP_LOADED_PRELOAD");
  unsetenv("KPP_LOADED_FD");
  sigset_t ends, before;
  sigemptyset(&ends);
  sigaddset(&ends, SIGCHLD);
  sigprocmask(SIG_BLOCK, &ends, &before);
  int ended = signalfd(-1, &ends, SFD_NONBLOCK | SFD_CLOEXEC);
  Answer answer = {0, 0};
  if (ended < 0 || fcntl(from, F_SETFD, FD_CLOEXEC) < 0 || send(from, &answer, sizeof answer, MSG_NOSIGNAL) < 0)
    return 1;
  for (;;)
  {
    struct pollfd ready[2] = {{ended, POLLIN, 0}, {count < most ? from : -1, POLLIN, 0}};
    if (poll(ready, 2, -1) < 0)
      continue;
    if (ready[0].revents)
    {
      struct signalfd_siginfo one;
      while (read(ended, &one, sizeof one) > 0)
      {
      }
      pid_t process;
      while ((process = waitpid(-1, &answer.status, WNOHANG)) > 0)
        for (int i = 0; i < count; ++i)
          if (copies[i].process == process)
          {
            answer.number = copies[i].number;
            copies[i] = copies[--count];
            send(from, &answer, sizeof answer, MSG_NOSIGNAL);
            break;
          }
    }
    if (!ready[1].revents)
      continue;
    ssize_t size = recv(from, request, sizeof request, 0);
    if (size <= 4)
      return 0;
    pid_t process = fork();
    if (process == 0)
    {
      close(from);
      close(ended);
      sigprocmask(SIG_SETMASK, &before, 0);
      exit(copy(request + 4, request + size));
    }
    memcpy(&answer.number, request, 4);
    answer.status = -1;
    if (process < 0)
      send(from, &answer, sizeof answer, MSG_NOSIGNAL);
    else
    {
      copies[count].process = process;
      copies[count++].number = answer.number;
    }
  }
}

int __libc_start_main(Main* main, int argc, char** argv, void (*init)(void), void (*fini)(void), void (*loader)(void), void* stack)
{
  int (*system)(Main*, int, char**, void (*)(void), void (*)(void), void (*)(void), void*) = dlsym(RTLD_NEXT, "__libc_start_main");
  program = main;
  return system(serve, argc, argv, init, fini, loader, stack);
}
)";
  }

  struct LoadedProgram::State
  {
    struct Answer
    {
      uint32_t number;
      int32_t status;
    };
    struct Waiting
    {
      std::condition_variable answered;
      bool done = false;
      int status = -1;
    };
    std::string program;
    int requests = -1;
    pid_t process = -1;
    std::thread answers;
    std::mutex mutex; // (of what follows)
    std::condition_variable said;
    bool known = false, serves = false; // (whether it is loaded: known once it said so or ended)
    uint32_t last = 0;
    std::unordered_map<uint32_t, Waiting*> waiting;

    void readAnswers()
    {
      Answer answer;
      for (ssize_t n; (n = recv(requests, &answer, sizeof answer, 0)) == ssize_t(sizeof answer) || (n < 0 && errno == EINTR);)
      {
        std::lock_guard lock(mutex);
        std::error_code ec;
        if (n < 0)
          continue;
        if (answer.number == 0) // (loaded: the program, and not what runs a script of its name)
        {
          serves = fs::equivalent("/proc/" + std::to_string(process) + "/exe", program, ec);
          known = true;
          said.notify_all();
        }
        else if (auto it = waiting.find(answer.number); it != waiting.end())
        {
          it->second->status = answer.status;
          it->second->done = true;
          it->second->answered.notify_one();
          waiting.erase(it);
        }
      }
      std::lock_guard lock(mutex);
      serves = false;
      known = true;
      said.notify_all();
      for (auto& [number, one] : waiting)
      {
        one->done = true;
        one->answered.notify_one();
      }
      waiting.clear();
    }
  };

  LoadedProgram::LoadedProgram(const std::string& program, const fs::path& library)
  {
    int ends[2];
    if (program.find('/') == std::string::npos || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends) != 0)
      return;
    constexpr int childEnd = 199;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, 1, 2);
    posix_spawn_file_actions_adddup2(&actions, ends[1], childEnd);
    std::vector<std::string> variables;
    std::string preload = "LD_PRELOAD=" + library.string();
    for (char** e = environ; *e; ++e)
      if (strncmp(*e, "LD_PRELOAD=", 11) == 0)
      {
        preload += std::string(":") + (*e + 11);
        variables.push_back(std::string("KPP_LOADED_PRELOAD=") + (*e + 11));
      }
      else
        variables.push_back(*e);
    variables.push_back(preload);
    variables.push_back("KPP_LOADED_FD=" + std::to_string(childEnd));
    std::vector<char*> env, args{const_cast<char*>(program.c_str()), nullptr};
    for (std::string& v : variables)
      env.push_back(v.data());
    env.push_back(nullptr);
    pid_t pid = 0;
    int error = posix_spawn(&pid, program.c_str(), &actions, nullptr, args.data(), env.data());
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (error != 0)
    {
      close(ends[0]);
      return;
    }
    state_ = std::make_unique<State>();
    state_->program = program;
    state_->requests = ends[0];
    state_->process = pid;
    state_->answers = std::thread([state = state_.get()] { state->readAnswers(); });
  }

  LoadedProgram::~LoadedProgram()
  {
    if (!state_)
      return;
    kill(state_->process, SIGKILL);
    state_->answers.join();
    close(state_->requests);
    int status = 0;
    while (waitpid(state_->process, &status, 0) < 0 && errno == EINTR)
    {
    }
  }

  bool LoadedProgram::waitUntilLoaded()
  {
    if (!state_)
      return false;
    std::unique_lock lock(state_->mutex);
    state_->said.wait(lock, [&] { return state_->known; });
    return state_->serves;
  }

  int LoadedProgram::run(const std::string& commandLine, const Run& how)
  {
    std::vector<std::string> words;
    if (!state_ || !how.emptied || !how.directory.empty() || !how.inputFrom.empty() || !plainWords(commandLine, words) || words[0] != state_->program)
      return -1;
    State::Waiting one;
    uint32_t number = 0;
    {
      std::lock_guard lock(state_->mutex);
      if (!state_->serves)
        return -1;
      number = ++state_->last;
      state_->waiting.emplace(number, &one);
    }
    std::string request(reinterpret_cast<const char*>(&number), sizeof number);
    request += how.appendTo.string() + '\0';
    for (const std::string& word : words)
      request += word + '\0';
    ssize_t sent;
    while ((sent = send(state_->requests, request.data(), request.size(), MSG_NOSIGNAL)) < 0 && errno == EINTR)
    {
    }
    std::unique_lock lock(state_->mutex);
    if (sent < 0) // (it ended, or the command is longer than a message)
    {
      state_->waiting.erase(number);
      return -1;
    }
    one.answered.wait(lock, [&] { return one.done; });
    return one.status == -1 ? -1 : exitCodeOf(one.status);
  }
#else
  struct LoadedProgram::State
  {
  };
  LoadedProgram::LoadedProgram(const std::string&, const fs::path&) {}
  LoadedProgram::~LoadedProgram() {}
  bool LoadedProgram::waitUntilLoaded() { return false; }
  int LoadedProgram::run(const std::string&, const Run&) { return -1; }
  const char* LoadedProgram::librarySource() { return ""; }
#endif

  FileLock::FileLock(FileLock&& other) noexcept : path_(std::move(other.path_)), handle_(other.handle_) { other.handle_ = -1; }

  FileLock& FileLock::operator=(FileLock&& other) noexcept
  {
    if (this != &other)
    {
      release();
      path_ = std::move(other.path_);
      handle_ = other.handle_;
      other.handle_ = -1;
    }
    return *this;
  }
}

#if defined(__APPLE__)
// (host::useCompilerStackForThreads: libSystem's pthread_create, given compilerStack for a thread
// started without attributes; dlsym's RTLD_NEXT finds the next image's definition, libSystem's)
extern "C" int pthread_create(pthread_t* thread, const pthread_attr_t* attributes, void* (*start)(void*), void* argument)
{
  using Create = int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
  static Create system = reinterpret_cast<Create>(dlsym(RTLD_NEXT, "pthread_create"));
  if (attributes || !host::compilerStackForThreads)
    return system(thread, attributes, start, argument);
  pthread_attr_t own;
  pthread_attr_init(&own);
  pthread_attr_setstacksize(&own, host::compilerStack);
  int result = system(thread, &own, start, argument);
  pthread_attr_destroy(&own);
  return result;
}
#endif
