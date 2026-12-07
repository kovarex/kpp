// A project's copies of registry releases (docs/build.md, "build.lock and the copies"; kovarex, 2026-12-03: "people
// might want to change the libraries when they need to, and it shouldn't be a problem"): kpp vendor copies the
// release build.lock names into libraries/NAME and records the copy in build.lock, kpp diff shows a copy's changes
// against the release it came from, as a patch for the library's maintainers, and kpp update moves the libraries to
// their newest releases, carrying a copy's changes over by a three-way merge.
#include "Project/Internal.hpp"
#include <optional>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace projects
{
  namespace
  {
    // The names, --registry URL|DIR (a directory relative to the one kpp started in) and the flags of kpp vendor's, kpp diff's and
    // kpp update's command line; false, the error printed, for anything else.
    bool copyArguments(const char* command, const fs::path& from, int argc, char** argv, std::vector<std::string>& names,
                       Request& request, const std::vector<std::pair<std::string, bool*>>& flags = {})
    {
      for (int i = 2; i < argc; ++i)
      {
        std::string arg = argv[i];
        auto flag = std::find_if(flags.begin(), flags.end(), [&](const auto& f) { return f.first == arg; });
        if (flag != flags.end())
          *flag->second = true;
        else if (arg == "--registry")
        {
          if (i + 1 >= argc)
          {
            fprintf(stderr, "error: --registry needs a registry: an https:// URL, or the directory of a store (kpp publish --store writes "
                            "one)\n");
            return false;
          }
          if (!registryArgument(from, argv[++i], request.registry))
            return false;
        }
        else if (arg.empty() || arg[0] == '-')
        {
          std::string known = "--registry URL|DIR";
          for (const auto& f : flags)
            known += ", " + f.first;
          fprintf(stderr, "error: kpp %s takes the names of registry libraries and %s, not %s (docs/build.md, \"build.lock and the "
                          "copies\")\n", command, known.c_str(), arg.c_str());
          return false;
        }
        else
          names.push_back(arg);
      }
      return true;
    }

    // build.lock's lines; none when there is no build.lock. False, the error printed, when it is not build.lock's form.
    bool lockLines(const fs::path& file, std::vector<Locked>& lines)
    {
      std::error_code ec;
      std::string error;
      if (!fs::exists(file, ec) || readLock(file, lines, error))
        return true;
      fprintf(stderr, "%s\n", error.c_str());
      return false;
    }

    // A release's files from kpp's cache, checked against its tree hash (the cache is read-only, but a person can
    // still change it).
    bool releaseFiles(const Locked& release, const fs::path& directory, std::vector<ReleaseFile>& files)
    {
      std::string error;
      if (!filesOf(directory, files, error))
      {
        fprintf(stderr, "error: %s\n", error.c_str());
        return false;
      }
      if (treeHashOf(manifestOf(files)) == release.tree)
        return true;
      fprintf(stderr, "error: kpp's cache of releases has %s, whose files are not %s (%s): delete it, and kpp unpacks the release again\n",
              directory.string().c_str(), release.shown().c_str(), release.tree.c_str());
      return false;
    }

    // A directory written beside its place and moved there whole (Windows refuses the move while a virus scanner reads a
    // file just written in it: tried again for 5 s).
    bool moveInto(const fs::path& partial, const fs::path& directory, std::string& error)
    {
      std::error_code ec;
      for (int attempt = 0; attempt < 100; ++attempt)
      {
        fs::rename(partial, directory, ec);
        if (!ec)
          return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      error = "cannot move " + partial.string() + " to " + directory.string() + ": " + ec.message();
      return false;
    }

    bool binaryText(const std::string& text) { return text.find('\0') < 8000; }

    // Two texts as kpp diff compares them: a CR before LF is no change (in a text file).
    bool sameText(const std::string& a, const std::string& b)
    {
      if (a == b)
        return true;
      if (binaryText(a) || binaryText(b))
        return false;
      auto lf = [](const std::string& text)
      {
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i)
          if (text[i] != '\r' || i + 1 == text.size() || text[i + 1] != '\n')
            out += text[i];
        return out;
      };
      return lf(a) == lf(b);
    }

    // A release's or a copy's files by path, without what a copy leaves out of the library.
    std::map<std::string, std::string> byPath(std::vector<ReleaseFile>& files)
    {
      std::map<std::string, std::string> out;
      for (ReleaseFile& f : files)
        if (!copyLeaves(f.path))
          out.emplace(f.path, std::move(f.content));
      return out;
    }

    // What kpp update does to a copy: each file's new text, or none when it goes; how many files the project changed,
    // added or removed (its changes, carried over or with --overwrite dropped); and the conflicts, each "PATH: what".
    struct CopyUpdate
    {
      std::map<std::string, std::optional<std::string>> changes;
      size_t changed = 0;
      std::vector<std::string> conflicts;
    };

    // The copy (ours) moved from its release (base) to the new one (theirs), file by file: a file only one side changed
    // takes that side's, one both changed is merged (mergeLines), and a file one side removed and the other changed is
    // a conflict, the changed one kept. --overwrite makes the copy the new release.
    CopyUpdate mergeCopy(const std::map<std::string, std::string>& base, const std::map<std::string, std::string>& ours,
                         const std::map<std::string, std::string>& theirs, const MergeNames& names, bool overwrite)
    {
      CopyUpdate u;
      std::set<std::string> paths;
      for (const auto* files : {&base, &ours, &theirs})
        for (const auto& [path, content] : *files)
          paths.insert(path);
      auto in = [](const std::map<std::string, std::string>& files, const std::string& path)
      {
        auto f = files.find(path);
        return f == files.end() ? nullptr : &f->second;
      };
      for (const std::string& path : paths)
      {
        const std::string *b = in(base, path), *o = in(ours, path), *t = in(theirs, path);
        if ((o != nullptr) != (b != nullptr) || (o && b && !sameText(*o, *b)))
          ++u.changed; // (a file the project changed, added or removed)
        if (overwrite)
        {
          if (t && (!o || *o != *t))
            u.changes[path] = *t;
          else if (!t && o)
            u.changes[path] = std::nullopt;
          continue;
        }
        if (!o && !t)
          continue;
        if (!b && !o)
          u.changes[path] = *t; // new in the release
        else if (!b && (!t || sameText(*o, *t)))
          continue; // the project's own file, or one both added alike
        else if (!o)
        {
          if (!sameText(*t, *b))
          {
            u.changes[path] = *t;
            u.conflicts.push_back(path + ": the project removed it and the new release changes it, so the new release's is written");
          }
        }
        else if (!t)
        {
          if (sameText(*o, *b))
            u.changes[path] = std::nullopt;
          else
            u.conflicts.push_back(path + ": the new release removes it and the project changed it, so the project's is kept");
        }
        else if (b && sameText(*t, *b))
          continue; // the release did not change it: the copy's as it is
        else if ((b && binaryText(*b)) || binaryText(*o) || binaryText(*t))
        {
          if (b && *o == *b)
            u.changes[path] = *t;
          else
            u.conflicts.push_back(path + ": a binary file both changed, and the project's is kept");
        }
        else
        {
          MergedText merged = mergeLines(b ? *b : std::string(), *o, *t, names);
          if (merged.text != *o)
            u.changes[path] = merged.text;
          if (merged.conflicts)
            u.conflicts.push_back(path + ": " + std::to_string(merged.conflicts) + (merged.conflicts == 1 ? " conflict" : " conflicts") +
                                  ", marked in the file as git marks one");
        }
      }
      return u;
    }

    // The update written into the copy; a directory a file removed leaves empty goes too.
    bool applyUpdate(const fs::path& copy, const CopyUpdate& update, std::string& error)
    {
      std::error_code ec;
      for (const auto& [path, content] : update.changes)
      {
        fs::path file = copy / host::pathOfUtf8(path);
        if (content)
        {
          fs::create_directories(file.parent_path(), ec);
          if (!writeBytes(file, *content, error))
            return false;
          continue;
        }
        if (!fs::remove(file, ec) && ec)
        {
          error = "cannot remove " + file.string() + ": " + ec.message();
          return false;
        }
        for (fs::path d = file.parent_path(); d != copy && isInside(copy, d) && fs::is_empty(d, ec); d = d.parent_path())
          fs::remove(d, ec);
      }
      return true;
    }

    // What a library's new release changes of its licence and options (library-registry.md: "kpp update prints the
    // options that the new versions add, remove or change"), each a line of what, and the libraries it uses. False, the
    // error printed, when a release's build.kpp does not describe it.
    bool releaseChanges(const fs::path& root, const Locked& from, const fs::path& fromDirectory, const Locked& to, const fs::path& toDirectory,
                        std::vector<std::string>& what, std::vector<Use>& uses)
    {
      Request serverless;
      serverless.server = false;
      Description before, after;
      auto cache = [&](const Locked& l) { return root / "build" / "kpp" / "update" / (l.name + "-" + l.version + "-" + l.tree.substr(12, 8)); };
      if (!describe(fromDirectory, serverless, before, cache(from)) || !describe(toDirectory, serverless, after, cache(to)))
        return false;
      auto library = [&](const Description& d) -> const KppLibrary*
      {
        for (const KppLibrary& l : d.libraries)
          if (l.name == from.name)
            return &l;
        return nullptr;
      };
      const KppLibrary *a = library(before), *b = library(after);
      if (!a || !b)
      {
        fprintf(stderr, "error: %s declares no library %s\n", ((a ? toDirectory : fromDirectory) / "build.kpp").string().c_str(), from.name.c_str());
        return false;
      }
      uses = b->uses;
      if (a->license != b->license)
        what.push_back("its licence is " + b->license + ", not " + a->license);
      auto shownOption = [](const Option& o)
      {
        std::string text = o.type + (o.required ? ", required" : ", default " + o.defaultValue);
        for (size_t i = 0; i < o.allowed.size(); ++i)
          text += (i ? ", " : "; one of ") + o.allowed[i];
        return text;
      };
      for (const Option& o : b->options)
      {
        auto old = std::find_if(a->options.begin(), a->options.end(), [&](const Option& x) { return x.name == o.name; });
        if (old == a->options.end())
          what.push_back("the option " + o.name + " is new (" + shownOption(o) + ")");
        else if (shownOption(*old) != shownOption(o))
          what.push_back("the option " + o.name + " is " + shownOption(o) + ", not " + shownOption(*old));
      }
      for (const Option& o : a->options)
        if (std::none_of(b->options.begin(), b->options.end(), [&](const Option& x) { return x.name == o.name; }))
          what.push_back("the option " + o.name + " is gone");
      return true;
    }
  }

  int vendorLibraries(const fs::path& root, const fs::path& from, int argc, char** argv)
  {
    Request request;
    request.server = false;
    request.writeLock = true;
    std::vector<std::string> names;
    if (!copyArguments("vendor", from, argc, argv, names, request))
      return 2;
    // build.lock as a build has it first: the releases the project's use() lines choose now.
    Description d;
    if (!describe(root, request, d) || !resolveUses(root, request, d))
      return 1;
    fs::path file = root / "build.lock";
    std::vector<Locked> lines;
    if (!lockLines(file, lines))
      return 1;
    std::vector<size_t> copied; // indexes into lines
    std::error_code ec;
    for (size_t i = 0; i < lines.size() && names.empty(); ++i)
      if (lines[i].copy.empty())
        copied.push_back(i);
    if (names.empty() && copied.empty())
    {
      printf(lines.empty() ? "kpp: the project uses no registry library, so there is nothing to copy\n"
                           : "kpp: the project keeps a copy of every registry library it uses already\n");
      return 0;
    }
    for (const std::string& name : names)
    {
      auto l = std::find_if(lines.begin(), lines.end(), [&](const Locked& x) { return x.name == name; });
      if (l == lines.end())
      {
        if (fs::is_regular_file(root / "libraries" / name / "build.kpp", ec))
          fprintf(stderr, "error: libraries/%s is the project's own library, not a copy of a release: build.lock has no line for it\n", name.c_str());
        else
          fprintf(stderr, "error: the project uses no registry library %s (build.lock has no line for it): kpp vendor copies the releases "
                          "build.lock names\n", name.c_str());
        return 1;
      }
      if (!l->copy.empty())
        printf("kpp: the project keeps %s in %s already\n", l->shown().c_str(), l->copy.c_str());
      else if (std::find(copied.begin(), copied.end(), size_t(l - lines.begin())) == copied.end())
        copied.push_back(size_t(l - lines.begin()));
    }
    Registry registry(root, request);
    if (!registry.load())
      return 1;
    for (size_t i : copied)
    {
      Locked& l = lines[i];
      fs::path there = root / "libraries" / l.name, release;
      std::vector<ReleaseFile> files;
      if (!registry.obtain(l, file.string(), there, release) || !releaseFiles(l, release, files))
        return 1;
      // (an empty directory left by hand is taken; anything else in the way is the project's to move)
      if (fs::exists(there, ec) && (!fs::is_directory(there, ec) || !fs::is_empty(there, ec) || !fs::remove(there, ec)))
      {
        fprintf(stderr, "error: %s is there already: move it away, and kpp vendor copies %s there\n", there.string().c_str(), l.shown().c_str());
        return 1;
      }
      fs::path partial = root / "libraries" / ("." + l.name + ".partial-" + std::to_string(host::processId()));
      std::string error;
      fs::remove_all(partial, ec);
      if (!writeFiles(partial, files, false, error) || !moveInto(partial, there, error))
      {
        fprintf(stderr, "error: %s\n", error.c_str());
        fs::remove_all(partial, ec);
        return 1;
      }
      // build.lock written after each copy, so that it records every copy there is.
      l.copy = "libraries/" + l.name;
      if (!writeBytes(file, lockText(lines), error))
      {
        fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
      }
      printf("kpp: copied %s into libraries/%s (%zu files), and build.lock records the copy\n", l.shown().c_str(), l.name.c_str(), files.size());
    }
    return 0;
  }

  int diffLibraries(const fs::path& root, const fs::path& from, int argc, char** argv)
  {
    Request request;
    request.server = false;
    std::vector<std::string> names;
    if (!copyArguments("diff", from, argc, argv, names, request))
      return 2;
    if (names.size() != 1)
    {
      fprintf(stderr, "error: kpp diff NAME shows the changes of the project's copy libraries/NAME against the release it came from\n");
      return 2;
    }
    const std::string& name = names[0];
    fs::path file = root / "build.lock";
    std::vector<Locked> lines;
    if (!lockLines(file, lines))
      return 1;
    auto l = std::find_if(lines.begin(), lines.end(), [&](const Locked& x) { return x.name == name; });
    std::error_code ec;
    if (l == lines.end())
    {
      fprintf(stderr, "error: build.lock has no line for %s: kpp diff shows the changes of a copy of a registry library against its release, "
                      "and the project keeps none of %s\n", name.c_str(), name.c_str());
      return 1;
    }
    if (l->copy.empty())
    {
      fprintf(stderr, "error: the project takes %s from the registry as it is, and keeps no copy of it (kpp vendor %s makes one)\n",
              l->shown().c_str(), name.c_str());
      return 1;
    }
    fs::path there = root / host::pathOfUtf8(l->copy), release;
    if (!fs::is_directory(there, ec))
    {
      fprintf(stderr, "error: %s, the copy of %s that build.lock records, is not there\n", there.string().c_str(), l->shown().c_str());
      return 1;
    }
    Registry registry(root, request);
    std::vector<ReleaseFile> before, after, unfiltered;
    std::string error;
    if (!registry.load() || !registry.obtain(*l, file.string(), there, release) || !releaseFiles(*l, release, unfiltered))
      return 1;
    if (!filesOf(there, after, error, copyLeaves))
    {
      fprintf(stderr, "error: %s\n", error.c_str());
      return 1;
    }
    // What a copy leaves out of the library is left out of the release too (a release written by hand may have it).
    for (ReleaseFile& f : unfiltered)
      if (!copyLeaves(f.path))
        before.push_back(std::move(f));
    std::string text;
    for (size_t i = 0, j = 0; i < before.size() || j < after.size();)
    {
      if (j == after.size() || (i < before.size() && before[i].path < after[j].path))
      {
        text += unifiedDiff(before[i].path, &before[i].content, nullptr);
        ++i;
      }
      else if (i == before.size() || after[j].path < before[i].path)
      {
        text += unifiedDiff(after[j].path, nullptr, &after[j].content);
        ++j;
      }
      else
      {
        text += unifiedDiff(after[j].path, &before[i].content, &after[j].content);
        ++i, ++j;
      }
    }
    if (text.empty())
    {
      fprintf(stderr, "kpp: %s is %s as released\n", l->copy.c_str(), l->shown().c_str());
      return 0;
    }
#ifdef _WIN32
    fflush(stdout);
    _setmode(_fileno(stdout), _O_BINARY); // (the patch's own line ends, never CRLF for LF)
#endif
    fwrite(text.data(), 1, text.size(), stdout);
    return 0;
  }
  int updateLibraries(const fs::path& root, const fs::path& from, int argc, char** argv)
  {
    Request request;
    request.server = false;
    request.writeLock = true;
    bool check = false, overwrite = false;
    std::vector<std::string> names;
    if (!copyArguments("update", from, argc, argv, names, request, {{"--check", &check}, {"--overwrite", &overwrite}}))
      return 2;
    if (check && overwrite)
    {
      fprintf(stderr, "error: kpp update --check reports and writes nothing, and --overwrite writes the new releases over the copies\n");
      return 2;
    }
    // build.lock as a build has it first; --check writes nothing, and reports what build.lock pins. A build that fails
    // (a use() that needs a later release than a copy is: what kpp update is for) leaves build.lock as it is.
    if (!check)
    {
      Description d;
      if (!describe(root, request, d) || !resolveUses(root, request, d))
        printf("kpp: the build's libraries do not resolve (above), so kpp update moves build.lock's releases as they are\n");
    }
    fs::path file = root / "build.lock";
    std::vector<Locked> lines;
    if (!lockLines(file, lines))
      return 1;
    std::vector<size_t> chosen;
    std::error_code ec;
    for (size_t i = 0; i < lines.size() && names.empty(); ++i)
      chosen.push_back(i);
    for (const std::string& name : names)
    {
      auto l = std::find_if(lines.begin(), lines.end(), [&](const Locked& x) { return x.name == name; });
      if (l == lines.end())
      {
        if (fs::is_regular_file(root / "libraries" / name / "build.kpp", ec))
          fprintf(stderr, "error: libraries/%s is the project's own library, not a copy of a release: build.lock has no line for it\n", name.c_str());
        else
          fprintf(stderr, "error: the project uses no registry library %s (build.lock has no line for it)\n", name.c_str());
        return 1;
      }
      chosen.push_back(size_t(l - lines.begin()));
    }
    if (chosen.empty())
    {
      printf("kpp: the project uses no registry library, so there is nothing to update\n");
      return 0;
    }
    // Each library's newest release within its major (docs/build.md, "build.lock and the copies": kpp update "moves each
    // library to its newest release within its major that this kpp can build").
    Registry registry(root, request);
    if (!registry.load())
      return 1;
    std::vector<std::pair<size_t, Locked>> moves; // a line of build.lock, its new release
    for (size_t i : chosen)
    {
      Locked to;
      std::string later;
      if (!registry.newest(lines[i], file.string(), to, later))
        return 1;
      std::vector<unsigned long> before, after;
      versionNumbers(lines[i].version, before);
      versionNumbers(to.version, after);
      if (ReleaseNumber{before, lines[i].revision} < ReleaseNumber{after, to.revision})
      {
        moves.push_back({i, to});
        if (check)
          printf("kpp: %s is out, and build.lock has %s#%ld\n", to.shown().c_str(), lines[i].version.c_str(), lines[i].revision);
      }
      else if (!names.empty())
        printf("kpp: %s is the newest release of %s %lu.x\n", lines[i].shown().c_str(), lines[i].name.c_str(), before[0]);
      if (!later.empty())
        printf("kpp: %s %s is out, a new major version: use(\"%s\", \"%s\") in build.kpp moves to it\n", lines[i].name.c_str(), later.c_str(),
               lines[i].name.c_str(), later.c_str());
    }
    if (moves.empty() && names.empty())
      printf("kpp: every registry library the project uses is at its newest release within its major version\n");
    if (check || moves.empty())
      return check && !moves.empty() ? 1 : 0;
    // First, writing nothing: each release fetched and described, each copy merged, and a new release's use() checked
    // against the copies (a build moves a release, never a copy).
    struct Planned
    {
      std::vector<std::string> what; // its licence and options that changed
      std::vector<Use> uses;         // the new release's
      CopyUpdate update;             // a copy's
    };
    std::vector<Planned> plans(moves.size());
    for (size_t p = 0; p < moves.size(); ++p)
    {
      Locked& line = lines[moves[p].first];
      const Locked& to = moves[p].second;
      fs::path old, fresh, copy = root / host::pathOfUtf8(line.copy);
      std::string error;
      if (!registry.obtain(line, file.string(), root / "libraries" / line.name, old) ||
          !registry.obtain(to, file.string(), root / "libraries" / line.name, fresh) ||
          !releaseChanges(root, line, old, to, fresh, plans[p].what, plans[p].uses))
        return 1;
      if (line.copy.empty())
        continue;
      std::vector<ReleaseFile> base, ours, theirs;
      if (!releaseFiles(line, old, base) || !releaseFiles(to, fresh, theirs))
        return 1;
      if (!filesOf(copy, ours, error, copyLeaves))
      {
        fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
      }
      plans[p].update = mergeCopy(byPath(base), byPath(ours), byPath(theirs), MergeNames{line.copy, line.shown(), to.shown()}, overwrite);
    }
    bool refused = false;
    for (size_t p = 0; p < moves.size(); ++p)
      for (const Use& use : plans[p].uses)
      {
        auto l = std::find_if(lines.begin(), lines.end(), [&](const Locked& x) { return x.name == use.name; });
        if (use.minimum.empty() || l == lines.end() || l->copy.empty())
          continue;
        auto moved = std::find_if(moves.begin(), moves.end(), [&](const auto& m) { return m.first == size_t(l - lines.begin()); });
        const Locked& copied = moved == moves.end() ? *l : moved->second;
        std::vector<unsigned long> have, need;
        if (versionNumbers(copied.version, have) && versionNumbers(use.minimum, need) && have < need)
        {
          fprintf(stderr, "error: %s uses %s %s or later, and the project's copy %s is %s: kpp update %s %s moves both, and nothing was "
                          "changed\n", moves[p].second.shown().c_str(), use.name.c_str(), use.minimum.c_str(), l->copy.c_str(), copied.shown().c_str(),
                  moves[p].second.name.c_str(), use.name.c_str());
          refused = true;
        }
      }
    if (refused)
      return 1;
    // Then the copies written and build.lock with them, a library at a time, so that it names the release each copy is.
    size_t conflicts = 0;
    for (size_t p = 0; p < moves.size(); ++p)
    {
      Locked& line = lines[moves[p].first];
      Locked to = moves[p].second;
      std::string report, error;
      if (!line.copy.empty())
      {
        const CopyUpdate& update = plans[p].update;
        if (!applyUpdate(root / host::pathOfUtf8(line.copy), update, error))
        {
          fprintf(stderr, "error: %s\n", error.c_str());
          return 1;
        }
        std::string files = std::to_string(update.changed) + (update.changed == 1 ? " file" : " files");
        report = "kpp: " + line.copy + " is " + to.shown() + " now" +
                 (overwrite ? (update.changed ? ", the project's changes to " + files + " dropped (--overwrite)" : "")
                            : update.changed ? ", with the project's changes to " + files : "") + "\n";
        for (const std::string& c : update.conflicts)
          report += "kpp: " + line.copy + "/" + c + "\n";
        conflicts += update.conflicts.size();
      }
      for (const std::string& w : plans[p].what)
        report += "kpp: " + to.shown() + ": " + w + "\n";
      printf("kpp: build.lock: moved %s from %s#%ld to %s#%ld (%s...)\n%s", line.name.c_str(), line.version.c_str(), line.revision,
             to.version.c_str(), to.revision, to.tree.substr(0, 24).c_str(), report.c_str());
      to.copy = line.copy;
      line = to;
      if (!writeBytes(file, lockText(lines), error))
      {
        fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
      }
    }
    if (conflicts)
    {
      printf("kpp: %zu %s to resolve in the copies (listed above; between git's markers ||||||| and ======= are the lines of the "
             "release each copy came from), then build\n", conflicts, conflicts == 1 ? "file" : "files");
      return 1;
    }
    // Then the resolution of a build: a new release that needs a later release of another library moves that one too.
    Description d;
    return describe(root, request, d) && resolveUses(root, request, d) ? 0 : 1;
  }
}
