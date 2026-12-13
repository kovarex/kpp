// The project files of an IDE: Visual Studio's solution and VS Code's (generate.cpp writes them).
// (Moved out of project.cpp on 2026-11-05 without a change.)
#include "Project/Internal.hpp"

namespace projects
{
  // Visual Studio's name of a configuration: its own with the first letter capital (Debug, Fastdebug).
  std::string visualStudioName(std::string name)
  {
    if (!name.empty() && name[0] >= 'a' && name[0] <= 'z')
      name[0] = char(name[0] - 'a' + 'A');
    return name;
  }

  // A segment of a solutionFile() pattern matches name: * any characters, ? one.
  static bool segmentMatches(const char* pattern, const char* name)
  {
    for (; *pattern; ++pattern, ++name)
    {
      if (*pattern == '*')
      {
        for (const char* rest = name;; ++rest)
        {
          if (segmentMatches(pattern + 1, rest))
            return true;
          if (!*rest)
            return false;
        }
      }
      if (!*name || (*pattern != '?' && *pattern != *name))
        return false;
    }
    return !*name;
  }

  // The files under directory that segments[i...] name; ** is any number of directories, none too (a symbolic
  // link or junction is not followed into).
  static void filesMatching(const fs::path& directory, const std::vector<std::string>& segments, size_t i,
                     std::vector<fs::path>& files)
  {
    const std::string& segment = segments[i];
    bool last = i + 1 == segments.size();
    std::error_code error;
    if (segment == "**")
    {
      filesMatching(directory, segments, i + 1, files);
      for (const fs::directory_entry& entry : fs::directory_iterator(directory, error))
        if (!entry.is_symlink(error) && entry.is_directory(error))
          filesMatching(entry.path(), segments, i, files);
      return;
    }
    if (segment.find_first_of("*?") == std::string::npos)
    {
      fs::path path = directory / segment;
      if (last && fs::is_regular_file(path, error))
        files.push_back(path);
      else if (!last && fs::is_directory(path, error))
        filesMatching(path, segments, i + 1, files);
      return;
    }
    for (const fs::directory_entry& entry : fs::directory_iterator(directory, error))
      if (segmentMatches(segment.c_str(), entry.path().filename().string().c_str()))
      {
        if (last && entry.is_regular_file(error))
          files.push_back(entry.path());
        else if (!last && entry.is_directory(error))
          filesMatching(entry.path(), segments, i + 1, files);
      }
  }

  // The files a solutionFile() pattern (absolute, with * and ? in its segments, ** for any directories) names,
  // sorted. A pattern that ends in ** names every file below.
  static std::vector<fs::path> filesMatching(const fs::path& pattern)
  {
    std::vector<std::string> segments;
    for (const fs::path& part : pattern.relative_path())
      if (!part.empty())
        segments.push_back(part.string());
    if (segments.empty())
      return {};
    if (segments.back() == "**")
      segments.push_back("*");
    std::vector<fs::path> files;
    filesMatching(pattern.root_path(), segments, 0, files);
    for (fs::path& file : files)
      file = file.lexically_normal();
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    return files;
  }

  // One project per target, one solution configuration per named configuration: building builds
  // that cell.
  int generate(const fs::path& root, const Description& d, const Request& request)
  {
    fs::path self = compilerPathForIde();
    std::vector<IdeTarget> targets;
    for (const std::string& name : targetNames(d))
    {
      IdeTarget target;
      target.name = name;
      bool first = true;
      for (const Configuration& configuration : d.configurations)
      {
        const Program* q = findCell(d, name, configuration.name);
        if (!q)
          continue;
        if (first)
        {
          for (const std::string& r : q->roots)
            target.roots.push_back(rooted(root, r));
          // A used library's files under Libraries\NAME (its roots' own names below that when it has
          // several), as the stdlib's are under Standard Library: each root's last directory alone
          // put gorating's src and every library's src into one folder (G, 2026-11-05).
          target.folders.resize(target.roots.size());
          for (const ProjectLibrary& l : q->kppLibraries)
          {
            for (const std::string& r : l.roots)
            {
              fs::path at = rooted(root, r).lexically_normal();
              std::string own = at.has_filename() ? at.filename().string() : at.parent_path().filename().string();
              target.roots.push_back(at);
              target.folders.push_back("Libraries\\" + l.name + (l.roots.size() > 1 ? "\\" + own : std::string()));
            }
            for (const std::string& e : l.excluded)
              target.excluded.push_back(rooted(root, e));
          }
          for (const std::string& e : q->excluded)
            target.excluded.push_back(rooted(root, e));
          first = false;
        }
        IdeConfiguration c;
        c.visualStudioName = visualStudioName(configuration.name);
        c.name = configuration.name;
        c.exe = exeOf(root, *q, request);
        // The IDE builds through kpp itself, so that an edit of build.kpp needs no new files.
        c.buildCommand = "cd /d " + quoteArg(root.string()) + " && " + quoteArg(self.string()) + " " + quoteArg(name) + " " +
                         quoteArg(configuration.name) + " --msvc-diagnostics";
        c.buildProgram = {self.string(), name, configuration.name, "--msvc-diagnostics"};
        c.buildDirectory = root;
        for (const auto& [setting, value] : request.settings)
        {
          c.buildCommand += " --set " + quoteArg(setting + "=" + value);
          c.buildProgram.push_back("--set");
          c.buildProgram.push_back(setting + "=" + value);
        }
        // --server-idle beside the files' option is the IDE's builds' too: their compile servers stay that long (0: each
        // exits once its build is done). (--no-server there is this command's own: its description runs no server.)
        std::vector<std::string> serverOptions;
        for (size_t i = 0; i + 1 < request.passed.size(); ++i)
          if (request.passed[i] == "--server-idle")
            serverOptions.insert(serverOptions.end(), {request.passed[i], request.passed[i + 1]});
        for (const std::string& option : serverOptions)
        {
          c.buildCommand += " " + option;
          c.buildProgram.push_back(option);
        }
        // (Rebuild: kpp's own --rebuild, the cell's kpp objects, incremental state and compile server gone
        // first, its C libraries' objects kept; Clean: that state gone alone, kpp's --clean)
        c.rebuildCommand = c.buildCommand + " --rebuild";
        c.cleanCommand = c.buildCommand + " --clean";
        Launch l = launchOf(root, *q, request);
        c.program = l.program;
        c.arguments = l.arguments;
        c.directory = l.directory;
        target.configurations.push_back(c);
      }
      targets.push_back(target);
    }
    // build.kpp itself, then Project::solutionFile's: a file that is not there is an error, not an item Visual
    // Studio shows as missing, and so is a pattern no file matches. Each file once, in the order named.
    std::vector<fs::path> solutionFiles;
    auto add = [&](const fs::path& path)
    {
      if (std::find(solutionFiles.begin(), solutionFiles.end(), path) == solutionFiles.end())
        solutionFiles.push_back(path);
    };
    if (fs::is_regular_file(root / "build.kpp"))
      add(fs::absolute(root / "build.kpp").lexically_normal());
    for (const std::string& file : d.solutionFiles)
    {
      fs::path path = fs::absolute(rooted(root, file)).lexically_normal();
      if (file.find_first_of("*?") == std::string::npos)
      {
        if (!fs::is_regular_file(path))
        {
          fprintf(stderr, "error: build.kpp's solutionFile(\"%s\"): %s is no file\n", file.c_str(), path.string().c_str());
          return 1;
        }
        add(path);
        continue;
      }
      std::vector<fs::path> matches = filesMatching(path);
      if (matches.empty())
      {
        fprintf(stderr, "error: build.kpp's solutionFile(\"%s\"): no file matches %s\n", file.c_str(), path.string().c_str());
        return 1;
      }
      for (const fs::path& match : matches)
        add(match);
    }
    fs::path stdlib = defaultStdlib(compilerPath());
    return writeIdeFiles(request.visualStudio, request.vsCode, root.filename().string(), root, targets, stdlib,
                         {".cpp", ".hpp", ".h", ".kpp"}, solutionFiles) ? 0 : 1;
  }
}
