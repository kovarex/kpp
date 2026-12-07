// The registry's libraries in a build (docs/build.md, "build.lock and the copies"; library-registry.md, "Versions,
// resolution and the lockfile"): build.lock, the release of each registry library chosen by minimal version
// selection, kpp's read-only cache of releases, and the store a release missing from the cache is unpacked from
// (kppnet/registry/layout.md): one in a directory, as `kpp publish --store` writes one, or one over HTTPS, whose
// index files and archives kpp downloads into its cache as it needs them (Https.cpp).
#include "Project/Internal.hpp"
#include "sha256.hpp"
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <type_traits>

namespace projects
{
  namespace
  {
#include "Lsp/Json.hpp"
#include "Lsp/JsonParser.hpp"

    std::vector<unsigned long> numbersOf(const std::string& version)
    {
      std::vector<unsigned long> numbers;
      versionNumbers(version, numbers);
      return numbers;
    }

    bool treeHash(const std::string& text)
    {
      return text.size() == 12 + 64 && text.rfind("sha256-tree:", 0) == 0 && text.find_first_not_of("0123456789abcdef", 12) == std::string::npos;
    }

    // A path in a store, relative to it, that stays inside it (an index entry's archive).
    bool storePath(const std::string& path)
    {
      if (path.empty() || path[0] == '/' || path.find('\\') != std::string::npos || path.find(':') != std::string::npos)
        return false;
      for (size_t at = 0; at <= path.size();)
      {
        size_t slash = std::min(path.find('/', at), path.size());
        std::string_view part(path.data() + at, slash - at);
        if (part.empty() || part == "." || part == "..")
          return false;
        at = slash + 1;
      }
      return true;
    }

    // The directory of a file:// URL (fileUrl's); false for another registry (https://, kpp.net's).
    bool urlPath(const std::string& url, fs::path& path)
    {
      if (url.rfind("file://", 0) != 0)
        return false;
      std::string text;
      for (size_t i = 7; i < url.size(); ++i)
        if (url[i] == '%' && i + 2 < url.size() && isxdigit((unsigned char)url[i + 1]) && isxdigit((unsigned char)url[i + 2]))
        {
          text += char(std::stoi(url.substr(i + 1, 2), nullptr, 16));
          i += 2;
        }
        else
          text += url[i];
#ifdef _WIN32
      if (text.size() >= 3 && text[0] == '/' && isalpha((unsigned char)text[1]) && text[2] == ':')
        text.erase(0, 1); // (file:///C:/...)
#endif
      path = host::pathOfUtf8(text).lexically_normal();
      if (!path.has_filename() && path.has_parent_path() && path != path.root_path())
        path = path.parent_path(); // (the URL's last /)
      return true;
    }

    // Whether this kpp may build a release: its minimum kpp is this kpp's version or older (an unknown version, kpp
    // built outside a git checkout, decides nothing here: resolveUses' check of the minimum says it).
    bool buildable(const StoreRelease& r)
    {
      std::vector<unsigned long> own, need;
      std::string version = ::kppVersion();
      version = version.substr(0, version.find('+'));
      return r.minimumKpp.empty() || !versionNumbers(version, own) || !versionNumbers(r.minimumKpp, need) || !(own < need);
    }

    // A directory of the cache and what is in it gone, its files made writable first (they are read-only).
    void removeTree(const fs::path& directory)
    {
      std::error_code ec, ignored;
      if (!fs::exists(directory, ec))
        return;
      for (fs::recursive_directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
        fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ignored);
      fs::remove_all(directory, ignored);
    }
  }

  // kpp's cache of releases, shared by every project of this user: KPP_LIBRARY_CACHE, else %LOCALAPPDATA%\kpp\libraries
  // on Windows, ~/Library/Caches/kpp/libraries on macOS, $XDG_CACHE_HOME/kpp/libraries or ~/.cache/kpp/libraries.
  fs::path libraryCache()
  {
    std::error_code ec;
    if (const char* given = getenv("KPP_LIBRARY_CACHE"); given && *given)
      return fs::absolute(fs::path(given), ec).lexically_normal();
#ifdef _WIN32
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA"); local && *local)
      return (fs::path(local) / "kpp" / "libraries").lexically_normal();
#elif defined(__APPLE__)
    if (const char* home = getenv("HOME"); home && *home)
      return (fs::path(home) / "Library" / "Caches" / "kpp" / "libraries").lexically_normal();
#else
    if (const char* xdg = getenv("XDG_CACHE_HOME"); xdg && *xdg && fs::path(xdg).is_absolute())
      return (fs::path(xdg) / "kpp" / "libraries").lexically_normal();
    if (const char* home = getenv("HOME"); home && *home)
      return (fs::path(home) / ".cache" / "kpp" / "libraries").lexically_normal();
#endif
    return (fs::temp_directory_path(ec) / "kpp-libraries").lexically_normal();
  }

  // A store in a directory as build.lock names it: file:///home/me/store/ (file:///C:/store/ on Windows), each byte
  // that is not a letter, a digit or - . _ ~ / : written %XX (a blank in a path would end build.lock's field).
  std::string fileUrl(const fs::path& directory)
  {
    std::error_code ec;
    std::string path = utf8Path(fs::absolute(directory, ec).lexically_normal());
    if (path.empty() || path.back() != '/')
      path += '/';
    std::string url = path[0] == '/' ? "file://" : "file:///";
    for (unsigned char c : path)
      if (isalnum(c) || strchr("-._~/:", c))
        url += char(c);
      else
      {
        char escaped[4];
        snprintf(escaped, sizeof escaped, "%%%02X", c);
        url += escaped;
      }
    return url;
  }

  // build.lock's lines: NAME VERSION#REVISION TREE REGISTRY [COPY], blanks between; a line that starts with # is a
  // comment; a CR before a line's end is not part of it (Git for Windows may check the file out with CRLF).
  bool readLock(const fs::path& file, std::vector<Locked>& lines, std::string& error)
  {
    std::string text;
    if (!readBytes(file, text))
    {
      error = file.string() + ": error: cannot read it";
      return false;
    }
    size_t number = 0;
    for (size_t at = 0; at < text.size();)
    {
      size_t end = std::min(text.find('\n', at), text.size());
      std::string line = text.substr(at, end - at);
      at = end + 1;
      ++number;
      std::vector<std::string> fields;
      for (size_t f = 0; f < line.size();)
      {
        if (line[f] == ' ' || line[f] == '\t' || line[f] == '\r')
        {
          ++f;
          continue;
        }
        size_t stop = line.find_first_of(" \t\r", f);
        stop = stop == std::string::npos ? line.size() : stop;
        fields.push_back(line.substr(f, stop - f));
        f = stop;
      }
      if (fields.empty() || fields[0][0] == '#')
        continue;
      std::string where = file.string() + ":" + std::to_string(number) + ": error: ";
      if (fields.size() < 4 || fields.size() > 5)
      {
        error = where + "a line of build.lock is NAME VERSION#REVISION TREE REGISTRY, and COPY when the project keeps one (docs/build.md, "
                        "\"build.lock and the copies\")";
        return false;
      }
      Locked l;
      l.name = fields[0];
      size_t hash = fields[1].find('#');
      l.version = fields[1].substr(0, hash);
      std::string revision = hash == std::string::npos ? "" : fields[1].substr(hash + 1);
      std::vector<unsigned long> numbers;
      if (!versionNumbers(l.version, numbers) || std::count(l.version.begin(), l.version.end(), '.') != 2 || revision.empty() ||
          revision.size() > 9 || revision.find_first_not_of("0123456789") != std::string::npos)
      {
        error = where + fields[1] + " is not a release's VERSION#REVISION (1.3.2#1)";
        return false;
      }
      l.revision = std::stol(revision);
      l.tree = fields[2];
      l.registry = fields[3];
      l.copy = fields.size() == 5 ? fields[4] : "";
      if (!treeHash(l.tree))
        error = where + l.tree + " is not a tree hash (sha256-tree: and 64 hex digits)";
      else if (l.registry.rfind("file://", 0) != 0 && l.registry.rfind("https://", 0) != 0)
        error = where + l.registry + " is not a registry (https://... or file:///... for a store in a directory)";
      else if (!l.copy.empty() && l.copy != "libraries/" + l.name)
        error = where + "the copy of " + l.name + " is libraries/" + l.name + ", not " + l.copy;
      else if (std::any_of(lines.begin(), lines.end(), [&](const Locked& other) { return other.name == l.name; }))
        error = where + l.name + " has two lines";
      if (!error.empty())
        return false;
      lines.push_back(l);
    }
    return true;
  }

  // build.lock's text: a comment, then a line per release sorted by name, its columns aligned.
  std::string lockText(const std::vector<Locked>& lines)
  {
    std::vector<Locked> sorted = lines;
    std::sort(sorted.begin(), sorted.end(), [](const Locked& a, const Locked& b) { return a.name < b.name; });
    size_t name = 0, release = 0, registry = 0;
    bool copies = false;
    for (const Locked& l : sorted)
    {
      name = std::max(name, l.name.size());
      release = std::max(release, l.version.size() + 1 + std::to_string(l.revision).size());
      registry = std::max(registry, l.registry.size());
      copies = copies || !l.copy.empty();
    }
    std::string text = "# The release of each registry library this project uses, written by kpp (docs/build.md, \"build.lock and the\n"
                       "# copies\"): name, version#revision, tree hash, the registry it came from, the project's copy when it keeps one.\n";
    auto padded = [](std::string s, size_t width) { return s + std::string(width - s.size() + 2, ' '); };
    for (const Locked& l : sorted)
    {
      text += padded(l.name, name) + padded(l.version + "#" + std::to_string(l.revision), release) + l.tree + "  ";
      text += l.copy.empty() ? l.registry : padded(l.registry, registry) + l.copy;
      text += '\n';
    }
    return text;
  }

  Registry::Registry(const fs::path& root, const Request& request)
    : root(root), cache(libraryCache()), registry(request.registry), locked(request.locked), write(request.writeLock)
  {
  }

  bool Registry::load()
  {
    fs::path file = this->root / "build.lock";
    std::error_code ec;
    if (!fs::exists(file, ec))
      return true;
    std::vector<Locked> lines;
    std::string error;
    if (!readLock(file, lines, error))
    {
      fprintf(stderr, "%s\n", error.c_str());
      return false;
    }
    for (const Locked& l : lines)
      this->lock[l.name] = l;
    return true;
  }

  void Registry::startPass()
  {
    this->picks.clear();
    this->owned.clear();
    this->restart = false;
  }

  const Locked* Registry::chosen(const std::string& name) const
  {
    auto picked = this->picks.find(name);
    return picked == this->picks.end() ? nullptr : &picked->second.release;
  }

  bool Registry::inCache(const fs::path& directory) const
  {
    std::error_code ec;
    return fs::absolute(directory, ec).lexically_normal().parent_path() == this->cache;
  }

  // The store a library's releases come from: --registry's, else the one build.lock took it from. An https registry's
  // store is kpp's copy of the files it downloaded from it (mirrorOf).
  bool Registry::storeOf(const std::string& name, const std::string& user, const fs::path& looked, fs::path& store, std::string& url)
  {
    if (!this->registry.empty())
    {
      if (httpsUrl(this->registry))
      {
        url = this->registry;
        store = this->mirrorOf(url);
        return true;
      }
      store = fs::path(this->registry);
      url = fileUrl(store);
      return true;
    }
    auto l = this->lock.find(name);
    if (l != this->lock.end() && urlPath(l->second.registry, store))
    {
      url = l->second.registry;
      return true;
    }
    if (l != this->lock.end() && httpsUrl(l->second.registry))
    {
      url = l->second.registry;
      store = this->mirrorOf(url);
      return true;
    }
    std::error_code ec;
    if (l != this->lock.end())
      fprintf(stderr, "%s: error: build.lock takes %s from %s, which is no registry kpp reaches: --registry names one (an https:// URL, or a "
                      "store's directory) that has it\n", user.c_str(), l->second.shown().c_str(), l->second.registry.c_str());
    else
      fprintf(stderr, "%s: error: the library %s is neither in %s nor among kpp's own libraries (%s), and no registry is given: --registry "
                      "URL names one over HTTPS, --registry DIR a store in a directory (kpp publish --store writes one)\n", user.c_str(),
              name.c_str(), fs::absolute(looked, ec).lexically_normal().string().c_str(), defaultLibraries(compilerPath()).string().c_str());
    return false;
  }

  // Where kpp keeps what it downloads of an https registry: <the cache>/registries/<its host and path>-<the first 8
  // digits of its URL's SHA-256>, laid out as the store (index/, archives/).
  fs::path Registry::mirrorOf(const std::string& url)
  {
    std::string name;
    for (size_t i = strlen("https://"); i < url.size() && name.size() < 60; ++i)
      name += isalnum((unsigned char)url[i]) || url[i] == '.' || url[i] == '-' ? url[i] : '_';
    while (!name.empty() && name.back() == '_')
      name.pop_back();
    fs::path store = this->cache / "registries" / (name + "-" + Sha256::of(url).substr(0, 8));
    this->mirrors[utf8Path(store)] = url;
    return store;
  }

  // A store as messages name it: an https registry's URL, else its directory.
  std::string Registry::named(const fs::path& store) const
  {
    auto found = this->mirrors.find(utf8Path(store));
    return found == this->mirrors.end() ? store.string() : found->second;
  }

  // A library's releases in its store's index/NAME.json, read once.
  bool Registry::index(const std::string& name, const std::string& user, const fs::path& looked, const std::vector<StoreRelease>*& releases,
                       fs::path& store, std::string& url)
  {
    if (!storeOf(name, user, looked, store, url))
      return false;
    std::string key = utf8Path(store) + "\n" + name;
    if (auto known = this->indexes.find(key); known != this->indexes.end())
    {
      releases = &known->second;
      return true;
    }
    std::error_code ec;
    // An https registry's index files, downloaded once a run: config.json (a registry has one) and the library's (a 404
    // says the registry has no such library).
    if (auto mirror = this->mirrors.find(utf8Path(store)); mirror != this->mirrors.end())
      for (const std::string& part : {std::string("index/config.json"), "index/" + name + ".json"})
      {
        fs::path local = store / host::pathOfUtf8(part);
        if (this->fetched.count(utf8Path(local)))
          continue;
        int status = 0;
        std::string error;
        bool got = download(mirror->second + part, local, status, error);
        if (!got)
          fs::remove(local, ec);
        if (got || (status == 404 && part != "index/config.json"))
        {
          this->fetched.insert(utf8Path(local));
          continue;
        }
        fprintf(stderr, "%s: error: %s%s\n", user.c_str(), error.c_str(), status == 404 ? " (it is no registry: it has no index/config.json)" : "");
        return false;
      }
    if (!fs::is_directory(store / "index", ec))
    {
      fprintf(stderr, "%s: error: the registry %s is no store: it has no index/ (kpp publish --store writes one; kppnet/registry/layout.md)\n",
              user.c_str(), this->named(store).c_str());
      return false;
    }
    std::string text;
    fs::path config = store / "index" / "config.json";
    if (fs::exists(config, ec))
    {
      readBytes(config, text);
      JsonParser parser{text};
      Json j = parser.value();
      if (!parser.ok || j["format"].kind != Json::Number || j["format"].integer() != 1)
      {
        fprintf(stderr, "%s: error: the store's format is not 1, the one this kpp reads (kppnet/registry/layout.md)\n", config.string().c_str());
        return false;
      }
    }
    fs::path file = store / "index" / (name + ".json");
    if (!fs::is_regular_file(file, ec))
    {
      fprintf(stderr, "%s: error: the library %s is neither in %s, nor among kpp's own libraries (%s), nor in the registry %s\n", user.c_str(),
              name.c_str(), fs::absolute(looked, ec).lexically_normal().string().c_str(), defaultLibraries(compilerPath()).string().c_str(),
              this->named(store).c_str());
      return false;
    }
    text.clear();
    readBytes(file, text);
    JsonParser parser{text};
    Json j = parser.value();
    if (!parser.ok || j.kind != Json::Object || j["name"].text != name || j["releases"].kind != Json::Array)
    {
      fprintf(stderr, "%s: error: it is not the index of the library %s (kppnet/registry/layout.md)\n", file.string().c_str(), name.c_str());
      return false;
    }
    std::vector<StoreRelease> list;
    for (const Json& r : j["releases"].items)
    {
      StoreRelease s;
      s.version = r["version"].text;
      s.revision = r["revision"].kind == Json::Number ? long(r["revision"].integer()) : -1;
      s.tree = r["tree"].text;
      s.archive = r["archive"].text;
      s.archiveSha256 = r["archive_sha256"].text;
      s.minimumKpp = r["kpp"].text;
      s.yanked = r["yanked"].kind == Json::String ? r["yanked"].text : r["yanked"].kind == Json::Null ? "" : "(no reason given)";
      s.removed = r["removed"].kind == Json::String ? r["removed"].text : r["removed"].kind == Json::Null ? "" : "(no reason given)";
      std::string wrong;
      if (!versionNumbers(s.version, s.numbers) || std::count(s.version.begin(), s.version.end(), '.') != 2)
        wrong = "its version \"" + s.version + "\"";
      else if (s.revision < 0 || double(s.revision) != r["revision"].number)
        wrong = "its revision";
      else if (!treeHash(s.tree))
        wrong = "its tree";
      else if (s.removed.empty() && !storePath(s.archive))
        wrong = "its archive \"" + s.archive + "\"";
      else if (!s.archiveSha256.empty() && (s.archiveSha256.size() != 64 || s.archiveSha256.find_first_not_of("0123456789abcdef") != std::string::npos))
        wrong = "its archive_sha256";
      if (!wrong.empty())
      {
        fprintf(stderr, "%s: error: release %zu is not a release's entry: %s (kppnet/registry/layout.md)\n", file.string().c_str(), list.size() + 1,
                wrong.c_str());
        return false;
      }
      list.push_back(s);
    }
    releases = &(this->indexes[key] = std::move(list));
    return true;
  }

  // Where a release is in kpp's cache: <cache>/NAME-VERSION-<the tree hash's first 8 digits>, and beside it the same
  // name with .tree holding the whole tree hash, written before the directory was moved into place. 1 when it is
  // there, 0 when it is not, -1 (the error printed) when the cache holds something else under its name.
  int Registry::cached(const Locked& release, fs::path& directory)
  {
    std::string base = release.name + "-" + release.version + "-" + release.tree.substr(12, 8);
    directory = this->cache / base;
    fs::path treeFile = this->cache / (base + ".tree");
    std::error_code ec;
    if (!fs::is_directory(directory, ec))
      return 0;
    std::string tree, error;
    readBytes(treeFile, tree);
    while (!tree.empty() && (tree.back() == '\n' || tree.back() == '\r'))
      tree.pop_back();
    if (tree == release.tree)
      return 1;
    std::vector<ReleaseFile> files;
    if (tree.empty() && filesOf(directory, files, error) && treeHashOf(manifestOf(files)) == release.tree && writeBytes(treeFile, release.tree + "\n", error))
      return 1; // (its .tree was deleted: the files are the release's)
    fprintf(stderr, "error: kpp's cache of releases has %s, which is not %s (%s): delete it, and kpp unpacks the release again\n",
            directory.string().c_str(), release.shown().c_str(), release.tree.c_str());
    return -1;
  }

  // A release unpacked from its store's archive into the cache: the archive's SHA-256 checked against the index, the
  // files' tree hash against the release's, then the files written read-only into a directory of their own and
  // that directory moved into place, so that a reader sees the whole release or none of it.
  bool Registry::unpack(const Locked& release, const StoreRelease& entry, const fs::path& store, fs::path& directory)
  {
    fs::path archive = store / host::pathOfUtf8(entry.archive);
    std::string bytes, error, what = release.shown();
    // An https registry's archive is downloaded, read and deleted: the release unpacked into the cache is what stays.
    auto mirror = this->mirrors.find(utf8Path(store));
    int status = 0;
    if (mirror != this->mirrors.end() && !download(mirror->second + entry.archive, archive, status, error))
    {
      fprintf(stderr, "error: %s, the archive of %s\n", error.c_str(), what.c_str());
      return false;
    }
    bool read = readBytes(archive, bytes);
    std::error_code ignored;
    if (mirror != this->mirrors.end())
      fs::remove(archive, ignored);
    if (!read)
    {
      fprintf(stderr, "error: cannot read %s, the archive of %s in the store %s\n", archive.string().c_str(), what.c_str(), store.string().c_str());
      return false;
    }
    std::string shownArchive = mirror != this->mirrors.end() ? mirror->second + entry.archive : archive.string();
    if (!entry.archiveSha256.empty() && Sha256::of(bytes) != entry.archiveSha256)
    {
      fprintf(stderr, "error: %s is not the archive the store's index names for %s (its SHA-256 differs): the store is damaged\n",
              shownArchive.c_str(), what.c_str());
      return false;
    }
    std::vector<ReleaseFile> files;
    if (!unzip(bytes, size_t(64) << 20, files, error))
    {
      fprintf(stderr, "error: %s, the archive of %s: %s\n", shownArchive.c_str(), what.c_str(), error.c_str());
      return false;
    }
    std::string tree = treeHashOf(manifestOf(files));
    if (tree != release.tree)
    {
      fprintf(stderr, "error: %s unpacks to the tree %s, and %s is %s: the store is damaged\n", shownArchive.c_str(), tree.c_str(), what.c_str(),
              release.tree.c_str());
      return false;
    }
    std::string base = release.name + "-" + release.version + "-" + release.tree.substr(12, 8);
    fs::path partial = this->cache / (base + ".partial-" + std::to_string(host::processId()));
    directory = this->cache / base;
    removeTree(partial);
    std::error_code ec;
    if (!writeFiles(partial, files, true, error))
    {
      fprintf(stderr, "error: %s into kpp's cache of releases (%s)\n", error.c_str(), this->cache.string().c_str());
      removeTree(partial);
      return false;
    }
    if (!writeBytes(this->cache / (base + ".tree"), release.tree + "\n", error))
    {
      fprintf(stderr, "error: %s\n", error.c_str());
      removeTree(partial);
      return false;
    }
    // (Windows refuses to move a directory while a virus scanner reads a file just written in it: tried again for 5 s.)
    for (int attempt = 0; attempt < 100; ++attempt)
    {
      fs::rename(partial, directory, ec);
      std::error_code ignored;
      if (!ec || fs::exists(directory, ignored))
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (ec)
    {
      removeTree(partial);
      fs::path there;
      if (cached(release, there) != 1) // (another kpp unpacked it first: then it is there)
      {
        fprintf(stderr, "error: cannot move %s to %s: %s\n", partial.string().c_str(), directory.string().c_str(), ec.message().c_str());
        return false;
      }
    }
    // Said once the resolution is over, of the releases it chose (a pass that started again may have unpacked another).
    this->unpacked.push_back({release.tree, what + " from " + this->named(store) + " into " + directory.string()});
    return true;
  }

  bool Registry::find(const Use& use, const std::string& user, const fs::path& looked, fs::path& directory)
  {
    const std::string& name = use.name;
    std::vector<unsigned long> minimum;
    if (!use.minimum.empty() && !versionNumbers(use.minimum, minimum))
    {
      fprintf(stderr, "%s: error: it uses the library %s %s or later, and %s is not a version (major.minor.patch)\n", user.c_str(), name.c_str(),
              use.minimum.c_str(), use.minimum.c_str());
      return false;
    }
    // The release is the lowest at or after the highest minimum any use() of the library has given in any pass
    // (minimal version selection, as Go's), build.lock's release counting as one.
    std::vector<unsigned long>& floor = this->floors[name];
    auto raise = [&](const std::vector<unsigned long>& v)
    {
      if (floor < v)
        floor = v;
    };
    auto pinned = this->lock.find(name);
    if (pinned != this->lock.end())
      raise(numbersOf(pinned->second.version));
    raise(minimum);
    fs::path store;
    std::string url;
    const std::vector<StoreRelease>* releases = nullptr;
    // A use() with no minimum of a library build.lock does not have: its newest release (build.md: "use("json") takes
    // the newest release the first time, and build.lock pins it from then on").
    if (minimum.empty() && pinned == this->lock.end())
    {
      if (!index(name, user, looked, releases, store, url))
        return false;
      const StoreRelease* newest = nullptr;
      for (const StoreRelease& r : *releases)
        if (r.yanked.empty() && r.removed.empty() && buildable(r) && (!newest || newest->numbers < r.numbers))
          newest = &r;
      if (!newest)
      {
        fprintf(stderr, "%s: error: the registry %s has no release of %s that this kpp can build (each is yanked, removed or needs a later "
                        "kpp)\n", user.c_str(), this->named(store).c_str(), name.c_str());
        return false;
      }
      raise(newest->numbers);
    }
    if (auto picked = this->picks.find(name); picked != this->picks.end())
    {
      if (!(picked->second.number.numbers < floor))
      {
        directory = picked->second.directory;
        return true;
      }
      this->restart = true; // (a later release than the one chosen earlier in this pass: every use() is resolved again)
      return false;
    }
    Locked choice;
    if (pinned != this->lock.end() && numbersOf(pinned->second.version) == floor)
    {
      choice = pinned->second; // build.lock's release; its copy in libraries/ is gone, or this would not be asked
      choice.copy.clear();
    }
    else
    {
      if (!releases && !index(name, user, looked, releases, store, url))
        return false;
      const StoreRelease* best = nullptr;
      for (const StoreRelease& r : *releases)
        if (r.yanked.empty() && r.removed.empty() && !(r.numbers < floor) &&
            (!best || r.numbers < best->numbers || (r.numbers == best->numbers && best->revision < r.revision)))
          best = &r;
      if (!best)
      {
        std::string have;
        for (const StoreRelease& r : *releases)
          have += (have.empty() ? "" : ", ") + r.version + "#" + std::to_string(r.revision) + (r.yanked.empty() ? "" : " (yanked)") +
                  (r.removed.empty() ? "" : " (removed)");
        fprintf(stderr, "%s: error: the library %s is needed at %lu.%lu.%lu or later (the highest minimum of its use() lines and build.lock), "
                        "and the registry %s has %s\n", user.c_str(), name.c_str(), floor[0], floor[1], floor[2], this->named(store).c_str(),
                have.empty() ? "no release of it" : have.c_str());
        return false;
      }
      choice = Locked{name, best->version, best->tree, url, "", best->revision};
    }
    fs::path at;
    if (!obtain(choice, user, looked, at))
      return false;
    this->picks[name] = Picked{choice, ReleaseNumber{numbersOf(choice.version), choice.revision}, at};
    directory = at;
    return true;
  }

  bool Registry::newest(const Locked& line, const std::string& user, Locked& release, std::string& later)
  {
    fs::path store;
    std::string url;
    const std::vector<StoreRelease>* releases = nullptr;
    if (!index(line.name, user, this->root / "libraries" / line.name, releases, store, url))
      return false;
    std::vector<unsigned long> now = numbersOf(line.version), beyond;
    ReleaseNumber best{now, line.revision};
    release = line;
    later.clear();
    for (const StoreRelease& r : *releases)
    {
      if (!r.yanked.empty() || !r.removed.empty() || !buildable(r))
        continue;
      if (r.numbers[0] > now[0] && beyond < r.numbers)
      {
        beyond = r.numbers;
        later = r.version;
      }
      if (r.numbers[0] == now[0] && best < ReleaseNumber{r.numbers, r.revision})
      {
        best = ReleaseNumber{r.numbers, r.revision};
        release = Locked{line.name, r.version, r.tree, url, line.copy, r.revision};
      }
    }
    return true;
  }

  bool Registry::obtain(const Locked& release, const std::string& user, const fs::path& looked, fs::path& directory)
  {
    int there = cached(release, directory);
    if (there != 0)
      return there > 0;
    fs::path store;
    std::string url;
    const std::vector<StoreRelease>* releases = nullptr;
    if (!index(release.name, user, looked, releases, store, url))
      return false;
    const StoreRelease* entry = nullptr;
    for (const StoreRelease& r : *releases)
      if (r.version == release.version && r.revision == release.revision)
        entry = &r;
    if (!entry)
    {
      fprintf(stderr, "%s: error: build.lock's %s is neither in kpp's cache of releases (%s) nor in the registry %s\n", user.c_str(),
              release.shown().c_str(), this->cache.string().c_str(), this->named(store).c_str());
      return false;
    }
    if (entry->tree != release.tree)
    {
      fprintf(stderr, "%s: error: the registry %s has %s with the tree %s, and build.lock has %s: a release never changes, so the registry or "
                      "build.lock is wrong\n", user.c_str(), this->named(store).c_str(), release.shown().c_str(), entry->tree.c_str(),
              release.tree.c_str());
      return false;
    }
    if (!entry->removed.empty())
    {
      fprintf(stderr, "%s: error: %s was removed from the registry %s: %s\n", user.c_str(), release.shown().c_str(),
              this->named(store).c_str(), entry->removed.c_str());
      return false;
    }
    if (!entry->yanked.empty())
      printf("kpp: %s, which build.lock names, is yanked: %s\n", release.shown().c_str(), entry->yanked.c_str());
    return unpack(release, *entry, store, directory);
  }

  bool Registry::finish()
  {
    // build.lock as the build has it: each release chosen, and each copy in libraries/ build.lock has that was used.
    std::map<std::string, Locked> now;
    for (const auto& [name, picked] : this->picks)
      now[name] = picked.release;
    for (const std::string& name : this->owned)
      if (auto l = this->lock.find(name); l != this->lock.end() && !l->second.copy.empty())
        now[name] = l->second;
    std::vector<std::string> changes;
    auto treeOf = [](const Locked& l) { return " (" + l.tree.substr(0, 24) + "...)"; };
    for (const auto& [name, l] : now)
    {
      auto before = this->lock.find(name);
      if (before == this->lock.end())
        changes.push_back("added " + l.shown() + treeOf(l));
      else if (before->second.version != l.version || before->second.revision != l.revision || before->second.tree != l.tree)
        changes.push_back("moved " + name + " from " + before->second.version + "#" + std::to_string(before->second.revision) + " to " + l.version +
                          "#" + std::to_string(l.revision) + treeOf(l));
      else if (before->second.copy != l.copy)
        changes.push_back(l.shown() + " is taken from the registry again: its copy " + before->second.copy + " is gone");
    }
    for (const auto& [name, l] : this->lock)
      if (!now.count(name))
        changes.push_back("removed " + l.shown() + (this->owned.count(name) ? " (the project's libraries/" + name + " is used)" : " (no longer taken from the registry)"));
    for (const auto& [tree, line] : this->unpacked)
      if (std::any_of(now.begin(), now.end(), [&](const auto& l) { return l.second.tree == tree; }))
        printf("kpp: unpacked %s\n", line.c_str());
    if (changes.empty())
      return true;
    fs::path file = this->root / "build.lock";
    if (this->locked)
    {
      fprintf(stderr, "%s: error: the build's registry libraries are not build.lock's, and --locked keeps it as it is:\n", file.string().c_str());
      for (const std::string& c : changes)
        fprintf(stderr, "  %s\n", c.c_str());
      return false;
    }
    if (!this->write)
      return true;
    std::vector<Locked> lines;
    for (const auto& [name, l] : now)
      lines.push_back(l);
    std::string error;
    std::error_code ec;
    if (lines.empty())
      fs::remove(file, ec);
    else if (!writeBytes(file, lockText(lines), error))
    {
      fprintf(stderr, "error: %s\n", error.c_str());
      return false;
    }
    for (const std::string& c : changes)
      printf("kpp: build.lock: %s\n", c.c_str());
    if (lines.empty())
      printf("kpp: build.lock: deleted (no registry library is used)\n");
    return true;
  }
}
