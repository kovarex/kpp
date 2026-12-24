#include "generate.hpp"
#include "host.hpp"
#include "source.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

namespace
{
  namespace fs = std::filesystem;

  // Everything the project files need from the command line: the build's own arguments (passed on
  // to kpp unchanged), what lists the source files, and how the program is started.
  struct Generation
  {
    bool visualStudio = false, vsCode = false;
    std::vector<std::string> arguments;    // kpp's, without the configuration's and --exe
    std::vector<std::string> roots;
    std::vector<std::string> extensions = {".cpp", ".hpp", ".h", ".kpp"};
    std::string exe, stdDir;
    bool noStd = false;
    bool server = true; // --no-server: the builds start no compile server
    std::string debugCommand, debugArguments, debugDirectory, beforeBuild, afterBuild;
  };

  struct Configuration
  {
    const char* name;       // Visual Studio's
    const char* directory;  // build\<directory>\, docs/build.md's configuration name
    std::vector<std::string> arguments;
  };

  // debug and release as docs/build.md, "Named configurations": debug has line tables and links
  // incrementally, release is kpp's --release.
  const std::vector<Configuration> configurations = {
    {"Debug", "debug", {"--debug-info", "--incremental-link"}},
    {"Release", "release", {"--release"}},
  };

  const char* const valueOptions[] = {"-j", "--ext", "--repeat", "--errors", "--unresolved", "--why", "--why-at",
                                      "--emit-llvm", "--std", "--cinclude", "--clang-flags", "--sanitize", "--profile-generate", "--profile-use", "--codegen-threads",
                                      "--lib", "--config", "--modules", "--convert", "--overrides", "--exclude",
                                      "--convert-base", "--toolchain", "--target", "--sysroot", "--server-idle"};

  std::string xml(const std::string& text)
  {
    std::string out;
    for (char c : text)
      if (c == '&') out += "&amp;";
      else if (c == '<') out += "&lt;";
      else if (c == '>') out += "&gt;";
      else if (c == '"') out += "&quot;";
      else out += c;
    return out;
  }

  std::string json(const std::string& text)
  {
    std::string out = "\"";
    for (char c : text)
      if (c == '\\' || c == '"') out += '\\', out += c;
      else out += c;
    return out + "\"";
  }

  // A GUID that depends only on the text, so that generating again gives the same files.
  std::string guidOf(const std::string& text)
  {
    unsigned long long a = 1469598103934665603ull, b = 1099511628211ull * 31;
    for (unsigned char c : text)
      a = (a ^ c) * 1099511628211ull, b = (b ^ c) * 1469598103934665603ull + 7;
    char buffer[40];
    snprintf(buffer, sizeof(buffer), "%08X-%04X-%04X-%04X-%012llX", unsigned(a >> 32), unsigned(a >> 16) & 0xFFFF,
             unsigned(a) & 0xFFFF, unsigned(b >> 48), b & 0xFFFFFFFFFFFFull);
    return buffer;
  }

  std::string backslashes(std::string path)
  {
    for (char& c : path)
      if (c == '/')
        c = '\\';
    return path;
  }

  fs::path exeFor(const Generation& g, const Configuration& c)
  {
    fs::path exe = fs::absolute(g.exe);
    return (exe.parent_path() / c.directory / exe.filename()).lexically_normal();
  }

  // A step's command for one configuration: {exe} is the configuration's executable,
  // {configuration} its name.
  std::string step(std::string command, const fs::path& exe, const std::string& configuration)
  {
    for (auto [key, value] : {std::pair<std::string, std::string>{"{exe}", exe.string()}, {"{configuration}", configuration}})
      for (size_t at; (at = command.find(key)) != std::string::npos;)
        command.replace(at, key.size(), value);
    return command;
  }

  // Each source file with the folder it is shown in: its root's name and the directories below it;
  // the standard library's root is "Standard Library".
  struct Source
  {
    fs::path path;
    std::string folder;
  };

  std::vector<Source> sources(const IdeTarget& target, const fs::path& stdlib, const std::vector<std::string>& extensions)
  {
    std::vector<Source> result;
    std::vector<std::pair<fs::path, std::string>> roots;
    if (!stdlib.empty())
      roots.push_back({stdlib, "Standard Library"});
    for (size_t i = 0; i < target.roots.size(); ++i)
    {
      fs::path path = target.roots[i].lexically_normal();
      std::string name = path.has_filename() ? path.filename().string() : path.parent_path().filename().string();
      if (i < target.folders.size() && !target.folders[i].empty())
        name = target.folders[i];
      roots.push_back({path, fs::is_regular_file(path) ? "" : name});
    }
    std::set<fs::path> excluded;
    for (const fs::path& file : target.excluded)
      excluded.insert(file.lexically_normal());
    for (const auto& [root, name] : roots)
      for (const fs::path& file : collectFiles(root, extensions))
      {
        fs::path path = fs::absolute(file).lexically_normal();
        if (excluded.count(path))
          continue;
        std::string folder = name;
        if (!name.empty())
        {
          std::string below = file.parent_path().lexically_relative(root).string();
          if (!below.empty() && below != ".")
            folder += "\\" + backslashes(below);
        }
        result.push_back({path, folder});
      }
    return result;
  }

  bool writeFile(const fs::path& path, const std::string& text, bool crlf)
  {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::string out;
    for (char c : text)
    {
      if (c == '\n' && crlf)
        out += '\r';
      out += c;
    }
    FILE* file = host::openFile(path, "wb");
    if (!file)
    {
      fprintf(stderr, "error: cannot write %s\n", path.string().c_str());
      return false;
    }
    fwrite(out.data(), 1, out.size(), file);
    fclose(file);
    return true;
  }

  const char* const generatedMark = "// Generated by kpp";

  // A file in .vscode that someone else wrote is never overwritten.
  bool isOurs(const fs::path& path)
  {
    std::string text;
    return !fs::exists(path) || (readFile(path, text) && text.rfind(generatedMark, 0) == 0);
  }

  std::string vcxproj(const IdeTarget& target, const std::vector<Source>& files, const std::string& guid)
  {
    std::string project = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                          "<!-- Generated by kpp (its option generate-visual-studio-files): generate again instead of editing. -->\n"
                          "<Project DefaultTargets=\"Build\" xmlns=\"http://schemas.microsoft.com/developer/msbuild/2003\">\n"
                          "  <ItemGroup Label=\"ProjectConfigurations\">\n";
    for (const IdeConfiguration& c : target.configurations)
      project += "    <ProjectConfiguration Include=\"" + c.visualStudioName + "|x64\"><Configuration>" + c.visualStudioName +
                 "</Configuration><Platform>x64</Platform></ProjectConfiguration>\n";
    project += "  </ItemGroup>\n"
               "  <PropertyGroup Label=\"Globals\">\n"
               "    <ProjectGuid>{" + guid + "}</ProjectGuid>\n"
               "    <Keyword>MakeFileProj</Keyword>\n"
               "  </PropertyGroup>\n"
               "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.Default.props\" />\n"
               "  <PropertyGroup>\n"
               "    <ConfigurationType>Makefile</ConfigurationType>\n"
               "    <PlatformToolset>v143</PlatformToolset>\n"
               "    <OutDir>$(MSBuildThisFileDirectory)" + target.name + "\\$(Configuration)\\</OutDir>\n"
               "    <IntDir>$(MSBuildThisFileDirectory)" + target.name + "\\$(Configuration)\\</IntDir>\n"
               "    <DebuggerFlavor>WindowsLocalDebugger</DebuggerFlavor>\n"
               "  </PropertyGroup>\n"
               "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.props\" />\n";
    for (const IdeConfiguration& c : target.configurations)
    {
      std::string exe = c.exe.string();
      project += "  <PropertyGroup Condition=\"'$(Configuration)' == '" + c.visualStudioName + "'\">\n"
                 "    <NMakeBuildCommandLine>" + xml(c.buildCommand) + "</NMakeBuildCommandLine>\n"
                 "    <NMakeReBuildCommandLine>" + xml(c.rebuildCommand) + "</NMakeReBuildCommandLine>\n"
                 "    <NMakeCleanCommandLine>" + xml(c.cleanCommand) + "</NMakeCleanCommandLine>\n"
                 "    <NMakeOutput>" + xml(exe) + "</NMakeOutput>\n"
                 "    <LocalDebuggerCommand>" + xml(c.program.string()) + "</LocalDebuggerCommand>\n"
                 "    <LocalDebuggerCommandArguments>" + xml(c.arguments) + "</LocalDebuggerCommandArguments>\n"
                 "    <LocalDebuggerWorkingDirectory>" + xml(c.directory.string()) + "</LocalDebuggerWorkingDirectory>\n"
                 "  </PropertyGroup>\n";
    }
    project += "  <ItemGroup>\n";
    for (const Source& file : files)
      project += "    <None Include=\"" + xml(file.path.string()) + "\" />\n";
    project += "  </ItemGroup>\n"
               "  <Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.targets\" />\n"
               "</Project>\n";
    return project;
  }

  // The folders of Solution Explorer: every source's folder and the folders above it.
  std::string filtersOf(const std::vector<Source>& files)
  {
    std::set<std::string> folders;
    for (const Source& file : files)
      for (std::string folder = file.folder; !folder.empty();)
      {
        folders.insert(folder);
        size_t slash = folder.rfind('\\');
        folder = slash == std::string::npos ? "" : folder.substr(0, slash);
      }
    std::string filters = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                          "<Project ToolsVersion=\"4.0\" xmlns=\"http://schemas.microsoft.com/developer/msbuild/2003\">\n"
                          "  <ItemGroup>\n";
    for (const std::string& folder : folders)
      filters += "    <Filter Include=\"" + xml(folder) + "\"><UniqueIdentifier>{" + guidOf("folder " + folder) +
                 "}</UniqueIdentifier></Filter>\n";
    filters += "  </ItemGroup>\n"
               "  <ItemGroup>\n";
    for (const Source& file : files)
      filters += file.folder.empty() ? "    <None Include=\"" + xml(file.path.string()) + "\" />\n"
                                     : "    <None Include=\"" + xml(file.path.string()) + "\"><Filter>" + xml(file.folder) +
                                         "</Filter></None>\n";
    filters += "  </ItemGroup>\n"
               "</Project>\n";
    return filters;
  }

  bool writeVisualStudio(const std::string& solutionName, const fs::path& base, const std::vector<IdeTarget>& targets,
                         const std::vector<std::vector<Source>>& files, const std::vector<fs::path>& solutionFiles)
  {
    fs::path directory = (base / "build" / "visual-studio").lexically_normal();
    std::string solution = "\xEF\xBB\xBF\n"
                           "Microsoft Visual Studio Solution File, Format Version 12.00\n"
                           "# Visual Studio Version 17\n"
                           "VisualStudioVersion = 17.0.31903.59\n"
                           "MinimumVisualStudioVersion = 10.0.40219.1\n";
    std::string platforms;
    size_t count = 0;
    for (size_t i = 0; i < targets.size(); ++i)
    {
      const IdeTarget& target = targets[i];
      std::string guid = guidOf("project " + target.name);
      if (!writeFile(directory / (target.name + ".vcxproj"), vcxproj(target, files[i], guid), true) ||
          !writeFile(directory / (target.name + ".vcxproj.filters"), filtersOf(files[i]), true))
        return false;
      solution += "Project(\"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}\") = \"" + target.name + "\", \"" + target.name +
                  ".vcxproj\", \"{" + guid + "}\"\nEndProject\n";
      for (const IdeConfiguration& c : target.configurations)
        platforms += "\t\t{" + guid + "}." + c.visualStudioName + "|x64.ActiveCfg = " + c.visualStudioName + "|x64\n"
                     "\t\t{" + guid + "}." + c.visualStudioName + "|x64.Build.0 = " + c.visualStudioName + "|x64\n";
      count += files[i].size();
    }
    // build.kpp and its solutionFile()s: the solution folder Solution Items (Visual Studio's project type of
    // one, which builds nothing), with a folder in it per directory below the project's (data\base\prototypes),
    // nested by NestedProjects. A file outside the project's directory is in Solution Items itself.
    std::map<std::string, std::vector<fs::path>> folders; // a directory relative to base ("": Solution Items): its files
    for (const fs::path& file : solutionFiles)
    {
      fs::path relative = file.parent_path().lexically_relative(fs::absolute(base).lexically_normal());
      std::string directory = relative.empty() || relative == "." || *relative.begin() == ".." ? "" : relative.generic_string();
      folders[directory].push_back(file);
      for (std::string parent = directory; !parent.empty(); )
      {
        size_t slash = parent.rfind('/');
        parent = slash == std::string::npos ? "" : parent.substr(0, slash);
        folders[parent];
      }
    }
    auto folderGuid = [](const std::string& directory)
    { return guidOf(directory.empty() ? "solution items" : "solution items " + directory); };
    std::string nested;
    for (const auto& [directory, files] : folders)
    {
      size_t slash = directory.rfind('/');
      std::string name = directory.empty() ? "Solution Items" : directory.substr(slash == std::string::npos ? 0 : slash + 1);
      solution += "Project(\"{2150E333-8FDC-42A3-9474-1A3956D46DE8}\") = \"" + name + "\", \"" + name + "\", \"{" +
                  folderGuid(directory) + "}\"\n";
      if (!files.empty())
      {
        solution += "\tProjectSection(SolutionItems) = preProject\n";
        for (const fs::path& file : files)
          solution += "\t\t" + file.string() + " = " + file.string() + "\n";
        solution += "\tEndProjectSection\n";
      }
      solution += "EndProject\n";
      if (!directory.empty())
        nested += "\t\t{" + folderGuid(directory) + "} = {" +
                  folderGuid(slash == std::string::npos ? "" : directory.substr(0, slash)) + "}\n";
    }
    solution += "Global\n"
                "\tGlobalSection(SolutionConfigurationPlatforms) = preSolution\n";
    for (const IdeConfiguration& c : targets.front().configurations)
      solution += "\t\t" + c.visualStudioName + "|x64 = " + c.visualStudioName + "|x64\n";
    solution += "\tEndGlobalSection\n"
                "\tGlobalSection(ProjectConfigurationPlatforms) = postSolution\n" + platforms +
                "\tEndGlobalSection\n";
    if (!nested.empty())
      solution += "\tGlobalSection(NestedProjects) = preSolution\n" + nested + "\tEndGlobalSection\n";
    solution += "EndGlobal\n";
    if (!writeFile(directory / (solutionName + ".sln"), solution, true))
      return false;
    printf("wrote %s (%zu project%s, %zu source files)\n", (directory / (solutionName + ".sln")).string().c_str(),
           targets.size(), targets.size() == 1 ? "" : "s", count);
    return true;
  }

  bool writeVsCode(const fs::path& base, const std::vector<IdeTarget>& targets)
  {
    fs::path directory = (base / ".vscode").lexically_normal();
    fs::path tasksPath = directory / "tasks.json", launchPath = directory / "launch.json",
             settingsPath = directory / "settings.json";
    for (const fs::path& path : {tasksPath, launchPath, settingsPath})
      if (!isOurs(path))
      {
        fprintf(stderr, "error: %s was not written by kpp; move it away to generate .vscode\n", path.string().c_str());
        return false;
      }
    std::string header = std::string(generatedMark) + " --generate-vs-code-files; generate again instead of editing.\n";
    // kpp's errors, path(line): error: text (absolute paths), in the Problems view.
    std::string matcher = "{ \"owner\": \"kpp\", \"fileLocation\": \"absolute\", \"pattern\": { \"regexp\": "
                          "\"^(.*)\\\\((\\\\d+)\\\\): (error|warning): (.*)$\", \"file\": 1, \"line\": 2, \"severity\": 3, \"message\": 4 } }";
    std::string tasks = header + "{\n  \"version\": \"2.0.0\",\n  \"tasks\": [\n";
    // On Windows Visual Studio's debugger (the C/C++ extension's cppvsdbg) reads the PDB --debug-info writes; elsewhere
    // CodeLLDB's lldb (the extension vadimcn.vscode-lldb, which brings its own) reads the DWARF.
    const char* debugger = std::string(host::platformName()) == "windows" ? "cppvsdbg" : "lldb";
    std::string launch = header + "{\n  \"version\": \"0.2.0\",\n  \"configurations\": [\n";
    bool first = true;
    std::vector<std::pair<fs::path, std::string>> scripts; // (a build that needs cmd: its .cmd file)
    for (const IdeTarget& target : targets)
      for (const IdeConfiguration& c : target.configurations)
      {
        std::string label = "kpp: " + target.name + " " + c.name;
        // A process task's arguments reach the program as CreateProcess's quoting gives them: a
        // command line handed to cmd /c in one argument arrives with its quotes as \" , which cmd
        // does not read (an installed kpp's path, "C:\Program Files\kpp\kpp.exe", 2026-11-02). So
        // kpp itself is the task's program; a build with before- and after-build steps is a .cmd
        // file, which cmd gets as a path alone.
        std::string program;
        if (!c.buildProgram.empty())
        {
          program = "\"command\": " + json(c.buildProgram[0]) + ", \"args\": [";
          for (size_t i = 1; i < c.buildProgram.size(); ++i)
            program += (i == 1 ? "" : ", ") + json(c.buildProgram[i]);
          program += "], \"options\": { \"cwd\": " + json(c.buildDirectory.string()) + " }";
        }
        else
        {
          fs::path script = directory / ("build-" + target.name + "-" + c.name + ".cmd");
          scripts.push_back({script, "@rem" + std::string(generatedMark + 2) + " --generate-vs-code-files; generate again instead of editing.\n@echo off\n" + c.buildCommand + "\n"});
          program = "\"command\": \"cmd.exe\", \"args\": [\"/d\", \"/c\", " + json(script.string()) + "]";
        }
        tasks += std::string(first ? "" : ",\n") + "    { \"label\": " + json(label) + ", \"type\": \"process\", " + program +
                 ", \"problemMatcher\": " + matcher + ", \"group\": " +
                 (first ? "{ \"kind\": \"build\", \"isDefault\": true }" : "\"build\"") + " }";
        launch += std::string(first ? "" : ",\n") + "    { \"name\": " + json(label) + ", \"type\": \"" + debugger +
                  "\", \"request\": \"launch\", \"program\": " + json(c.program.string()) + ", \"args\": [";
        std::string word;
        bool firstWord = true, inQuotes = false;
        auto flush = [&]
        {
          if (!word.empty())
            launch += (firstWord ? "" : ", ") + json(word), firstWord = false, word.clear();
        };
        for (char ch : c.arguments)
          if (ch == '"') inQuotes = !inQuotes;
          else if (ch == ' ' && !inQuotes) flush();
          else word += ch;
        flush();
        launch += "], \"cwd\": " + json(c.directory.string()) + ", \"preLaunchTask\": " + json(label) + " }";
        first = false;
      }
    tasks += "\n  ]\n}\n";
    launch += "\n  ]\n}\n";
    // VS Code asks "Waiting for preLaunchTask" (Debug Anyway, Configure Task, Abort) once a preLaunchTask runs 10 s; a
    // build of the whole program often does, and the debugger starts by itself when the build ends. The status bar always
    // shows the launch configuration F5 builds and starts (a target and configuration, as Visual Studio's startup project
    // and solution configuration), and picks another on a click.
    std::string settings = header + "{\n  \"debug.allowBreakpointsEverywhere\": true,\n"
                                    "  \"debug.hideSlowPreLaunchWarning\": true,\n"
                                    "  \"debug.showInStatusBar\": \"always\",\n"
                                    "  \"files.associations\": { \"*.kpp\": \"kpp\" }\n}\n";
    if (!writeFile(tasksPath, tasks, false) || !writeFile(launchPath, launch, false) || !writeFile(settingsPath, settings, false))
      return false;
    for (const auto& [script, text] : scripts)
      if (!writeFile(script, text, true))
        return false;
    printf("wrote %s (tasks, launch, settings)\n", directory.string().c_str());
    return true;
  }
}

bool takesValue(const std::string& arg)
{
  for (const char* option : valueOptions)
    if (arg == option)
      return true;
  return false;
}

std::string quoteArg(const std::string& arg)
{
  return arg.empty() || arg.find_first_of(" \t&|<>^") != std::string::npos ? "\"" + arg + "\"" : arg;
}

bool writeIdeFiles(bool visualStudio, bool vsCode, const std::string& solution, const fs::path& base,
                   const std::vector<IdeTarget>& targets, const fs::path& stdlib, const std::vector<std::string>& extensions,
                   const std::vector<fs::path>& solutionFiles)
{
  std::vector<std::vector<Source>> files;
  for (const IdeTarget& target : targets)
    files.push_back(sources(target, stdlib, extensions));
  // kpp writes the executable and its object cache into an existing directory only.
  for (const IdeTarget& target : targets)
    for (const IdeConfiguration& c : target.configurations)
    {
      std::error_code ec;
      fs::create_directories(c.exe.parent_path(), ec);
    }
  return (!visualStudio || writeVisualStudio(solution, base, targets, files, solutionFiles)) && (!vsCode || writeVsCode(base, targets));
}

bool isGenerateOption(const char* arg)
{
  return strcmp(arg, "--generate-visual-studio-files") == 0 || strcmp(arg, "--generate-vs-code-files") == 0;
}

int generateProjectFiles(int argc, char** argv)
{
  Generation g;
  for (int i = 1; i < argc; ++i)
  {
    std::string arg = argv[i];
    std::string* own = arg == "--debug-command" ? &g.debugCommand
                     : arg == "--debug-arguments" ? &g.debugArguments
                     : arg == "--debug-directory" ? &g.debugDirectory
                     : arg == "--before-build" ? &g.beforeBuild
                     : arg == "--after-build" ? &g.afterBuild
                     : nullptr;
    if (arg == "--generate-visual-studio-files")
      g.visualStudio = true;
    else if (arg == "--generate-vs-code-files")
      g.vsCode = true;
    else if (own)
    {
      if (i + 1 == argc)
      {
        fprintf(stderr, "error: %s needs a value\n", arg.c_str());
        return 2;
      }
      *own = argv[++i];
    }
    else if (arg == "--exe" && i + 1 < argc)
      g.exe = argv[++i];
    // A kpp library's root (design.md 16): its files are the project's too, the root absolute.
    else if ((arg == "--library-root" || arg == "--unscoped-library-root") && i + 2 < argc)
    {
      g.roots.push_back(argv[i + 2]);
      g.arguments.push_back(arg);
      g.arguments.push_back(argv[i + 1]);
      g.arguments.push_back(fs::absolute(argv[i + 2]).lexically_normal().string());
      i += 2;
    }
    // The configurations' own options, and the ones the project files add themselves.
    else if (arg == "--release" || arg == "--debug-info" || arg == "--incremental-link" || arg == "--server" ||
             arg == "--msvc-diagnostics" || arg == "--quiet")
      ;
    else if (arg == "--no-server") // (the IDE's builds start no compile server)
      g.server = false;
    else if (arg == "--run" || arg == "--test" || arg == "--stop-server")
    {
      fprintf(stderr, "error: %s cannot be part of generated project files\n", arg.c_str());
      return 2;
    }
    else if (takesValue(arg) && i + 1 < argc)
    {
      std::string value = argv[++i];
      if (arg == "--std")
        g.stdDir = value;
      else if (arg == "--ext")
      {
        g.extensions.clear();
        for (size_t pos = 0; pos <= value.size();)
        {
          size_t comma = value.find(',', pos);
          if (comma == std::string::npos)
            comma = value.size();
          g.extensions.push_back(value.substr(pos, comma - pos));
          pos = comma + 1;
        }
      }
      g.arguments.push_back(arg);
      g.arguments.push_back(value);
    }
    else
    {
      if (arg == "--no-std")
        g.noStd = true;
      // A source as an absolute path: kpp names files in its errors as they were found, and the
      // IDE opens an error's file relative to the project file, which is elsewhere.
      else if (arg[0] != '-')
      {
        g.roots.push_back(arg);
        arg = fs::absolute(arg).lexically_normal().string();
      }
      g.arguments.push_back(arg);
    }
  }
  if (g.exe.empty() || g.roots.empty())
  {
    fprintf(stderr, "error: project files need the sources and --exe, as a build does:\n"
                    "  kpp --generate-visual-studio-files [build options] --exe OUT.exe SOURCES...\n");
    return 2;
  }
  fs::path kpp = compilerPathForIde();
  fs::path stdlib;
  if (!g.noStd)
    stdlib = g.stdDir.empty() ? defaultStdlib(compilerPath()) : fs::absolute(g.stdDir).lexically_normal();
  if (!stdlib.empty() && !fs::is_directory(stdlib))
    stdlib.clear();
  fs::path cwd = fs::current_path();
  // With --keep-going the build links despite errors and fails, and the step after it still runs
  // on what it linked.
  bool keepGoing = std::find(g.arguments.begin(), g.arguments.end(), "--keep-going") != g.arguments.end();
  IdeTarget target;
  target.name = fs::path(g.exe).stem().string();
  for (const std::string& root : g.roots)
    target.roots.push_back(fs::absolute(root).lexically_normal());
  for (const Configuration& c : configurations)
  {
    IdeConfiguration ide;
    ide.visualStudioName = c.name;
    ide.name = c.directory;
    ide.exe = exeFor(g, c);
    std::string command = "cd /d " + quoteArg(cwd.string());
    if (!g.beforeBuild.empty())
      command += " && " + step(g.beforeBuild, ide.exe, ide.name) + " && cd /d " + quoteArg(cwd.string());
    command += " && " + quoteArg(kpp.string()) + (g.server ? " --server" : "") + " --msvc-diagnostics --quiet";
    for (const std::string& arg : c.arguments)
      command += " " + arg;
    for (const std::string& arg : g.arguments)
      command += " " + quoteArg(arg);
    command += " --exe " + quoteArg(ide.exe.string());
    if (!g.afterBuild.empty())
      command += (keepGoing ? " & " : " && ") + step(g.afterBuild, ide.exe, ide.name);
    ide.buildCommand = command;
    // Clean: the build's compile server stopped (kpp --stop-server with its arguments, nothing built) and
    // the files kpp and the link write under the executable's name and stem deleted, as a project's
    // --clean does; Rebuild: that, then the build.
    {
      std::string clean = "cd /d " + quoteArg(cwd.string()) + " && " + quoteArg(kpp.string()) + " --stop-server";
      for (const std::string& arg : c.arguments)
        clean += " " + arg;
      for (const std::string& arg : g.arguments)
        clean += " " + quoteArg(arg);
      std::string exe = ide.exe.string(), stem = fs::path(ide.exe).replace_extension().string();
      clean += " --exe " + quoteArg(exe) + " >nul & del /q " + quoteArg(exe) + " " + quoteArg(exe + ".*");
      for (const char* extension : {".pdb", ".ilk", ".natvis", ".natvis-files", ".lib", ".exp"})
        clean += " " + quoteArg(stem + extension);
      clean += " 2>nul";
      ide.cleanCommand = clean + " & exit /b 0";
      ide.rebuildCommand = "(" + clean + ") & " + command;
    }
    if (g.beforeBuild.empty() && g.afterBuild.empty())
    {
      ide.buildProgram = {kpp.string(), "--msvc-diagnostics", "--quiet"};
      if (g.server)
        ide.buildProgram.insert(ide.buildProgram.begin() + 1, "--server");
      ide.buildProgram.insert(ide.buildProgram.end(), c.arguments.begin(), c.arguments.end());
      ide.buildProgram.insert(ide.buildProgram.end(), g.arguments.begin(), g.arguments.end());
      ide.buildProgram.push_back("--exe");
      ide.buildProgram.push_back(ide.exe.string());
      ide.buildDirectory = cwd;
    }
    // What the debugger starts, {exe} and {configuration} expanded as in the steps.
    ide.program = g.debugCommand.empty() ? ide.exe : fs::absolute(step(g.debugCommand, ide.exe, ide.name));
    ide.arguments = step(g.debugArguments, ide.exe, ide.name);
    ide.directory = g.debugDirectory.empty() ? cwd : fs::absolute(step(g.debugDirectory, ide.exe, ide.name));
    target.configurations.push_back(ide);
  }
  return writeIdeFiles(g.visualStudio, g.vsCode, target.name, cwd, {target}, stdlib, g.extensions) ? 0 : 1;
}
