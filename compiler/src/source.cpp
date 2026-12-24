#include "source.hpp"
#include "target.hpp"
#include "Parallel.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <set>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <unordered_map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include "host.hpp"
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>
#endif

int64_t fileClockNow() { return int64_t(std::filesystem::file_time_type::clock::now().time_since_epoch().count()); }

bool stampSettled(const FileStamp& stamp, int64_t listedAt)
{
  using Ticks = std::filesystem::file_time_type::duration;
  return stamp.time < listedAt - int64_t(std::chrono::duration_cast<Ticks>(std::chrono::seconds(3)).count());
}

// A project's or a library's own build directory: `build` beside its build.kpp, where kpp writes the
// description (build\kpp, an older kpp's settings.kpp among it), objects and executables. kovarex's
// libraries\zlib\build\kpp\settings.kpp, written by an older kpp, was compiled as a source of the
// library and failed every build ("'StringView' is not declared", 2026-11-10).
bool isBuildDirectory(const std::filesystem::path& directory)
{
  std::error_code ec;
  return directory.filename() == "build" && std::filesystem::is_regular_file(directory.parent_path() / "build.kpp", ec);
}

bool underBuildDirectory(const std::filesystem::path& root, const std::filesystem::path& relative)
{
  std::filesystem::path at = root;
  for (auto part = relative.begin(); part != relative.end() && std::next(part) != relative.end(); ++part)
  {
    at /= *part;
    if (isBuildDirectory(at))
      return true;
  }
  return false;
}

#ifndef _WIN32
namespace
{
  // As last_write_time and file_size give them.
  FileStamp stampOf(const struct stat& file)
  {
#ifdef __APPLE__
    const timespec& written = file.st_mtimespec;
#else
    const timespec& written = file.st_mtim;
#endif
    std::chrono::sys_time<std::chrono::nanoseconds> time(std::chrono::seconds(written.tv_sec) + std::chrono::nanoseconds(written.tv_nsec));
    auto stamp = std::chrono::time_point_cast<std::filesystem::file_time_type::duration>(std::chrono::file_clock::from_sys(time));
    return {int64_t(stamp.time_since_epoch().count()), uint64_t(file.st_size)};
  }

  // A directory listed: its files and its subdirectories, by name.
  struct Listed
  {
    struct Entry
    {
      std::string name;
      std::filesystem::path file;
      FileStamp stamp;
      std::unique_ptr<Listed> directory;
    };

    std::string path; // with a separator after it
    std::vector<Entry> entries;
    std::exception_ptr failed;
  };

  void listDirectory(Listed& listed, const std::vector<std::string>& extensions, bool stamps)
  {
    DIR* opened = opendir(listed.path.c_str());
    if (!opened)
    {
      if (errno == EACCES) // (left out, as the iterator's skip_permission_denied does)
        return;
      throw std::filesystem::filesystem_error("cannot list the directory", listed.path, std::error_code(errno, std::generic_category()));
    }
    struct Close
    {
      void operator()(DIR* directory) const { closedir(directory); }
    };
    std::unique_ptr<DIR, Close> directory(opened);
    const int descriptor = dirfd(opened);
    while (const dirent* e = readdir(opened))
    {
      const std::string_view entry = e->d_name;
      if (entry == "." || entry == "..")
        continue;
      struct stat file;
      unsigned char type = e->d_type;
      if (type == DT_UNKNOWN && fstatat(descriptor, e->d_name, &file, AT_SYMLINK_NOFOLLOW) == 0) // (a file system that does not say)
        type = S_ISDIR(file.st_mode) ? DT_DIR : S_ISREG(file.st_mode) ? DT_REG : S_ISLNK(file.st_mode) ? DT_LNK : DT_UNKNOWN;
      if (type == DT_DIR) // (a link to a directory is not followed)
      {
        if (entry != "build" || fstatat(descriptor, "build.kpp", &file, 0) != 0 || !S_ISREG(file.st_mode)) // (isBuildDirectory)
        {
          listed.entries.push_back({std::string(entry), {}, {}, std::make_unique<Listed>()});
          listed.entries.back().directory->path = listed.path + e->d_name + '/';
        }
        continue;
      }
      const size_t dot = entry.rfind('.'); // (path::extension: a name's first character starts none)
      const std::string_view extension = dot == std::string_view::npos || dot == 0 ? std::string_view() : entry.substr(dot);
      if ((type != DT_REG && type != DT_LNK) || std::find(extensions.begin(), extensions.end(), extension) == extensions.end())
        continue;
      if ((stamps || type == DT_LNK) && (fstatat(descriptor, e->d_name, &file, 0) != 0 || !S_ISREG(file.st_mode)))
        continue;
      listed.entries.push_back({std::string(entry), listed.path + e->d_name, stamps ? stampOf(file) : FileStamp{}, nullptr});
    }
    std::sort(listed.entries.begin(), listed.entries.end(), [](const Listed::Entry& a, const Listed::Entry& b) { return a.name < b.name; });
  }

  // collectFiles' of a directory: what a recursive_directory_iterator finds, in the order of the paths (a directory's entries by
  // name, a subdirectory's files at its place), the directories of a level listed on the machine's threads. A file is asked
  // about once, by its name in its open directory. The iterator asked about each entry two times, by its whole path, and the
  // paths were then sorted part by part: 30 ms of each edit of the game, which has 4,600 files.
  void listDirectories(const std::filesystem::path& root, const std::vector<std::string>& extensions,
                       std::vector<std::filesystem::path>& files, std::vector<FileStamp>* stamps)
  {
    Listed top;
    top.path = root.native();
    if (!top.path.empty() && !top.path.ends_with('/')) // (an empty path is no directory)
      top.path += '/';
    for (std::vector<Listed*> level{&top}; !level.empty();)
    {
      parallelFor(level.size(), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
      {
        try
        {
          listDirectory(*level[i], extensions, stamps != nullptr);
        }
        catch (...)
        {
          level[i]->failed = std::current_exception();
        }
      });
      std::vector<Listed*> below;
      for (const Listed* listed : level)
      {
        if (listed->failed)
          std::rethrow_exception(listed->failed);
        for (const Listed::Entry& e : listed->entries)
          if (e.directory)
            below.push_back(e.directory.get());
      }
      level = std::move(below);
    }
    auto take = [&](const auto& self, Listed& listed) -> void
    {
      for (Listed::Entry& e : listed.entries)
        if (e.directory)
          self(self, *e.directory);
        else
        {
          files.push_back(std::move(e.file));
          if (stamps)
            stamps->push_back(e.stamp);
        }
    };
    take(take, top);
  }
}
#endif

std::vector<std::filesystem::path> collectFiles(const std::filesystem::path& root,
                                                const std::vector<std::string>& extensions, std::vector<FileStamp>* stamps)
{
#ifndef _WIN32
  if (std::error_code none; !std::filesystem::is_regular_file(root, none))
  {
    std::vector<std::filesystem::path> files;
    listDirectories(root, extensions, files, stamps);
    return files;
  }
#endif
  std::vector<std::pair<std::filesystem::path, FileStamp>> found;
  std::error_code ec;
  if (std::filesystem::is_regular_file(root))
  {
    FileStamp stamp;
    stamp.time = std::filesystem::last_write_time(root, ec).time_since_epoch().count();
    stamp.size = std::filesystem::file_size(root, ec);
    found.push_back({root, stamp});
  }
  else
    for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied);
         it != std::filesystem::recursive_directory_iterator(); ++it)
    {
      const std::filesystem::directory_entry& entry = *it;
      if (entry.is_directory(ec) && isBuildDirectory(entry.path()))
      {
        it.disable_recursion_pending(); // (kpp's output, never sources)
        continue;
      }
      if (!entry.is_regular_file())
        continue;
      std::string extension = entry.path().extension().string();
      if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end())
        continue;
      FileStamp stamp; // (on Windows the listing's own: the entry caches them)
      if (stamps)
      {
        stamp.time = entry.last_write_time(ec).time_since_epoch().count();
        stamp.size = entry.file_size(ec);
      }
      found.push_back({entry.path(), stamp});
    }
  std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<std::filesystem::path> result;
  for (auto& [path, stamp] : found)
  {
    result.push_back(std::move(path));
    if (stamps)
      stamps->push_back(stamp);
  }
  return result;
}

#ifdef _WIN32
namespace
{
  // A directory's kept listing and its change notifications (collectFilesWatched). A thread of its
  // own reads the notifications: a pending read is cancelled when the thread that issued it ends,
  // and a compile server's builds each run on a thread of their own (each second build's watch broke).
  struct Watch
  {
    HANDLE directory = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped{};
    HANDLE armed = nullptr; // set once the first read is pending (or failed)
    std::string identity;  // the directory watched (a root renamed away and replaced is another): directoryIdentity's
    std::filesystem::path absolute; // the directory watched, absolute and normal
    std::vector<DWORD> buffer = std::vector<DWORD>(16384); // 64 KB (DWORD-aligned, as the notifications need)
    // (the thread's and collectFilesWatched's, under watchMutex)
    std::vector<std::filesystem::path> files;
    std::vector<FileStamp> stamps;
    std::set<std::wstring> written; // the names (under the directory) written since the listing was brought up to date
    bool relist = false;            // a file or directory added, removed or renamed, or notifications lost
    bool broken = false;            // the thread ended: a read failed, or the watch was cancelled
    uint64_t generation = 0;        // reads the thread has recorded
  };
  std::mutex watchMutex;
  std::condition_variable watchRecorded; // a thread recorded a read, or ended
  std::map<std::string, Watch*> watches; // by directory and extensions (a broken one is closed and erased)

  bool arm(Watch& w)
  {
    const DWORD changes = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
    return ReadDirectoryChangesW(w.directory, w.buffer.data(), DWORD(w.buffer.size() * sizeof(DWORD)), TRUE, changes, nullptr, &w.overlapped, nullptr);
  }

  // The watch's thread: a read pending at every moment, each one's notifications recorded (a written
  // file's name kept, anything else a relist; none at all, an overflow, a relist too). A read that
  // fails (the directory deleted, the watch cancelled) closes the directory at once, so that a
  // directory deleted while watched is gone, not delete-pending, and can be made again.
  void watchLoop(Watch* w)
  {
    bool ok = arm(*w);
    SetEvent(w->armed);
    for (;;)
    {
      DWORD bytes = 0;
      if (ok)
        ok = GetOverlappedResult(w->directory, &w->overlapped, &bytes, TRUE);
      std::lock_guard lock(watchMutex);
      if (ok)
      {
        if (bytes == 0)
          w->relist = true;
        else
          for (const char* at = reinterpret_cast<const char*>(w->buffer.data());;)
          {
            const auto* n = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
            if (n->Action == FILE_ACTION_MODIFIED)
              w->written.insert(std::wstring(n->FileName, n->FileNameLength / sizeof(wchar_t)));
            else
              w->relist = true;
            if (!n->NextEntryOffset)
              break;
            at += n->NextEntryOffset;
          }
        // The next read pending before the lock goes: a build that finds the read completed waits
        // for this record, and one that finds it pending has what came before it.
        ResetEvent(w->overlapped.hEvent);
        ok = arm(*w);
      }
      if (!ok)
      {
        CloseHandle(w->directory);
        w->directory = INVALID_HANDLE_VALUE;
        w->broken = true;
        watchRecorded.notify_all();
        return;
      }
      ++w->generation;
      watchRecorded.notify_all();
    }
  }

  // Under watchMutex: the watch's thread stopped (its read cancelled) and the watch freed.
  void dropWatch(std::unique_lock<std::mutex>& lock, Watch* w)
  {
    if (w->directory != INVALID_HANDLE_VALUE)
      CancelIoEx(w->directory, &w->overlapped);
    watchRecorded.wait(lock, [&] { return w->broken; });
    if (w->overlapped.hEvent)
      CloseHandle(w->overlapped.hEvent);
    if (w->armed)
      CloseHandle(w->armed);
    delete w;
  }

  // An open directory's identity: its volume and its 128-bit file id (FileIdInfo; on ReFS the 64-bit
  // file index of GetFileInformationByHandle is not unique, thread A), else the volume and file index;
  // empty when neither can be read.
  std::string directoryIdentity(HANDLE h)
  {
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id))
      return std::to_string(id.VolumeSerialNumber) + ":" + std::string(reinterpret_cast<const char*>(id.FileId.Identifier), sizeof id.FileId.Identifier);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(h, &info))
      return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(info.nFileIndexHigh) + ":" + std::to_string(info.nFileIndexLow);
    return std::string();
  }

  // The identity of the directory a path names now (empty when it cannot be opened).
  std::string identityOf(const std::filesystem::path& path)
  {
    HANDLE h = CreateFileW(path.wstring().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
      return std::string();
    std::string identity = directoryIdentity(h);
    CloseHandle(h);
    return identity;
  }

  // A file's stamp from its directory's entry, as the listing has it (collectFiles: the listing's own),
  // so that a file stamped again and the same file listed agree.
  bool listedStamp(const std::filesystem::path& path, FileStamp& stamp)
  {
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(path.wstring().c_str(), &data);
    if (h == INVALID_HANDLE_VALUE)
      return false;
    FindClose(h);
    stamp.time = int64_t((uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime);
    stamp.size = (uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return true;
  }
}

std::vector<std::filesystem::path> collectFilesWatched(const std::filesystem::path& root, const std::vector<std::string>& extensions,
                                                       std::vector<FileStamp>& stamps, std::string& note, std::string& missed)
{
  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec))
    return collectFiles(root, extensions, &stamps);
  std::filesystem::path absolute = std::filesystem::absolute(root, ec).lexically_normal();
  std::string key = absolute.string();
  std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return char(tolower(c)); });
  for (const std::string& e : extensions)
    key += "|" + e;
  auto list = [&](Watch& w)
  {
    w.stamps.clear();
    w.files = collectFiles(root, extensions, &w.stamps);
    w.written.clear();
    w.relist = false;
  };
  // KPP_WATCH_CHECK=1: what the watch gives compared with a listing, each difference a miss.
  auto give = [&](const Watch& w)
  {
    if (getenv("KPP_WATCH_CHECK"))
    {
      std::vector<FileStamp> fresh;
      std::vector<std::filesystem::path> files = collectFiles(root, extensions, &fresh);
      for (size_t i = 0, j = 0; i < files.size() || j < w.files.size();)
      {
        if (j == w.files.size() || (i < files.size() && files[i] < w.files[j]))
          missed += files[i++].string() + " (not in the watched listing); ";
        else if (i == files.size() || w.files[j] < files[i])
          missed += w.files[j++].string() + " (gone, still in the watched listing); ";
        else
        {
          if (!(fresh[i] == w.stamps[j]))
            missed += files[i].string() + " (written, its stamp not the listing's); ";
          ++i, ++j;
        }
      }
      if (!missed.empty())
      {
        stamps.insert(stamps.end(), fresh.begin(), fresh.end());
        return files;
      }
    }
    stamps.insert(stamps.end(), w.stamps.begin(), w.stamps.end());
    return w.files;
  };
  std::unique_lock lock(watchMutex);
  auto found = watches.find(key);
  // The directory its watch has, still under that name: one renamed away and replaced sends no
  // notification. Else (or a watch that broke) the watch goes and a new one is made.
  if (found != watches.end())
  {
    Watch* old = found->second;
    bool same = !old->broken && identityOf(absolute) == old->identity;
    if (!same)
    {
      note += "watch: " + root.string() + (old->broken ? "'s watch ended" : " is another directory now") + ", watched anew; ";
      watches.erase(found);
      dropWatch(lock, old);
      found = watches.end();
    }
  }
  if (found == watches.end())
  {
    // Watched before it is listed: what changes while it is listed is seen at the next build.
    Watch* w = new Watch;
    w->directory = CreateFileW(absolute.wstring().c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    w->overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    w->armed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    w->absolute = absolute;
    if (w->directory != INVALID_HANDLE_VALUE)
      w->identity = directoryIdentity(w->directory);
    bool started = w->directory != INVALID_HANDLE_VALUE && w->overlapped.hEvent && w->armed && !w->identity.empty();
    if (started)
    {
      std::thread(watchLoop, w).detach();
      lock.unlock(); // (the thread records under the lock)
      WaitForSingleObject(w->armed, INFINITE);
      lock.lock();
      started = !w->broken;
    }
    else
    {
      if (w->directory != INVALID_HANDLE_VALUE)
        CloseHandle(w->directory), w->directory = INVALID_HANDLE_VALUE;
      w->broken = true; // (no thread)
    }
    if (!started)
    {
      dropWatch(lock, w);
      note += "watch: " + root.string() + " cannot be watched, listed; ";
      return collectFiles(root, extensions, &stamps);
    }
    list(*w);
    watches[key] = w;
    note += "watch: " + root.string() + " listed and watched; ";
    return give(*w);
  }
  Watch& w = *found->second;
  // A read that completed (a write just before this build) is recorded before the listing is
  // brought up to date: its thread is waited for (thread A's review, 2026-11-05).
  while (!w.broken && HasOverlappedIoCompleted(&w.overlapped))
  {
    uint64_t seen = w.generation;
    watchRecorded.wait(lock, [&] { return w.generation != seen || w.broken; });
  }
  if (w.broken)
  {
    watches.erase(found);
    dropWatch(lock, &w);
    note += "watch: " + root.string() + "'s watch ended, listed; ";
    return collectFiles(root, extensions, &stamps);
  }
  if (getenv("KPP_WATCH_LOST"))
    w.relist = true;
  if (!w.relist)
  {
    // Each file written stamped again, from its directory's entry as the listing does; one of the
    // extensions that is not in the listing (it was not there when listed) lists again.
    size_t restamped = 0;
    for (const std::wstring& name : w.written)
    {
      std::filesystem::path path = root / name;
      std::string extension = path.extension().string();
      if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end())
        continue; // (a directory, or a file of no interest)
      if (underBuildDirectory(root, std::filesystem::path(name)))
        continue; // (what a build wrote: never in the listing, so no reason to list again)
      auto at = std::lower_bound(w.files.begin(), w.files.end(), path);
      if (at == w.files.end() || *at != path || !listedStamp(path, w.stamps[size_t(at - w.files.begin())]))
      {
        w.relist = true;
        break;
      }
      ++restamped;
    }
    if (!w.relist)
    {
      w.written.clear();
      if (restamped)
        note += "watch: " + root.string() + ": " + std::to_string(restamped) + " file(s) stamped again; ";
      return give(w);
    }
  }
  list(w);
  note += "watch: " + root.string() + " listed again (a file or directory added, removed or renamed, or notifications lost); ";
  return give(w);
}

void noteFileWritten(const std::filesystem::path& path)
{
  std::error_code ec;
  std::filesystem::path absolute = std::filesystem::absolute(path, ec).lexically_normal();
  std::lock_guard lock(watchMutex);
  for (auto& [key, w] : watches)
  {
    std::filesystem::path relative = absolute.lexically_relative(w->absolute);
    if (relative.empty() || *relative.begin() == "..")
      continue;
    w->written.insert(relative.make_preferred().wstring()); // (a name under another case than the listing's lists again)
  }
}
#else
// No watch on POSIX yet (inotify, kqueue): a compile server's listing there is collectFiles', with its stamps,
// appended to those of the roots listed before it as Windows' watched listing appends them (give), so that stamps[i]
// stays paths[i]'s. Until 2026-12-06 it cleared them first: a build's stamps were its last root's alone, the
// program's, beside paths that begin with the standard library's, and a compile server on Linux, macOS or FreeBSD
// took a file's text from the kept build by the stamp of the file as many places after it as the standard library
// has files: an edit to a program of more files than that was missed, its build replayed as unchanged ("no input
// changed"), silently (kovarex/OpenTTD's 1,172 files: an edit to town_cmd.kpp built nothing, 0.03 s).
std::vector<std::filesystem::path> collectFilesWatched(const std::filesystem::path& root, const std::vector<std::string>& extensions,
                                                       std::vector<FileStamp>& stamps, std::string& note, std::string& missed)
{
  return collectFiles(root, extensions, &stamps);
}

void noteFileWritten(const std::filesystem::path&) {}
#endif
namespace
{
  std::mutex overlayMutex;
  std::unordered_map<std::string, std::string> overlays;
  std::atomic<bool> anyOverlay{false};
}

std::string overlayKey(const std::filesystem::path& path)
{
  std::error_code ec;
  return host::pathKey(std::filesystem::absolute(path, ec).lexically_normal());
}

void setFileOverlay(const std::filesystem::path& path, const std::string* text)
{
  std::lock_guard lock(overlayMutex);
  if (text)
    overlays[overlayKey(path)] = *text;
  else
    overlays.erase(overlayKey(path));
  anyOverlay = !overlays.empty();
}

bool hasFileOverlay(const std::filesystem::path& path)
{
  if (!anyOverlay)
    return false;
  std::string key = overlayKey(path);
  std::lock_guard lock(overlayMutex);
  return overlays.count(key) != 0;
}

bool readFile(const std::filesystem::path& path, std::string& out)
{
  if (anyOverlay)
  {
    std::string key = overlayKey(path);
    std::lock_guard lock(overlayMutex);
    if (auto found = overlays.find(key); found != overlays.end())
    {
      out = found->second;
      return true;
    }
  }
  FILE* file = host::openFile(path, "rb");
  if (!file)
    return false;
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  out.resize(size_t(size));
  size_t read = fread(out.data(), 1, size_t(size), file);
  fclose(file);
  out.resize(read);
  out.reserve(read + 1); // std::string guarantees the trailing '\0' sentinel.
  return true;
}

bool msvcDiagnostics = false, diagnosticColumns = false;

namespace
{
  bool markedLocations = false;

  // The mark at text[at] ('\1'): its path, line and column (0: none), the form it has ('\4': sourceLine's `line N`, '\5':
  // sourceNameLine's `name.kpp:N`, 0: sourceLocation's) and its end
  // (past '\3'); false when it is not a whole mark.
  bool readMark(std::string_view text, size_t at, std::string_view& path, std::string_view& line, std::string_view& column,
                char& form, size_t& end)
  {
    size_t close = text.find('\3', at + 1);
    if (close == std::string_view::npos)
      return false;
    std::string_view body = text.substr(at + 1, close - at - 1);
    form = !body.empty() && (body.back() == '\4' || body.back() == '\5') ? body.back() : '\0';
    if (form)
      body.remove_suffix(1);
    size_t columnAt = body.find('\2');
    if (form && columnAt != std::string_view::npos)
      return false;
    std::string_view place = body.substr(0, columnAt);
    column = columnAt == std::string_view::npos ? std::string_view() : body.substr(columnAt + 1);
    size_t colon = place.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 == place.size() || place.find('\1') != std::string_view::npos)
      return false;
    path = place.substr(0, colon);
    line = place.substr(colon + 1);
    auto digits = [](std::string_view s) { return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); };
    if (!digits(line) || !digits(column) || (columnAt != std::string_view::npos && column.empty()))
      return false;
    end = close + 1;
    return true;
  }

  template <class Write>
  std::string rewriteMarks(std::string_view text, const Write& write)
  {
    std::string out;
    out.reserve(text.size());
    size_t from = 0;
    for (size_t at = text.find('\1'); at != std::string_view::npos; at = text.find('\1', at + 1))
    {
      std::string_view path, line, column;
      char form = '\0';
      size_t end = 0;
      if (!readMark(text, at, path, line, column, form, end))
        continue;
      out.append(text.substr(from, at - from));
      if (form == '\4')
        out.append("line ").append(line);
      else if (form == '\5')
        out.append(path.substr(path.find_last_of("/\\") + 1)).append(":").append(line);
      else
        write(out, path, line, column);
      from = end;
      at = end - 1;
    }
    out.append(text.substr(from));
    return out;
  }
}

void markDiagnosticLocations() { markedLocations = true; }

std::string renderDiagnostics(std::string_view text, bool msvc)
{
  if (text.find('\1') == std::string_view::npos)
    return std::string(text);
  return rewriteMarks(text, [&](std::string& out, std::string_view path, std::string_view line, std::string_view column)
  {
    out.append(path);
    out += msvc ? '(' : ':';
    out.append(line);
    if (!column.empty())
    {
      out += msvc ? ',' : ':';
      out.append(column);
    }
    if (msvc)
      out += ')';
  });
}

std::string plainDiagnostic(std::string_view text) { return renderDiagnostics(text, false); }

void sortDiagnostics(std::vector<std::string>& diagnostics)
{
  std::vector<std::pair<std::string, std::string>> keyed; // (plain, as written)
  keyed.reserve(diagnostics.size());
  for (std::string& d : diagnostics)
    keyed.emplace_back(plainDiagnostic(d), std::move(d));
  std::sort(keyed.begin(), keyed.end());
  for (size_t i = 0; i < keyed.size(); ++i)
    diagnostics[i] = std::move(keyed[i].second);
}

std::string sourceLocation(const std::string& path, size_t line, size_t column)
{
  if (markedLocations)
    return '\1' + path + ':' + std::to_string(line) + (diagnosticColumns && column ? '\2' + std::to_string(column) : std::string()) + '\3';
  if (diagnosticColumns && column)
    return msvcDiagnostics ? path + "(" + std::to_string(line) + "," + std::to_string(column) + ")"
                           : path + ":" + std::to_string(line) + ":" + std::to_string(column);
  return msvcDiagnostics ? path + "(" + std::to_string(line) + ")" : path + ":" + std::to_string(line);
}

std::string sourceLine(const std::string& path, size_t line)
{
  if (markedLocations)
    return '\1' + path + ':' + std::to_string(line) + '\4' + '\3';
  return "line " + std::to_string(line);
}

std::string sourceNameLine(const std::string& path, size_t line)
{
  if (markedLocations)
    return '\1' + path + ':' + std::to_string(line) + '\5' + '\3';
  return path.substr(path.find_last_of("/\\") + 1) + ':' + std::to_string(line);
}

namespace
{
  std::vector<std::pair<std::string, std::string>> filePrefixMap; // FROM absolute, '/' between its names, none at its end; TO

  std::string comparablePath(const std::string& path)
  {
    std::error_code ec;
    std::string p = std::filesystem::absolute(path, ec).lexically_normal().generic_string();
    while (p.size() > 1 && p.back() == '/')
      p.pop_back();
    return p;
  }
}

void setFilePrefixMap(const std::vector<std::pair<std::string, std::string>>& map)
{
  filePrefixMap.clear();
  for (const auto& [from, to] : map)
    filePrefixMap.push_back({comparablePath(from), to});
  std::stable_sort(filePrefixMap.begin(), filePrefixMap.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
}

std::string programPath(const std::string& path)
{
  if (filePrefixMap.empty())
    return path;
  std::string full = comparablePath(path);
  for (const auto& [from, to] : filePrefixMap)
    if (full.size() > from.size() && full[from.size()] == '/' &&
        std::equal(from.begin(), from.end(), full.begin(), [](char a, char b) { return host::pathsIgnoreCase ? std::tolower((unsigned char)a) == std::tolower((unsigned char)b) : a == b; }))
    {
      std::string rest = full.substr(from.size() + 1);
      return to.empty() ? rest : to + "/" + rest;
    }
  return path;
}

static std::filesystem::path givenCompilerPath; // (setCompilerPath's)

std::filesystem::path compilerPath()
{
  return givenCompilerPath.empty() ? host::executablePath() : givenCompilerPath;
}

void setCompilerPath(const std::filesystem::path& path) { givenCompilerPath = path; }

std::filesystem::path compilerPathForIde()
{
  std::filesystem::path self = compilerPath(), onPath = host::findOnPath("kpp");
  std::error_code ec;
  if (onPath.empty() || onPath == self || !std::filesystem::equivalent(onPath, self, ec))
    return self;
  std::filesystem::path absolute = std::filesystem::absolute(onPath, ec);
  return ec ? self : absolute;
}

std::filesystem::path defaultStdlib(const std::filesystem::path& compiler)
{
  std::filesystem::path directory = compiler.parent_path();
  std::error_code ec;
  if (std::filesystem::is_directory(directory / "stdlib", ec))
    return directory / "stdlib";
  return (directory / ".." / ".." / "stdlib").lexically_normal();
}

std::filesystem::path defaultLibraries(const std::filesystem::path& compiler)
{
  return defaultStdlib(compiler).parent_path() / "libraries";
}

std::filesystem::path defaultSysroot(const std::filesystem::path& compiler, const char* name, std::string* what)
{
  std::filesystem::path root = compiler.parent_path() / "sysroots" / name;
  std::error_code ec;
  if (!std::filesystem::is_directory(root / "usr" / "include", ec))
  {
    // The host's own platform (a Linux kpp building for Linux) with no sysroot beside kpp: the
    // host's own system is the sysroot, as a native clang takes it (thread E, 2026-11-06).
    Target host = hostTarget();
    if (!host.windows() && std::string(platformOf(host).name) + "-" + host.archName() == name && std::filesystem::is_directory("/usr/include", ec))
    {
      if (what)
        *what = "the host's own system";
      return "/";
    }
    return {};
  }
  if (what)
  {
    std::string text;
    if (readFile(root / "kpp-sysroot.txt", text))
      *what = text.substr(0, text.find_first_of("\r\n"));
  }
  return root;
}

// (xcrunSdk: xcrun's name of the SDK wanted, Target::appleSdk: macosx, iphoneos or iphonesimulator)
std::string macSdk(const std::string& given, bool* asked, const char* xcrunSdk)
{
  if (asked)
    *asked = false;
  if (!given.empty())
    return given;
  if (const char* root = getenv("SDKROOT"); root && *root)
    return root;
  if (!hostTarget().mac())
    return {};
  if (asked)
    *asked = true;
  std::string sdk;
  if (FILE* pipe = host::openPipe(std::string("xcrun --sdk ") + xcrunSdk + " --show-sdk-path 2>/dev/null", "r"))
  {
    char line[4096] = {};
    if (fgets(line, sizeof line, pipe))
      sdk.assign(line, strcspn(line, "\r\n"));
    host::closePipe(pipe);
  }
  return sdk;
}

// (system: what the SDK's libraries must be for, as a text stub names it: macos, ios or ios-simulator)
std::string macSdkProblem(const std::string& sdk, const char* arch, const char* system)
{
  bool macos = std::string(system) == "macos";
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path root(sdk);
  if (!fs::is_directory(root, ec))
    return "there is no directory " + sdk;
  std::string settings;
  if (!readFile(root / "SDKSettings.json", settings))
    return sdk + " has no SDKSettings.json: it is no " + (macos ? "macOS" : "iOS") + " SDK";
  // ({"CanonicalName":"macosx11.0", ..., "Version":"11.0", ...})
  size_t at = settings.find("\"Version\"");
  if (at != std::string::npos)
    at = settings.find_first_not_of(" \t\r\n", at + 9);
  if (at != std::string::npos && settings[at] == ':')
    at = settings.find_first_not_of(" \t\r\n", at + 1);
  if (at == std::string::npos || settings[at] != '"' || at + 1 >= settings.size() || !isdigit((unsigned char)settings[at + 1]))
    return "its SDKSettings.json names no version";
  std::string version = settings.substr(at + 1, settings.find('"', at + 1) - at - 1);
  if (macos && atoi(version.c_str()) < 11)
    return "it is version " + version + ", older than 11.0";
  if (!fs::is_regular_file(root / "usr" / "include" / "stdio.h", ec))
    return "it has no usr/include/stdio.h";
  std::string tbd;
  if (!readFile(root / "usr" / "lib" / "libSystem.tbd", tbd))
    return "it has no usr/lib/libSystem.tbd";
  // The architectures it links for: a text stub's `targets: [ x86_64-macos, arm64-macos, arm64e-macos ]`
  // (version 4; a long list goes on over lines), or `archs: [ x86_64, arm64e ]` (version 3).
  // (an iOS SDK's stubs are version 4's: `targets: [ arm64-ios, arm64e-ios ]`, the simulator's `arm64-ios-simulator`)
  std::string want = macos ? std::string(arch) : std::string(), wantTarget = std::string(arch) + "-" + system;
  for (const char* key : {"targets:", "archs:"})
    for (size_t at = tbd.find(key); at != std::string::npos; at = tbd.find(key, at + 1))
    {
      size_t open = tbd.find_first_not_of(" \t", at + strlen(key)), close = tbd.find(']', at);
      if (open == std::string::npos || tbd[open] != '[' || close == std::string::npos)
        continue;
      std::string word;
      for (size_t i = open + 1; i <= close; ++i)
      {
        char c = tbd[i];
        if (c == ',' || c == ']' || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\'' || c == '"')
        {
          if (word == want || word == wantTarget)
            return "";
          word.clear();
        }
        else
          word += c;
      }
    }
  return "its usr/lib/libSystem.tbd lists no " + (macos ? want : wantTarget) + (macos ? " (it is for other processors)" : " (it is another system's SDK)");
}

namespace
{
  std::string chosenClang; // --toolchain's (selectToolchain), for this build
  std::string chosenPlatformClang; // --toolchain xcode: Xcode's clang (platformClangPath)
  bool chosenBundled = false;
  std::string skippedToolchains; // why a list's toolchains before the one taken are not here (toolchainSkipped)

  std::filesystem::path bundledClang(const std::filesystem::path& compiler) { return compiler.parent_path() / "bin" / (std::string("clang") + host::executableSuffix()); }

  std::string visualStudioClang();
  std::string visualStudioMissing();

  // A POSIX host's own clang, on PATH (Linux's, FreeBSD's, macOS's), when kpp has none of its own and
  // KPP_CLANG names none; empty on Windows, whose clang is the bundled one or Visual Studio's.
  std::string systemClang() { return host::platformName() == std::string("windows") ? std::string() : host::findOnPath("clang").string(); }

  // Xcode's clang, as xcrun finds it (the selected Xcode's, or the command line tools'): empty when there
  // is none, or off a Mac. Asked once.
  std::string xcodeClang()
  {
    static std::mutex mutex;
    static bool asked = false;
    static std::string found;
    std::lock_guard lock(mutex);
    if (asked)
      return found;
    asked = true;
    if (host::platformName() != std::string("macos"))
      return found;
    if (FILE* pipe = host::openPipe("xcrun --find clang 2>/dev/null", "r"))
    {
      char line[4096] = {};
      if (fgets(line, sizeof line, pipe))
      {
        std::string path = line;
        while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' '))
          path.pop_back();
        std::error_code ec;
        if (!path.empty() && std::filesystem::exists(path, ec))
          found = path;
      }
      host::closePipe(pipe);
    }
    return found;
  }

  // The oldest clang kpp's IR compiles with: it names LLVM 19's intrinsics (llvm.eh.typeid.for.p0,
  // which clang 18 takes for a function and leaves undefined at the link), as the bundled toolchain's
  // clang 19.1.5 has them.
  constexpr int oldestClang = 19;

  // The major version a clang says it is (`clang --version`: "clang version 19.1.5", a distribution's
  // "Ubuntu clang version 18.1.3 (1ubuntu1)"), 0 when it says none. Asked once per clang: kept in the
  // temp directory by its path, size and time of writing (asked again only when it changed), and for
  // the process.
  int clangMajorVersion(const std::string& clang)
  {
    static std::mutex mutex;
    static std::unordered_map<std::string, int> known;
    std::error_code ec;
    uintmax_t size = std::filesystem::file_size(clang, ec);
    if (ec)
      return 0;
    auto time = std::filesystem::last_write_time(clang, ec);
    if (ec)
      return 0;
    std::string key = clang + "\n" + std::to_string(size) + "\n" + std::to_string(int64_t(time.time_since_epoch().count()));
    {
      std::lock_guard lock(mutex);
      if (auto it = known.find(key); it != known.end())
        return it->second;
    }
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : key)
      hash = (hash ^ c) * 1099511628211ull;
    char hex[32];
    snprintf(hex, sizeof hex, "%016llx", (unsigned long long)hash);
    // (no temporary folder, TMP naming one that does not exist: no cache, never one under the current folder)
    std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
    std::filesystem::path cached = ec || temp.empty() ? std::filesystem::path() : temp / "kpp-clang-versions" / (std::string(hex) + ".txt");
    int major = 0;
    std::string text;
    if (!cached.empty() && readFile(cached, text) && !text.empty())
      major = atoi(text.c_str());
    else if (FILE* pipe = host::openPipe("\"" + clang + "\" --version 2>&1", "r"))
    {
      char line[1024];
      while (fgets(line, sizeof line, pipe))
        if (const char* at = strstr(line, "clang version "); at && !major)
          major = atoi(at + strlen("clang version "));
      host::closePipe(pipe);
      if (major && !cached.empty())
      {
        std::filesystem::create_directories(cached.parent_path(), ec);
        if (FILE* f = fopen(cached.string().c_str(), "wb"))
        {
          fprintf(f, "%d\n", major);
          fclose(f);
        }
      }
    }
    std::lock_guard lock(mutex);
    known[key] = major;
    return major;
  }
}

std::string selectToolchain(const std::filesystem::path& compiler, const std::string& toolchain)
{
  chosenClang.clear();
  chosenPlatformClang.clear();
  chosenBundled = false;
  skippedToolchains.clear();
  std::error_code ec;
  // A list (`msvc,bundled`): the first one of it this machine has, as if it alone were named. A
  // build description that prefers Visual Studio's still builds where only the bundled one is.
  if (toolchain.find(',') != std::string::npos)
  {
    std::vector<std::string> names;
    for (size_t at = 0; at <= toolchain.size();)
    {
      size_t end = std::min(toolchain.find(',', at), toolchain.size());
      names.push_back(toolchain.substr(at, end - at));
      at = end + 1;
    }
    for (const std::string& one : names)
      if (one != "bundled" && one != "msvc" && one != "xcode")
        return "--toolchain takes bundled, msvc, xcode or a list of them in the order preferred (msvc,bundled), not '" + toolchain + "'";
    std::string missing;
    for (const std::string& one : names)
    {
      std::string error = selectToolchain(compiler, one);
      if (error.empty())
      {
        skippedToolchains = missing; // (what kpp says of a build that did not take the first one)
        return "";
      }
      missing += (missing.empty() ? "" : "; ") + error;
    }
    return "--toolchain " + toolchain + ": none of them is here (" + missing + ")";
  }
  // xcode: Xcode's clang for what is not kpp's own code (platformClangPath); kpp's own modules go through
  // the clang they would without it (KPP_CLANG, the installation's, the system's), found below.
  std::string xcode;
  if (toolchain == "xcode")
  {
    if (host::platformName() != std::string("macos"))
      return "--toolchain xcode is a Mac's (Xcode's clang and Apple's linker for the parts of a macOS build that are not kpp code): this is " +
             std::string(host::platformName());
    xcode = xcodeClang();
    if (xcode.empty())
      return "--toolchain xcode: xcrun finds no clang (install Xcode, or its command line tools: xcode-select --install)";
  }
  if (toolchain == "bundled")
  {
    std::filesystem::path clang = bundledClang(compiler);
    if (!std::filesystem::exists(clang, ec))
      return "--toolchain bundled: this installation has no " + clang.string();
    chosenClang = clang.string();
    chosenBundled = true;
  }
  else if (toolchain == "msvc")
  {
    chosenClang = visualStudioClang();
    if (chosenClang.empty())
      return "--toolchain msvc " + visualStudioMissing();
  }
  else if (!toolchain.empty() && xcode.empty())
    return "--toolchain takes bundled, msvc, xcode or a list of them in the order preferred (msvc,bundled), not '" + toolchain + "'";
  else if (getenv("KPP_CLANG"))
    ;
  else if (std::filesystem::exists(bundledClang(compiler), ec))
  {
    chosenClang = bundledClang(compiler).string();
    chosenBundled = true;
  }
  else if (std::string system = systemClang(); !system.empty())
    chosenClang = system;
  else if (visualStudioClang().empty())
    return "this kpp has no toolchain of its own (" + bundledClang(compiler).parent_path().string() + "), and building with Visual Studio's " +
           visualStudioMissing();
  // A clang older than kpp's IR needs (a distribution's clang 18, an older Visual Studio's): said
  // before anything compiles, never an undefined llvm.eh.typeid.for.p0 at the link (thread E's Linux
  // host, 2026-11-06). The bundled one is kpp's own.
  if (!chosenBundled)
    if (std::string clang = clangPath(); !clang.empty())
      if (int major = clangMajorVersion(clang); major && major < oldestClang)
        return clang + " is clang " + std::to_string(major) + ", and kpp's IR needs clang " + std::to_string(oldestClang) +
               " or later (LLVM " + std::to_string(oldestClang) + "'s intrinsics): name one with KPP_CLANG";
  chosenPlatformClang = xcode; // (last: an error above leaves no toolchain half chosen)
  return "";
}

bool xcodeToolchain() { return !chosenPlatformClang.empty(); }

std::string platformClangPath() { return chosenPlatformClang.empty() ? clangPath() : chosenPlatformClang; }

bool bundledToolchain()
{
  if (!chosenClang.empty())
    return chosenBundled;
  std::error_code ec;
  return !getenv("KPP_CLANG") && std::filesystem::exists(bundledClang(compilerPath()), ec);
}

std::string toolchainName()
{
  if (xcodeToolchain())
    return "xcode";
  if (bundledToolchain())
    return "bundled";
  return chosenClang.empty() && getenv("KPP_CLANG") ? "KPP_CLANG" : "msvc";
}

std::string toolchainSkipped() { return skippedToolchains; }

std::string visualStudioToolchain(std::string& missing)
{
  std::string clang = visualStudioClang();
  missing = clang.empty() ? visualStudioMissing() : "";
  return clang;
}

std::string headerCaseOverlay(const std::string& clang, const std::string& triple)
{
  if (host::pathsIgnoreCase || clang.empty() || (triple.find("windows") == std::string::npos && triple.find("mingw") == std::string::npos))
    return "";
  static std::mutex mutex;
  static std::map<std::string, std::string> made; // (clang and triple) -> the flag
  std::lock_guard lock(mutex);
  std::string key = clang + "\n" + triple;
  if (auto it = made.find(key); it != made.end())
    return it->second;
  std::error_code ec;
  // The key: the toolchain (its path and when it was written) and the target.
  uint64_t hash = 1469598103934665603ull;
  std::string stamp = key + "\n" + std::to_string(int64_t(std::filesystem::last_write_time(clang, ec).time_since_epoch().count()));
  for (unsigned char c : "kpp header case 1\n" + stamp)
    hash = (hash ^ c) * 1099511628211ull;
  std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "kpp-imports";
  std::filesystem::create_directories(dir, ec);
  char hex[32];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)hash);
  std::filesystem::path overlay = dir / ("case-" + std::string(hex) + ".yaml");
  std::string flag = " -ivfsoverlay \"" + overlay.string() + "\"";
  if (!std::filesystem::exists(overlay, ec))
  {
    // clang's own list of the system include directories for the target (-E -v)
    std::vector<std::string> includes;
    if (FILE* pipe = host::openPipe("\"" + clang + "\" --target=" + triple + " -x c -E -v " + host::nullDevice() + " -o " + host::nullDevice() + " 2>&1", "r"))
    {
      bool list = false;
      char line[4096];
      while (fgets(line, sizeof line, pipe))
      {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
          s.pop_back();
        if (s.rfind("#include <...>", 0) == 0)
          list = true;
        else if (s.rfind("End of search list", 0) == 0)
          list = false;
        else if (list && !s.empty())
          includes.push_back(s.substr(s.find_first_not_of(' ')));
      }
      host::closePipe(pipe);
    }
    // Every file under each directory, by name: an overlay matches its own names without case
    // ('case-sensitive': 'false'), while a directory it only remaps is looked up as it is.
    auto quoted = [](const std::string& text)
    {
      std::string out = "\"";
      for (char c : text)
        out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
      return out + "\"";
    };
    std::function<void(const std::filesystem::path&, std::string&)> contents = [&](const std::filesystem::path& from, std::string& out)
    {
      std::vector<std::filesystem::directory_entry> entries;
      for (const std::filesystem::directory_entry& e : std::filesystem::directory_iterator(from, ec))
        entries.push_back(e);
      std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.path().filename() < b.path().filename(); });
      bool first = true;
      for (const std::filesystem::directory_entry& e : entries)
      {
        out += first ? "" : ",";
        first = false;
        std::string name = quoted(e.path().filename().string());
        if (e.is_directory(ec))
        {
          out += "{\"type\":\"directory\",\"name\":" + name + ",\"contents\":[";
          contents(e.path(), out);
          out += "]}";
        }
        else
          out += "{\"type\":\"file\",\"name\":" + name + ",\"external-contents\":" + quoted(e.path().string()) + "}";
      }
    };
    std::string text = "{\"version\":0,\"case-sensitive\":\"false\",\"roots\":[";
    bool first = true;
    for (const std::string& include : includes)
      if (std::filesystem::is_directory(include, ec))
      {
        text += first ? "" : ",";
        first = false;
        text += "{\"type\":\"directory\",\"name\":" + quoted(include) + ",\"contents\":[";
        contents(include, text);
        text += "]}";
      }
    text += "]}\n";
    if (first)
      flag = ""; // (clang listed no directory: nothing to overlay)
    else
    {
      // (several compilers may make it at once: each writes its own file and renames it into place)
      std::filesystem::path own = dir / ("case-" + std::string(hex) + "." + std::to_string(host::processId()) + ".yaml");
      if (FILE* f = host::openFile(own, "wb"))
      {
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        std::filesystem::rename(own, overlay, ec);
        if (ec)
          std::filesystem::remove(own, ec);
      }
      if (!std::filesystem::exists(overlay, ec))
        flag = "";
    }
  }
  made[key] = flag;
  return flag;
}

// A Windows library named with case on a host whose file names have case (a Linux host's windows-gnu link):
// MinGW-w64's import libraries are lower case (libcrypt32.a), and a library Visual Studio built names
// its default libraries as Windows writes them (Logitech's LogitechLEDLib.lib: Crypt32, Wintrust,
// Imagehlp, Version; lld looks for libCrypt32.a). A directory of links, made once per toolchain beside
// headerCaseOverlay's, gives each of the toolchain's import libraries its first-letter-capital and
// upper-case names too; " -L DIR" for the link, "" on a host without case or for another target.
std::string libraryCaseDirectory(const std::string& clang, const std::string& triple)
{
  if (host::pathsIgnoreCase || clang.empty() || (triple.find("windows") == std::string::npos && triple.find("mingw") == std::string::npos))
    return "";
  static std::mutex mutex;
  static std::map<std::string, std::string> made;
  std::lock_guard lock(mutex);
  std::string key = clang + "\n" + triple;
  if (auto it = made.find(key); it != made.end())
    return it->second;
  std::error_code ec;
  uint64_t hash = 1469598103934665603ull;
  std::string stamp = key + "\n" + std::to_string(int64_t(std::filesystem::last_write_time(clang, ec).time_since_epoch().count()));
  for (unsigned char c : "kpp library case 1\n" + stamp)
    hash = (hash ^ c) * 1099511628211ull;
  char hex[32];
  snprintf(hex, sizeof hex, "%016llx", (unsigned long long)hash);
  std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "kpp-imports" / ("libcase-" + std::string(hex));
  std::string flag = " -L \"" + dir.string() + "\"";
  if (!std::filesystem::exists(dir / "done", ec))
  {
    // clang's own library directories for the target (-print-search-dirs: "libraries: =A:B")
    std::vector<std::string> libraries;
    if (FILE* pipe = host::openPipe("\"" + clang + "\" --target=" + triple + " -print-search-dirs 2>&1", "r"))
    {
      char line[16384];
      while (fgets(line, sizeof line, pipe))
      {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
          s.pop_back();
        if (s.rfind("libraries: =", 0) != 0)
          continue;
        for (size_t at = 12; at <= s.size();)
        {
          size_t end = std::min(s.find(':', at), s.size());
          if (end > at)
            libraries.push_back(s.substr(at, end - at));
          at = end + 1;
        }
      }
      host::closePipe(pipe);
    }
    // (several links may make it at once: each in its own directory, renamed into place)
    std::filesystem::path own = dir.string() + "." + std::to_string(host::processId());
    std::filesystem::remove_all(own, ec);
    std::filesystem::create_directories(own, ec);
    for (const std::string& library : libraries)
      for (const std::filesystem::directory_entry& e : std::filesystem::directory_iterator(library, ec))
      {
        std::string name = e.path().filename().string();
        if (name.size() <= 5 || name.rfind("lib", 0) != 0 || name.substr(name.size() - 2) != ".a")
          continue;
        std::string stem = name.substr(3, name.size() - 5), capital = stem, upper = stem;
        capital[0] = char(toupper((unsigned char)capital[0]));
        for (char& c : upper)
          c = char(toupper((unsigned char)c));
        for (const std::string& variant : {capital, upper})
          if (variant != stem && !std::filesystem::exists(own / ("lib" + variant + ".a"), ec))
            std::filesystem::create_symlink(e.path(), own / ("lib" + variant + ".a"), ec);
      }
    if (FILE* f = host::openFile(own / "done", "wb"))
      fclose(f);
    std::filesystem::rename(own, dir, ec);
    if (ec)
      std::filesystem::remove_all(own, ec);
    if (!std::filesystem::exists(dir / "done", ec))
      flag = "";
  }
  made[key] = flag;
  return flag;
}

std::string clangPath()
{
  if (!chosenClang.empty())
    return chosenClang;
  if (const char* clangEnv = getenv("KPP_CLANG"))
    return clangEnv;
  std::error_code ec;
  if (std::filesystem::path bundled = bundledClang(compilerPath()); std::filesystem::exists(bundled, ec))
    return bundled.string();
  if (std::string system = systemClang(); !system.empty())
    return system;
  return visualStudioClang();
}

#ifdef _WIN32
namespace
{
// vswhere's lines for these arguments: the Visual Studio installer's own (KPP_VSWHERE names another,
// tests\toolchain.ps1's ones that find no Clang component or nothing).
std::vector<std::string> vswhereLines(const std::string& arguments)
{
  const char* own = getenv("KPP_VSWHERE");
  std::string program = own ? own : "%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe";
  std::vector<std::string> lines;
  FILE* pipe = _popen(("\"\"" + program + "\" " + arguments + " 2>nul\"").c_str(), "r");
  if (!pipe)
    return lines;
  char line[1024] = {};
  while (fgets(line, sizeof(line), pipe))
  {
    std::string out = line;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
      out.pop_back();
    if (!out.empty())
      lines.push_back(out);
  }
  _pclose(pipe);
  return lines;
}

std::string vswhere(const std::string& arguments)
{
  std::vector<std::string> lines = vswhereLines(arguments);
  return lines.empty() ? std::string() : lines[0];
}

// The clang of the newest Visual Studio with its Clang component, any edition, a prerelease one
// (Preview, Insiders) only when no other has it; empty when there is none (never another one guessed
// in its place). Asked once per vswhere.
namespace
{
  // What the installed Visual Studios are as vswhere reads them: each instance's state.json under
  // %ProgramData%\Microsoft\VisualStudio\Packages\_Instances, by its size and time of writing (an
  // install, a modification adding the Clang component, an update or a removal changes it). Empty
  // when the directory cannot be read.
  std::string visualStudioInstancesStamp()
  {
    const char* data = getenv("ProgramData");
    if (!data)
      return "";
    std::error_code ec;
    std::filesystem::path instances = std::filesystem::path(data) / "Microsoft" / "VisualStudio" / "Packages" / "_Instances";
    std::vector<std::string> parts;
    for (std::filesystem::directory_iterator i(instances, ec), end; !ec && i != end; i.increment(ec))
    {
      std::filesystem::path state = i->path() / "state.json";
      std::error_code e2;
      auto size = std::filesystem::file_size(state, e2);
      auto time = std::filesystem::last_write_time(state, e2);
      if (e2)
        return "";
      parts.push_back(i->path().filename().string() + " " + std::to_string(size) + " " + std::to_string(int64_t(time.time_since_epoch().count())));
    }
    if (ec)
      return "";
    std::sort(parts.begin(), parts.end());
    std::string stamp;
    for (const std::string& p : parts)
      stamp += p + "\n";
    return stamp;
  }

  // vswhere's answer (visualStudioClang) kept in %TEMP%\kpp-visual-studio-clang.txt while the
  // instances are as they were: running vswhere was 50 to 60 ms of every kpp process, every spec
  // snippet's included (2026-11-04). Not with KPP_VSWHERE (a test's own vswhere).
  std::string cachedVisualStudioClangPath()
  {
    char temp[MAX_PATH + 1];
    DWORD n = GetTempPathA(DWORD(sizeof temp), temp);
    return n ? std::string(temp, n) + "kpp-visual-studio-clang.txt" : std::string();
  }
}

std::string visualStudioClang()
{
  static std::mutex mutex;
  static std::map<std::string, std::string> found;
  const char* own = getenv("KPP_VSWHERE");
  std::lock_guard lock(mutex);
  auto [it, added] = found.try_emplace(own ? own : "");
  std::string stamp, cachePath;
  if (added && !own)
  {
    stamp = visualStudioInstancesStamp();
    cachePath = cachedVisualStudioClangPath();
    std::string cached;
    if (!stamp.empty() && !cachePath.empty() && readFile(cachePath, cached))
    {
      size_t split = cached.rfind('\n', cached.size() > 1 ? cached.size() - 2 : 0);
      std::string clang = split == std::string::npos ? "" : cached.substr(split + 1);
      while (!clang.empty() && (clang.back() == '\n' || clang.back() == '\r'))
        clang.pop_back();
      std::error_code ec;
      if (split != std::string::npos && cached.compare(0, split + 1, stamp) == 0 && !clang.empty() && std::filesystem::exists(clang, ec))
      {
        it->second = clang;
        return it->second;
      }
    }
  }
  if (added)
    for (const char* prerelease : {"", " -prerelease"})
    {
      std::string installation =
        vswhere(std::string("-latest") + prerelease + " -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath");
      std::error_code ec;
      std::filesystem::path clang = std::filesystem::path(installation) / "VC" / "Tools" / "Llvm" / "x64" / "bin" / "clang.exe";
      if (!installation.empty() && std::filesystem::exists(clang, ec))
      {
        it->second = clang.string();
        break;
      }
    }
  if (added && !own && !stamp.empty() && !cachePath.empty() && !it->second.empty())
  {
    // (written whole under another name and renamed: another kpp reading it meanwhile sees the
    // old file or the new one)
    std::string part = cachePath + "." + std::to_string(GetCurrentProcessId());
    if (FILE* f = fopen(part.c_str(), "wb"))
    {
      std::string text = stamp + it->second + "\n";
      bool written = fwrite(text.data(), 1, text.size(), f) == text.size();
      written = fclose(f) == 0 && written;
      if (!written || !MoveFileExA(part.c_str(), cachePath.c_str(), MOVEFILE_REPLACE_EXISTING))
        DeleteFileA(part.c_str());
    }
  }
  return it->second;
}

// What a build that needs Visual Studio's clang lacks, and what to install (the end of a sentence
// that names the build): every Visual Studio here, prerelease ones too, lacks its Clang component.
std::string visualStudioMissing()
{
  std::vector<std::string> installations = vswhereLines("-all -prerelease -products * -property installationPath");
  std::string which;
  for (size_t i = 0; i < installations.size(); ++i)
    which += (i == 0 ? "" : i + 1 == installations.size() ? " and " : ", ") + installations[i];
  if (installations.size() == 1)
    return "needs Visual Studio's \"C++ Clang Compiler for Windows\" (with \"MSVC v143 - VS 2022 C++ x64/x86 build tools\" and a Windows "
           "SDK), which " + which + " does not have: Visual Studio Installer > Modify > Individual components";
  if (!installations.empty())
    return "needs Visual Studio's \"C++ Clang Compiler for Windows\" (with \"MSVC v143 - VS 2022 C++ x64/x86 build tools\" and a Windows "
           "SDK), which none of " + which + " has: Visual Studio Installer > Modify > Individual components, in one of them";
  return "needs Visual Studio 2022 or its Build Tools, and none is installed: install it with \"Desktop development with C++\" and, "
         "under Individual components, \"C++ Clang Compiler for Windows\"";
}
}
#else
namespace
{
  std::string visualStudioClang() { return ""; }
  std::string visualStudioMissing() { return "toolchain is Windows-only: on this host kpp builds with its own (bin/clang), KPP_CLANG's or the clang on PATH"; }
}
#endif
namespace
{
  std::atomic<bool> indentationWarningsEnabled{true};
  std::atomic<bool> unusedChecksEnabled{true};
  std::atomic<bool> slipChecksEnabled{true};
  std::atomic<bool> unusedFieldChecksEnabled{true};
  std::atomic<bool> zeroNullWarningsEnabled{false};
  std::mutex zeroNullMutex;
  std::set<std::string> zeroNullNotes; // (sorted, each token once)
  std::atomic<bool> thisWarningsEnabled{false};
  std::atomic<bool> explicitByDefaultEnabled{true};
  std::atomic<bool> noImplicitFallthroughEnabled{true};
  std::set<std::string> thisNotes; // (sorted, each name once per place, whichever walks reached it)
  std::atomic<bool> thisReferenceWarningsEnabled{false};
  std::atomic<bool> plainEnumWarningsEnabled{false};
  std::set<std::string> plainEnumNotes; // (sorted, each once, whichever walks reached it)
  std::atomic<bool> charSignWarningsEnabled{false};
  std::set<std::string> charSignNotes; // (sorted, each once, whichever walks reached it)
  std::set<std::string> thisReferenceNotes; // (sorted, each use once, whichever walks reached it)
}

std::set<std::pair<const void*, uint32_t>> zeroNullSeen;

bool firstZeroNull(const void* file, uint32_t token)
{
  std::lock_guard lock(zeroNullMutex);
  return zeroNullSeen.insert({file, token}).second;
}

void setExplicitByDefault(bool on) { explicitByDefaultEnabled = on; }

bool explicitByDefaultOn() { return explicitByDefaultEnabled; }

void setNoImplicitFallthrough(bool on) { noImplicitFallthroughEnabled = on; }

bool noImplicitFallthroughOn() { return noImplicitFallthroughEnabled; }

static bool thisReferenceEnabled = false;

void setThisReference(bool on) { thisReferenceEnabled = on; }

bool thisReferenceOn() { return thisReferenceEnabled; }

static bool implicitUsesEnabled = false;
static std::mutex implicitUsesMutex;
struct ImplicitTally
{
  uint64_t asked = 0;
  std::set<std::string> places;
};
static std::map<std::pair<const void*, uint32_t>, ImplicitTally> implicitRecords;

void setImplicitUses(bool on)
{
  std::lock_guard lock(implicitUsesMutex);
  implicitRecords.clear();
  implicitUsesEnabled = on;
}

bool implicitUsesOn() { return implicitUsesEnabled; }

void noteImplicitAsked(const void* file, uint32_t token)
{
  std::lock_guard lock(implicitUsesMutex);
  ++implicitRecords[{file, token}].asked;
}

void noteImplicitUse(const void* file, uint32_t token, const std::string& place)
{
  std::lock_guard lock(implicitUsesMutex);
  implicitRecords[{file, token}].places.insert(place);
}

std::vector<ImplicitRecord> takeImplicitRecords()
{
  std::lock_guard lock(implicitUsesMutex);
  std::vector<ImplicitRecord> out;
  for (auto& [key, tally] : implicitRecords)
    out.push_back({key.first, key.second, tally.asked, std::vector<std::string>(tally.places.begin(), tally.places.end())});
  implicitRecords.clear();
  return out;
}

void setThisWarnings(bool on)
{
  std::lock_guard lock(zeroNullMutex);
  thisNotes.clear();
  thisWarningsEnabled = on;
}

bool thisWarningsOn() { return thisWarningsEnabled; }

void noteThisWarning(const std::string& warning)
{
  std::lock_guard lock(zeroNullMutex);
  thisNotes.insert(warning);
}

std::vector<std::string> takeThisWarnings()
{
  std::lock_guard lock(zeroNullMutex);
  std::vector<std::string> out(thisNotes.begin(), thisNotes.end());
  thisNotes.clear();
  sortDiagnostics(out);
  return out;
}

void setPlainEnumWarnings(bool on)
{
  std::lock_guard lock(zeroNullMutex);
  plainEnumNotes.clear();
  plainEnumWarningsEnabled = on;
}

bool plainEnumWarningsOn() { return plainEnumWarningsEnabled; }

void notePlainEnumWarning(const std::string& warning)
{
  std::lock_guard lock(zeroNullMutex);
  plainEnumNotes.insert(warning);
}

std::vector<std::string> takePlainEnumWarnings()
{
  std::lock_guard lock(zeroNullMutex);
  std::vector<std::string> out(plainEnumNotes.begin(), plainEnumNotes.end());
  plainEnumNotes.clear();
  sortDiagnostics(out);
  return out;
}

void setCharSignWarnings(bool on)
{
  std::lock_guard lock(zeroNullMutex);
  charSignNotes.clear();
  charSignWarningsEnabled = on;
}

bool charSignWarningsOn() { return charSignWarningsEnabled; }

void noteCharSignWarning(const std::string& warning)
{
  std::lock_guard lock(zeroNullMutex);
  charSignNotes.insert(warning);
}

std::vector<std::string> takeCharSignWarnings()
{
  std::lock_guard lock(zeroNullMutex);
  std::vector<std::string> out(charSignNotes.begin(), charSignNotes.end());
  charSignNotes.clear();
  sortDiagnostics(out);
  return out;
}

void setThisReferenceWarnings(bool on)
{
  std::lock_guard lock(zeroNullMutex);
  thisReferenceNotes.clear();
  thisReferenceWarningsEnabled = on;
}

bool thisReferenceWarningsOn() { return thisReferenceWarningsEnabled; }

void noteThisReferenceWarning(const std::string& warning)
{
  std::lock_guard lock(zeroNullMutex);
  thisReferenceNotes.insert(warning);
}

std::vector<std::string> takeThisReferenceWarnings()
{
  std::lock_guard lock(zeroNullMutex);
  std::vector<std::string> out(thisReferenceNotes.begin(), thisReferenceNotes.end());
  thisReferenceNotes.clear();
  sortDiagnostics(out);
  return out;
}

void setZeroNullWarnings(bool on)
{
  std::lock_guard lock(zeroNullMutex);
  zeroNullNotes.clear();
  zeroNullSeen.clear();
  zeroNullWarningsEnabled = on;
}

bool zeroNullWarningsOn() { return zeroNullWarningsEnabled; }

void setIndentationWarnings(bool on) { indentationWarningsEnabled = on; }

bool indentationWarningsOn() { return indentationWarningsEnabled; }

void setUnusedChecks(bool on) { unusedChecksEnabled = on; }

bool unusedChecksOn() { return unusedChecksEnabled; }

void setSlipChecks(bool on) { slipChecksEnabled = on; }

bool slipChecksOn() { return slipChecksEnabled; }

void setUnusedFieldChecks(bool on) { unusedFieldChecksEnabled = on; }

bool unusedFieldChecksOn() { return unusedFieldChecksEnabled; }

void noteZeroNullWarning(const std::string& warning)
{
  std::lock_guard lock(zeroNullMutex);
  zeroNullNotes.insert(warning);
}

std::vector<std::string> takeZeroNullWarnings()
{
  std::lock_guard lock(zeroNullMutex);
  std::vector<std::string> out(zeroNullNotes.begin(), zeroNullNotes.end());
  zeroNullNotes.clear();
  sortDiagnostics(out); // (as a build without a server orders them)
  return out;
}
