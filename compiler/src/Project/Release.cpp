// kpp publish (docs/build.md, "Publishing a library"; library-registry.md, "The libraries the game uses, on
// kpp.net"): a library's release, its files hashed as the registry hashes a tree (kppnet/registry/tree_hash.py is
// the reference, which this agrees with byte for byte), packed, signed with the maintainer's SSH key, and either
// sent to a registry over HTTPS, whose service (kpp.net's registry.cgi) checks it and writes it into its store, or
// written into a store in a directory (kppnet/registry/layout.md) with its index entry and a line of the store's log.
#include "Project/Internal.hpp"
#include "sha256.hpp"
#include <cctype>
#include <functional>
#include <ctime>
#include <set>
#include <type_traits>

namespace projects
{
  namespace
  {
#include "Lsp/Json.hpp"
#include "Lsp/JsonParser.hpp"

    std::string lower(std::string text)
    {
      for (char& c : text)
        c = char(tolower((unsigned char)c));
      return text;
    }

    // A readme's or a licence's name at a library's top, which every release holds: README, LICENSE, LICENCE,
    // COPYING, NOTICE, AUTHORS or CHANGELOG, with any ending (LICENSE.txt, README.md), in any letter case.
    bool topDocument(const std::string& name)
    {
      std::string n = lower(name);
      for (const char* start : {"readme", "license", "licence", "copying", "notice", "authors", "changelog"})
        if (n.rfind(start, 0) == 0)
          return true;
      return false;
    }

    bool licenceText(const std::string& name)
    {
      std::string n = lower(name);
      return n.rfind("license", 0) == 0 || n.rfind("licence", 0) == 0 || n.rfind("copying", 0) == 0;
    }

    // A prebuilt binary, which a release does not hold (library-registry.md, "C dependencies": a binary
    // library is a kind of its own, not built yet): an executable, a shared or static library, an object, a
    // debugger's database.
    bool prebuilt(const std::string& path)
    {
      std::string n = lower(path.substr(path.rfind('/') + 1));
      for (const char* ending : {".exe", ".dll", ".so", ".dylib", ".lib", ".a", ".o", ".obj", ".pdb", ".ilk", ".exp"})
        if (n.size() > strlen(ending) && n.compare(n.size() - strlen(ending), std::string::npos, ending) == 0)
          return true;
      return n.find(".so.") != std::string::npos;
    }

    // What a release holds (docs/build.md, "Publishing a library"): build.kpp, the library's roots, the
    // paths release() names, and the readme and licence files at its top. Left out, anywhere under them:
    // a file or directory whose name starts with a dot (.git), and the test roots unless release() names
    // them; at the top, build/, libraries/ (the libraries it uses, which are releases of their own),
    // build.kpp.user and build.lock (the library's own pins: its users choose its libraries' releases). A symbolic link or another file that is not a regular one is an error (tree_hash.py's
    // rule), as are two paths that differ only in letter case (the release must unpack on Windows).
    class ReleaseFiles
    {
    public:
      ReleaseFiles(const fs::path& base, const KppLibrary& library) : base(fs::absolute(base).lexically_normal())
      {
        for (const std::string& t : library.testRoots)
          this->testRoots.push_back(utf8Path(host::pathOfUtf8(t).lexically_normal()));
        for (const std::string& r : library.releasePaths)
          this->named.push_back(utf8Path(host::pathOfUtf8(r).lexically_normal()));
      }

      bool add(const std::string& relative, const char* what, std::string& error)
      {
        fs::path start = (base / host::pathOfUtf8(relative)).lexically_normal();
        std::error_code ec;
        if (!isInside(base, start) && start != base)
        {
          error = std::string(what) + " " + relative + " is outside the library's directory " + base.string();
          return false;
        }
        fs::file_status status = fs::symlink_status(start, ec);
        if (ec || !fs::exists(status))
        {
          error = std::string(what) + " " + relative + " is not there (" + start.string() + ")";
          return false;
        }
        if (fs::is_regular_file(status))
          return file(start, error);
        if (!fs::is_directory(status))
          return special(start, error);
        if (start != base && left(utf8Path(start.lexically_relative(base))))
        {
          error = std::string(what) + " " + relative + " is left out of every release: a name that starts with a dot, build/, libraries/, "
                  "build.kpp.user, build.lock or a test root";
          return false;
        }
        fs::recursive_directory_iterator it(start, fs::directory_options::none, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
          const fs::directory_entry& entry = *it;
          std::string path = utf8Path(entry.path().lexically_relative(base));
          fs::file_status s = entry.symlink_status(ec);
          if (ec)
            break;
          if (left(path))
          {
            if (fs::is_directory(s))
              it.disable_recursion_pending();
            continue;
          }
          if (fs::is_directory(s))
            continue;
          if (!fs::is_regular_file(s))
            return special(entry.path(), error);
          if (!file(entry.path(), error))
            return false;
        }
        if (ec)
        {
          error = "cannot list " + start.string() + ": " + ec.message();
          return false;
        }
        return true;
      }

      // The files, sorted by the bytes of their paths, each read; false for two paths that differ only in
      // letter case.
      bool finish(std::vector<ReleaseFile>& out, std::string& error)
      {
        std::map<std::string, std::string> seen;
        for (const auto& [path, full] : this->files)
        {
          auto [at, added] = seen.emplace(lower(path), path);
          if (!added)
          {
            error = at->second + " and " + path + " differ only in letter case, and a release must unpack on Windows";
            return false;
          }
          ReleaseFile& f = out.emplace_back(ReleaseFile{path, full, {}});
          if (!readBytes(full, f.content))
          {
            error = "cannot read " + full.string();
            return false;
          }
        }
        return true;
      }

    private:
      static bool under(const std::string& path, const std::string& directory)
      {
        return path == directory || (path.size() > directory.size() && path.compare(0, directory.size(), directory) == 0 &&
                                      path[directory.size()] == '/');
      }

      // Whether the release leaves path out (relative to the library's directory).
      bool left(const std::string& path) const
      {
        for (size_t at = 0; at < path.size();)
        {
          size_t slash = std::min(path.find('/', at), path.size());
          if (path[at] == '.')
            return true;
          at = slash + 1;
        }
        std::string top = path.substr(0, path.find('/'));
        if (top == "build" || top == "libraries" || path == "build.kpp.user" || path == "build.lock")
          return true;
        for (const std::string& t : this->testRoots)
          if (under(path, t) && std::none_of(this->named.begin(), this->named.end(), [&](const std::string& n) { return under(path, n); }))
            return true;
        return false;
      }

      bool file(const fs::path& full, std::string& error)
      {
        std::string path = utf8Path(full.lexically_relative(base));
        if (prebuilt(path))
        {
          error = path + " is a prebuilt binary, which a release does not hold: it is source (library-registry.md, \"C dependencies\")";
          return false;
        }
        this->files.emplace(path, full);
        return true;
      }

      static bool special(const fs::path& full, std::string& error)
      {
        error = full.string() + " is a symbolic link or another file that is not a regular one, which a release cannot hold";
        return false;
      }

      fs::path base;
      std::vector<std::string> testRoots, named;
      std::map<std::string, fs::path> files; // by path: sorted by its bytes
    };

    // JSON as the store keeps it, members in their order: two spaces per level, or on one line (a log's).
    void writeJson(const Json& j, std::string& out, bool oneLine = false, int depth = 0)
    {
      // Before an item: a new line and its indentation, or on one line a space after the comma.
      auto indent = [&](int d, bool first)
      {
        if (!oneLine)
          out += '\n', out.append(size_t(2 * d), ' ');
        else if (!first)
          out += ' ';
      };
      auto string = [&](const std::string& text)
      {
        out += '"';
        for (unsigned char c : text)
          if (c == '"' || c == '\\')
            out += '\\', out += char(c);
          else if (c < 0x20)
          {
            char escaped[8];
            snprintf(escaped, sizeof escaped, "\\u%04x", c);
            out += escaped;
          }
          else
            out += char(c);
        out += '"';
      };
      switch (j.kind)
      {
      case Json::Null: out += "null"; break;
      case Json::Bool: out += j.boolean ? "true" : "false"; break;
      case Json::Number:
      {
        char buffer[32];
        if (j.number == double(int64_t(j.number)))
          snprintf(buffer, sizeof buffer, "%lld", (long long)j.number);
        else
          snprintf(buffer, sizeof buffer, "%.17g", j.number);
        out += buffer;
        break;
      }
      case Json::String: string(j.text); break;
      case Json::Array:
        if (j.items.empty())
        {
          out += "[]";
          break;
        }
        out += '[';
        for (size_t k = 0; k < j.items.size(); ++k)
        {
          if (k)
            out += ',';
          indent(depth + 1, k == 0);
          writeJson(j.items[k], out, oneLine, depth + 1);
        }
        if (!oneLine)
          indent(depth, false);
        out += ']';
        break;
      case Json::Object:
        if (j.members.empty())
        {
          out += "{}";
          break;
        }
        out += '{';
        for (size_t k = 0; k < j.members.size(); ++k)
        {
          if (k)
            out += ',';
          indent(depth + 1, k == 0);
          string(j.members[k].first);
          out += ": ";
          writeJson(j.members[k].second, out, oneLine, depth + 1);
        }
        if (!oneLine)
          indent(depth, false);
        out += '}';
        break;
      }
    }

    // A registry name (library-registry.md, "What a library is"): lowercase letters, digits and _, starting
    // with a letter, 2 to 48 characters; it is the library's scope qualifier (zlib::).
    bool registryName(const std::string& name)
    {
      return name.size() >= 2 && name.size() <= 48 && islower((unsigned char)name[0]) &&
             std::all_of(name.begin(), name.end(), [](char c) { return islower((unsigned char)c) || isdigit((unsigned char)c) || c == '_'; });
    }

    // An SPDX licence expression's form (https://spdx.github.io/spdx-spec/v2.3/SPDX-license-expressions/):
    // identifiers (letters, digits, '.', '-', a '+' at the end; LicenseRef-...) joined by AND and OR, an
    // exception after WITH, parentheses. Whether each identifier is on SPDX's list is not checked.
    bool spdxExpression(const std::string& text)
    {
      std::vector<std::string> tokens;
      for (size_t at = 0; at < text.size();)
      {
        char c = text[at];
        if (c == ' ')
          ++at;
        else if (c == '(' || c == ')')
          tokens.push_back(std::string(1, c)), ++at;
        else
        {
          size_t end = at;
          while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '.' || text[end] == '-' || text[end] == '+'))
            ++end;
          if (end == at)
            return false;
          tokens.push_back(text.substr(at, end - at));
          at = end;
        }
      }
      // expression := term ((AND | OR) term)*; term := '(' expression ')' | identifier [WITH identifier]
      size_t i = 0;
      auto identifier = [&](const std::string& t) { return t != "AND" && t != "OR" && t != "WITH" && t != "(" && t != ")"; };
      std::function<bool(int)> expression = [&](int depth) -> bool
      {
        for (;;)
        {
          if (i >= tokens.size() || depth > 32)
            return false;
          if (tokens[i] == "(")
          {
            ++i;
            if (!expression(depth + 1) || i >= tokens.size() || tokens[i] != ")")
              return false;
            ++i;
          }
          else
          {
            if (!identifier(tokens[i]))
              return false;
            ++i;
            if (i < tokens.size() && tokens[i] == "WITH")
            {
              if (++i >= tokens.size() || !identifier(tokens[i]))
                return false;
              ++i;
            }
          }
          if (i < tokens.size() && (tokens[i] == "AND" || tokens[i] == "OR"))
          {
            ++i;
            continue;
          }
          return true;
        }
      };
      return expression(0) && i == tokens.size();
    }

    std::string utcNow(const char* format)
    {
      std::time_t now = std::time(nullptr);
      std::tm utc{};
#ifdef _WIN32
      gmtime_s(&utc, &now);
#else
      gmtime_r(&now, &utc);
#endif
      char buffer[64];
      strftime(buffer, sizeof buffer, format, &utc);
      return buffer;
    }

    // The text a release's signature is over (kppnet/registry/layout.md, ".sig"): its name, version, revision
    // and tree hash, a line each after the format's.
    std::string signedText(const KppLibrary& l, long revision, const std::string& tree)
    {
      return "kpp release 1\nname " + l.name + "\nversion " + l.version + "\nrevision " + std::to_string(revision) + "\ntree " + tree + "\n";
    }

    // An option's default as the index keeps it: a bool's and an int's as JSON's, a string's as text.
    Json optionDefault(const Option& o)
    {
      if (o.type == "bool")
        return Json(o.defaultValue == "true");
      if (o.type == "int")
        return Json(strtoll(o.defaultValue.c_str(), nullptr, 0));
      return Json(o.defaultValue);
    }

    int fail(const std::string& message)
    {
      fprintf(stderr, "error: kpp publish: %s\n", message.c_str());
      return 1;
    }

    // The code the registry mailed the publisher of the release of the library name that it keeps back, sent to the
    // publish URL's /confirm until the registry takes it: asked for on a terminal, again after a wrong one (the registry
    // allows five), and Enter alone leaves the release waiting (the code works on the page the mail links to for as long
    // as the registry keeps it); else one line of stdin.
    int confirmRelease(const std::string& publishUrl, const std::string& where, const std::string& name, const fs::path& work)
    {
      bool asking = interactiveInput();
      std::error_code ec;
      fs::create_directories(work, ec);
      for (;;)
      {
        std::string code = asking ? ask(("kpp: the code from the mail for " + name + " (Enter: none now): ").c_str()) : ask("");
        if (code.empty())
        {
          if (!asking)
            return fail("kpp publish --confirm reads the code from the mail on stdin, and there is none");
          printf("kpp: %s waits for its code: type it on the page the mail links to, or kpp publish --confirm %s --registry %s\n", name.c_str(),
                 name.c_str(), where.c_str());
          return 0;
        }
        int status = 0;
        std::string answer, error;
        if (!postFields(publishUrl + "/confirm", work, {{"name", name}, {"code", code}}, status, answer, error))
          return fail(error);
        while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r'))
          answer.pop_back();
        if (answer.rfind("error: ", 0) == 0)
          answer = answer.substr(7);
        if (status == 200)
        {
          printf("kpp: %s: %s\n", where.c_str(), answer.c_str());
          return 0;
        }
        if (status != 403 || !asking)
          return fail(publishUrl + "/confirm refused the code for " + name + " (HTTP " + std::to_string(status) + "): " + answer);
        printf("kpp: %s\n", answer.c_str());
      }
    }
  }

  // OpenSSH's ssh-keygen, which signs a release: on PATH, else Windows' own (System32\OpenSSH).
  fs::path sshKeygen()
  {
    fs::path found = host::findOnPath("ssh-keygen");
#ifdef _WIN32
    std::error_code ec;
    if (const char* windows = getenv("SystemRoot"); found.empty() && windows &&
                                                     fs::is_regular_file(fs::path(windows) / "System32" / "OpenSSH" / "ssh-keygen.exe", ec))
      found = fs::path(windows) / "System32" / "OpenSSH" / "ssh-keygen.exe";
#endif
    return found;
  }

  // The maintainer's key: --key, else KPP_PUBLISH_KEY, else ~/.ssh/id_ed25519.
  fs::path signingKey(const std::string& given)
  {
    if (!given.empty())
      return fs::absolute(given);
    if (const char* key = getenv("KPP_PUBLISH_KEY"); key && *key)
      return fs::absolute(key);
#ifdef _WIN32
    const char* home = getenv("USERPROFILE");
#else
    const char* home = getenv("HOME");
#endif
    return home ? fs::path(home) / ".ssh" / "id_ed25519" : fs::path();
  }

  bool registryPublishUrl(const std::string& registry, const fs::path& work, std::string& publishUrl, std::string& error)
  {
    fs::path config = work / "registry" / "config.json";
    int status = 0;
    std::string text;
    if (!download(registry + "index/config.json", config, status, error))
    {
      error += status == 404 ? " (it is no registry: it has no index/config.json)" : "";
      return false;
    }
    readBytes(config, text);
    JsonParser parser{text};
    Json c = parser.value();
    if (!parser.ok || c["format"].kind != Json::Number || c["format"].integer() != 1)
    {
      error = registry + "index/config.json: the registry's format is not 1, the one this kpp writes (kppnet/registry/layout.md)";
      return false;
    }
    publishUrl = c["publish"].text;
    if (!httpsUrl(publishUrl))
    {
      error = registry + " takes no releases: its index/config.json names no publish URL (kppnet/registry/layout.md)";
      return false;
    }
    return true;
  }

  // kpp publish [NAME] (--registry URL | --store DIR [--registry URL|DIR]) [--key FILE] [--breaking] [--locked]
  // [--no-server]: the library this project is (NAME when it declares several) built, its tests run, then its release
  // packed, signed and sent to the registry at URL (to the publish URL its index/config.json names), or written into
  // the store at DIR. --registry and --locked are also a build's, for the libraries the library uses. A registry that
  // keeps the release back until its publisher's emailed code confirms it says so (kpp-publish: pending), and kpp asks
  // for the code; kpp publish [NAME] --confirm --registry URL sends the code for a release that waits.
  int publishLibrary(const fs::path& root, const fs::path& from, int argc, char** argv)
  {
    std::string storeArgument, keyArgument, named;
    bool breaking = false, confirming = false;
    Request request;
    request.writeLock = true;
    for (int i = 2; i < argc; ++i)
    {
      std::string arg = argv[i];
      if (arg == "--registry" && i + 1 < argc)
      {
        if (!registryArgument(from, argv[++i], request.registry))
          return 2;
      }
      else if ((arg == "--store" || arg == "--key") && i + 1 < argc)
        (arg == "--store" ? storeArgument : keyArgument) = (from / argv[++i]).lexically_normal().string();
      else if (arg == "--breaking")
        breaking = true;
      else if (arg == "--confirm")
        confirming = true;
      else if (arg == "--locked")
        request.locked = true;
      else if (arg == "--no-server")
        request.server = false;
      else if (arg.empty() || arg[0] == '-' || !named.empty())
      {
        fprintf(stderr, "error: kpp publish [NAME] (--registry URL | --store DIR [--registry URL|DIR]) [--key FILE] [--breaking] [--locked] "
                        "[--no-server], or kpp publish [NAME] --confirm --registry URL: %s is not one of its arguments%s\n", arg.c_str(),
                arg == "--store" || arg == "--key" || arg == "--registry" ? " (it needs a value)" : "");
        return 2;
      }
      else
        named = arg;
    }
    fs::path work = root / "build" / "kpp" / "publish";
    // The code for a release the registry keeps back: the library's name, the registry's publish URL, the code.
    if (confirming)
    {
      if (!storeArgument.empty() || !keyArgument.empty() || breaking || !httpsUrl(request.registry))
        return fail("kpp publish [NAME] --confirm --registry https://... sends the code from the registry's mail for the release of the library "
                    "that waits: it takes no --store, --key or --breaking");
      std::string name = named, publishUrl, error;
      if (name.empty())
      {
        if (!UserSettings().load(root))
          return 1;
        Description d;
        if (!describe(root, request, d))
          return 1;
        if (d.libraries.size() != 1)
          return fail((root / "build.kpp").string() + (d.libraries.empty() ? " declares no library" : " declares several libraries: name the one"));
        name = d.libraries[0].name;
      }
      if (!registryPublishUrl(request.registry, work, publishUrl, error))
        return fail(error);
      return confirmRelease(publishUrl, request.registry, name, work);
    }
    // Sent to a registry over HTTPS (--registry URL), or written into a store in a directory (--store DIR).
    bool service = storeArgument.empty() && httpsUrl(request.registry);
    if (storeArgument.empty() && !service)
      return fail("it sends the release to a registry over HTTPS, --registry https://... (its index/config.json names where), or writes it into a "
                  "store in a directory, --store DIR, which kpp reads with --registry DIR");
    fs::path store = fs::path(storeArgument);
    std::string where = service ? request.registry : store.string();
    if (!UserSettings().load(root))
      return 1;
    Description d;
    if (!describe(root, request, d) || !resolveUses(root, request, d))
      return 1;
    const KppLibrary* library = nullptr;
    std::string declared;
    for (const KppLibrary& l : d.libraries)
    {
      declared += (declared.empty() ? "" : ", ") + l.name;
      if (named.empty() ? d.libraries.size() == 1 : l.name == named)
        library = &l;
    }
    if (!library)
      return fail(d.libraries.empty()  ? (root / "build.kpp").string() + " declares no library (project.library(NAME))"
                  : named.empty()      ? (root / "build.kpp").string() + " declares the libraries " + declared + ": name the one to publish"
                                       : (root / "build.kpp").string() + " declares no library " + named + " (it declares " + declared + ")");
    const KppLibrary& l = *library;
    std::string file = (root / "build.kpp").string();

    // What needs no build: the name, the version and revision, the licence, the page's and a port's fields, the uses.
    if (!registryName(l.name))
      return fail(file + ": the library " + l.name + " cannot be published under its name: a registry name is lowercase letters, digits and _, "
                  "starting with a letter, 2 to 48 characters (stb_image, sdl3_mixer), since it is the library's scope qualifier");
    std::vector<unsigned long> numbers;
    if (!versionNumbers(l.version, numbers) || std::count(l.version.begin(), l.version.end(), '.') != 2)
      return fail(file + ": the library " + l.name + " has version \"" + l.version + "\": a release's version is major.minor.patch (1.3.2)");
    char* end = nullptr;
    long revision = l.revision.empty() ? 0 : strtol(l.revision.c_str(), &end, 10);
    if (!l.revision.empty() && (*end || revision < 0))
      return fail(file + ": the library " + l.name + " has revision " + l.revision + ": a revision is 0 or more");
    if (l.license.empty() || !spdxExpression(l.license))
      return fail(file + ": the library " + l.name + (l.license.empty() ? " has no license" : " has license \"" + l.license + "\"") +
                  ": a release's license is an SPDX expression (MIT, Zlib AND Apache-2.0 WITH LLVM-exception)");
    std::vector<unsigned long> kpp;
    if (!l.minimumKpp.empty() && !versionNumbers(l.minimumKpp, kpp))
      return fail(file + ": the library " + l.name + " has minimumKpp \"" + l.minimumKpp + "\", not major.minor.patch");
    for (const std::string* url : {&l.homepage, &l.repository, &l.upstream.url})
      if (!url->empty() && url->rfind("https://", 0) != 0)
        return fail(file + ": the library " + l.name + " gives " + *url + ", and its homepage, repository and upstream URL are https:// URLs");
    const KppLibrary::Upstream& u = l.upstream;
    bool upstream = !u.name.empty() || !u.version.empty() || !u.url.empty() || !u.sha256.empty();
    if (upstream && (u.name.empty() || u.version.empty() || u.url.empty() || u.sha256.size() != 64 ||
                     u.sha256.find_first_not_of("0123456789abcdef") != std::string::npos))
      return fail(file + ": the library " + l.name + "'s upstream(NAME, VERSION, URL, SHA256) needs all four, the SHA-256 of upstream's archive as 64 "
                  "lowercase hex digits");
    if (!l.converter.empty() && !versionNumbers(l.converter, kpp))
      return fail(file + ": the library " + l.name + " has converter \"" + l.converter + "\": the kpp version whose converter wrote it, major.minor.patch");
    for (const std::string& line : {l.summary, l.homepage, l.repository})
      if (line.find('\n') != std::string::npos)
        return fail(file + ": the library " + l.name + "'s summary, homepage and repository are one line each");
    for (const Use& use : l.uses)
      if (!use.path.empty())
        return fail(file + ": the library " + l.name + " uses " + use.name + " by local(\"" + use.path + "\"), which its users do not have: a "
                    "published library names a registry library, use(\"" + use.name + "\", \"MINIMUM\")");

    // The store's index of the library: its last release comes before this one. A registry over HTTPS: its
    // config.json, which names where releases go, and the library's index, downloaded (a 404: no release yet).
    fs::path indexPath = store / "index" / (l.name + ".json");
    std::string publishUrl;
    Json index = Json::object();
    std::error_code ec;
    if (service)
    {
      indexPath = work / "registry" / (l.name + ".json");
      fs::remove(indexPath, ec);
      int status = 0;
      std::string error;
      if (!registryPublishUrl(where, work, publishUrl, error))
        return fail(error);
      if (!download(where + "index/" + l.name + ".json", indexPath, status, error) && status != 404)
        return fail(error);
    }
    if (fs::exists(indexPath, ec))
    {
      std::string text;
      readBytes(indexPath, text);
      JsonParser parser{text};
      index = parser.value();
      if (!parser.ok || index.kind != Json::Object || index["releases"].kind != Json::Array)
        return fail((service ? where + "index/" + l.name + ".json" : indexPath.string()) + " is not a library's index (kppnet/registry/layout.md)");
    }
    else
      index.set("name", l.name).set("releases", Json::array());
    ReleaseNumber ordered{numbers, revision};
    const Json* previous = nullptr; // the last revision of this version
    for (const Json& r : index["releases"].items)
    {
      ReleaseNumber other;
      versionNumbers(r["version"].text, other.numbers);
      other.revision = long(r["revision"].integer());
      std::string shown = r["version"].text + "#" + std::to_string(other.revision);
      if (!(other < ordered))
        return fail(where + " has " + l.name + " " + shown + ", and a release comes after the last one: " + l.version + "#" +
                    std::to_string(revision) + " " + (ordered < other ? "is older" : "is published") +
                    " (a new revision is revision(N) in build.kpp, a new version its version)");
      if (other.numbers == numbers)
        previous = &r;
    }
    // A revision adds and does not take away (library-registry.md, "The package revision"): every option of the
    // version's last revision is still there, of the same type, unless --breaking says a kpp change forced it.
    std::vector<std::string> broken;
    if (previous)
      for (const Json& o : (*previous)["options"].items)
      {
        auto same = std::find_if(l.options.begin(), l.options.end(), [&](const Option& mine) { return mine.name == o["name"].text; });
        if (same == l.options.end())
          broken.push_back("the option " + o["name"].text + " is gone");
        else if (same->type != o["type"].text)
          broken.push_back("the option " + o["name"].text + " was " + o["type"].text + " and is " + same->type);
      }
    if (!broken.empty() && !breaking)
    {
      std::string list;
      for (const std::string& b : broken)
        list += (list.empty() ? "" : "; ") + b;
      return fail(l.name + " " + l.version + "#" + std::to_string(revision) + " takes away what its revision " +
                  std::to_string((*previous)["revision"].integer()) + " has: " + list +
                  ". A revision adds and does not break; --breaking publishes it when a kpp language change forced it");
    }

    // The key, and ssh-keygen to sign with it, before anything is built.
    fs::path keygen = sshKeygen(), key = signingKey(keyArgument);
    if (keygen.empty())
      return fail("it signs the release with OpenSSH's ssh-keygen, which is not on PATH");
    if (key.empty() || !fs::is_regular_file(key, ec))
      return fail("it signs the release with your SSH key (Ed25519), and " + (key.empty() ? std::string("there is none") : key.string() + " is not there") +
                  ": --key FILE, or KPP_PUBLISH_KEY, or ~/.ssh/id_ed25519");
    fs::create_directories(work, ec);
    std::string why, fingerprint;
    {
      fs::path listed = work / "key.txt";
      fs::remove(listed, ec);
      host::Run how;
      how.appendTo = listed;
      int code = host::run(keygen.string(), {"-l", "-f", key.string()}, how, why);
      std::string text;
      readBytes(listed, text);
      // "256 SHA256:... comment (ED25519)"
      size_t first = text.find(' '), second = first == std::string::npos ? first : text.find(' ', first + 1);
      if (code != 0 || second == std::string::npos)
        return fail("ssh-keygen -l -f " + key.string() + " did not read the key (exit " + std::to_string(code) + "): " + why + text);
      fingerprint = text.substr(first + 1, second - first - 1);
      std::string type = text.substr(text.rfind('(') == std::string::npos ? text.size() : text.rfind('('));
      if (type.rfind("(ED25519", 0) != 0)
        return fail(key.string() + " is a " + type.substr(0, type.find(')') + 1) + " key, and kpp.net takes Ed25519 keys (ssh-keygen -t ed25519, or "
                    "ed25519-sk for a hardware key)");
    }

    // Its files, their manifest and tree hash, and its archive.
    ReleaseFiles collected(root, l);
    std::string error;
    if (!collected.add("build.kpp", "build.kpp", error))
      return fail(error);
    for (const std::string& r : l.roots)
      if (!collected.add(r, "its root", error))
        return fail(file + ": " + error);
    for (const std::string& r : l.releasePaths)
      if (!collected.add(r, "its release path", error))
        return fail(file + ": " + error);
    for (const std::string& c : l.cIncludes) // (every platform's)
      if (!collected.add(entryPath(c), "its C include directory", error))
        return fail(file + ": " + error);
    bool licence = false;
    for (fs::directory_iterator it(root, ec), last; !ec && it != last; it.increment(ec))
    {
      std::string name = utf8Path(it->path().filename());
      if (name[0] != '.' && topDocument(name) && it->symlink_status(ec).type() == fs::file_type::regular)
      {
        licence = licence || licenceText(name);
        if (!collected.add(name, "its readme or licence", error))
          return fail(error);
      }
    }
    if (!licence)
      return fail("a release holds the library's licence text, and " + root.string() + " has no LICENSE, LICENCE or COPYING file at its top");
    std::vector<ReleaseFile> files;
    if (!collected.finish(files, error))
      return fail(error);
    size_t total = 0;
    for (const ReleaseFile& f : files)
      total += f.content.size();
    if (total > (size_t(64) << 20) || files.size() > 65535)
      return fail("the release holds " + std::to_string(files.size()) + " files of " + std::to_string(total) +
                  " bytes, over a release's limit of 65535 files and 64 MiB");
    // Its tests, in the debug configuration (its build\ is no part of the release).
    const Configuration* debug = findConfiguration(d, "debug");
    if (!debug)
      return fail(file + " has no debug configuration to test the library in");
    if (runTests(root, d, *debug, {l.name}, request) != 0)
      return fail("the tests of " + l.name + " failed (above): a library is published with its tests passing");
    std::string manifest = manifestOf(files), tree = treeHashOf(manifest);
    std::string hex = tree.substr(strlen("sha256-tree:")), zip = zipOf(files);
    files.clear();

    // The signature (ssh-keygen -Y sign, OpenSSH's format), over the name, version, revision and tree hash.
    fs::path message = work / (l.name + "-" + l.version + "-" + std::to_string(revision) + ".release"), signature = message;
    signature += ".sig";
    fs::remove(signature, ec);
    if (!writeBytes(message, signedText(l, revision, tree), error))
      return fail(error);
    printf("kpp: signing %s %s#%ld with %s (%s)\n", l.name.c_str(), l.version.c_str(), revision, key.string().c_str(), fingerprint.c_str());
    fflush(stdout);
    host::Run signing;
    int code = host::run(keygen.string(), {"-Y", "sign", "-f", key.string(), "-n", "kpp-release", message.string()}, signing, why);
    std::string sig;
    if (code != 0 || !readBytes(signature, sig) || sig.find("-----BEGIN SSH SIGNATURE-----") == std::string::npos)
      return fail("ssh-keygen -Y sign did not sign " + message.string() + " (exit " + std::to_string(code) + ")" + (why.empty() ? "" : ": " + why));

    // The release's fields that its build.kpp gives, in the index entry's order (kppnet/registry/layout.md).
    Json described = Json::object();
    described.set("kpp", l.minimumKpp.empty() ? Json() : Json(l.minimumKpp)).set("license", l.license);
    if (!l.platforms.empty())
    {
      Json targets = Json::array();
      for (const std::string& p : l.platforms)
        targets.push(p);
      described.set("targets", targets);
    }
    described.set("unscoped", l.unscoped);
    Json dependencies = Json::array();
    for (const Use& use : l.uses)
    {
      Json dependency = Json::object();
      dependency.set("name", use.name);
      if (!use.minimum.empty())
        dependency.set("min", use.minimum);
      dependencies.push(dependency);
    }
    described.set("dependencies", dependencies);
    Json options = Json::array();
    for (const Option& o : l.options)
    {
      Json option = Json::object();
      option.set("name", o.name).set("type", o.type);
      if (o.required)
        option.set("required", true);
      else
        option.set("default", optionDefault(o));
      if (!o.allowed.empty())
      {
        Json values = Json::array();
        for (const std::string& v : o.allowed)
          values.push(v);
        option.set("values", values);
      }
      option.set("description", o.description);
      options.push(option);
    }
    described.set("options", options);
    for (const auto& [field, value] : {std::pair<const char*, const std::string*>{"summary", &l.summary}, {"homepage", &l.homepage},
                                       {"repository", &l.repository}})
      if (!value->empty())
        described.set(field, *value);
    if (!l.authors.empty())
    {
      Json authors = Json::array();
      for (const std::string& a : l.authors)
        authors.push(a);
      described.set("authors", authors);
    }
    if (upstream)
    {
      Json origin = Json::object();
      origin.set("name", u.name).set("version", u.version).set("url", u.url).set("sha256", u.sha256);
      described.set("upstream", origin);
    }
    if (!l.converter.empty())
      described.set("converter", l.converter);
    if (!broken.empty())
      described.set("breaking", true);

    if (service)
    {
      // To the registry, in one request: the release's fields as JSON (its index entry's but what the registry adds),
      // its archive and its signature. The registry checks them as above, and the signature against the library's
      // maintainers, and writes them into its store.
      Json release = Json::object();
      release.set("name", l.name).set("version", l.version).set("revision", revision).set("tree", tree);
      for (auto& [field, value] : described.members)
        release.set(field, value);
      std::string text, archiveName = l.name + "-" + l.version + "-" + std::to_string(revision) + ".zip";
      writeJson(release, text, true);
      if (!writeBytes(work / "release.json", text + "\n", error) || !writeBytes(work / archiveName, zip, error))
        return fail(error);
      printf("kpp: sending %s %s#%ld (%s) to %s\n", l.name.c_str(), l.version.c_str(), revision, tree.c_str(), publishUrl.c_str());
      fflush(stdout);
      int status = 0;
      std::string answer, headers;
      bool answered = postForm(publishUrl, work, {{"release", "release.json"}, {"archive", archiveName}, {"signature", utf8Path(signature.filename())}},
                               status, answer, error, &headers);
      while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r'))
        answer.pop_back();
      if (!answered)
        return fail(error);
      if (status != 200)
        return fail(publishUrl + " refused " + l.name + " " + l.version + "#" + std::to_string(revision) + " (HTTP " + std::to_string(status) +
                    "): " + (answer.rfind("error: ", 0) == 0 ? answer.substr(7) : answer));
      printf("kpp: %s: %s\n", where.c_str(), answer.c_str());
      fflush(stdout);
      // Kept back until the code the registry mailed its publisher confirms it: asked for here when someone answers.
      if (headerValue(headers, "kpp-publish") != "pending" || !interactiveInput())
        return 0;
      return confirmRelease(publishUrl, where, l.name, work);
    }

    // Into the store: the archive, its manifest and the signature (write once: an archive already there is
    // the same files), then the index, then the log.
    fs::path archives = store / "archives" / hex.substr(0, 2);
    fs::path archive = archives / (hex + ".zip"), manifestFile = archives / (hex + ".manifest"), sigFile = archives / (hex + ".sig");
    std::string there;
    if (fs::exists(manifestFile, ec) && (!readBytes(manifestFile, there) || there != manifest))
      return fail(manifestFile.string() + " is there and is not this release's manifest: the store is damaged (tree_hash.py verify)");
    if (!fs::exists(archive, ec) && !writeBytes(archive, zip, error))
      return fail(error);
    if (!fs::exists(manifestFile, ec) && !writeBytes(manifestFile, manifest, error))
      return fail(error);
    if (!writeBytes(sigFile, sig, error))
      return fail(error);
    std::string archived;
    readBytes(archive, archived);
    std::string relative = "archives/" + hex.substr(0, 2) + "/" + hex;
    Json entry = Json::object();
    entry.set("version", l.version).set("revision", revision).set("tree", tree).set("archive", relative + ".zip");
    entry.set("archive_sha256", Sha256::of(archived)).set("size", archived.size());
    for (auto& [field, value] : described.members)
      entry.set(field, value);
    std::string published = utcNow("%Y-%m-%dT%H:%M:%SZ");
    entry.set("published", published).set("publisher", fingerprint).set("signature", relative + ".sig");
    entry.set("checks", Json::array()).set("yanked", Json());
    for (auto& [name, value] : index.members)
      if (name == "releases")
        value.push(entry);
    std::string indexText;
    writeJson(index, indexText);
    indexText += '\n';
    if (fs::path config = store / "index" / "config.json"; !fs::exists(config, ec))
      if (!writeBytes(config, "{\"format\": 1, \"hash\": \"sha256-tree\", \"archives\": \"archives/\"}\n", error))
        return fail(error);
    if (!writeBytes(indexPath, indexText, error))
      return fail(error);
    Json logged = Json::object();
    logged.set("time", published).set("action", "publish").set("name", l.name).set("version", l.version).set("revision", revision);
    logged.set("tree", tree).set("publisher", fingerprint);
    std::string line;
    writeJson(logged, line, true);
    fs::path log = store / "log" / (utcNow("%Y-%m") + ".jsonl");
    fs::create_directories(log.parent_path(), ec);
    FILE* appended = host::openFile(log, "ab");
    line += '\n';
    bool written = appended && fwrite(line.data(), 1, line.size(), appended) == line.size();
    if (appended)
      written = fclose(appended) == 0 && written;
    if (!written)
      return fail("cannot append to " + log.string());
    printf("kpp: published %s %s#%ld (%s) into %s\n", l.name.c_str(), l.version.c_str(), revision, tree.c_str(), store.string().c_str());
    return 0;
  }
}
