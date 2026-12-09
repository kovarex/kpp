// build.kpp.user (UserSettings.hpp): read by a project's commands, which write it with the defaults when it is missing,
// and by the project's compile servers (server.cpp), which keep within its limit.
#include "Project/UserSettings.hpp"
#include "host.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string_view>

namespace
{
  namespace fs = std::filesystem;

  // A setting: its name, its member, its values (lowest to highest), and what it does, the comment above it in the file
  // kpp writes (its lines ended by \n).
  struct Setting
  {
    const char* name;
    uint32_t UserSettings::*value;
    uint32_t lowest, highest;
    const char* about;
  };

  const Setting settings[] = {
    {"maxConfigurationsInMemory", &UserSettings::maxConfigurationsInMemory, 1, 1000,
     "The most configurations of this project kept in memory at once. Each configuration that kpp builds (`kpp debug`,\n"
     "`kpp release`, any other that build.kpp describes) keeps a compile server per target, holding its program for the\n"
     "next build, which is then incremental: a large program's takes gigabytes. One configuration more, and the servers\n"
     "of the one built least recently exit: its next build reads the whole program again (unchanged modules keep their\n"
     "objects). A whole number from 1 to 1000.\n"},
    {"serverIdleMinutes", &UserSettings::serverIdleMinutes, 1, 10080,
     "The minutes a compile server of this project stays in memory after its last build before it exits. A build with\n"
     "`--server-idle MINUTES` says another for its server, and one with `--no-server` starts none. A whole number from 1\n"
     "to 10080 (a week).\n"},
  };

  std::string_view trimmed(std::string_view text)
  {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
      text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
      text.remove_suffix(1);
    return text;
  }
}

std::string UserSettings::defaultText()
{
  std::string text = "// build.kpp.user: how kpp builds this project for you, on this machine. It is yours alone: keep it out of git\n"
                     "// (`kpp new` puts it in the project's .gitignore). kpp wrote it with each setting's default because the project had\n"
                     "// none; a value changed here holds from the next build on (docs/build.md, \"build.kpp.user\").\n";
  UserSettings defaults;
  for (const Setting& s : settings)
  {
    text += "\n";
    for (std::string_view about = s.about; !about.empty();)
    {
      size_t end = about.find('\n');
      text += "// " + std::string(about.substr(0, end)) + "\n";
      about.remove_prefix(end == std::string_view::npos ? about.size() : end + 1);
    }
    text += std::string(s.name) + " = " + std::to_string(defaults.*s.value) + "\n";
  }
  return text;
}

bool UserSettings::parse(const std::string& text, const std::string& path, std::vector<std::string>& errors)
{
  size_t before = errors.size();
  size_t givenAt[std::size(settings)] = {}; // (the line that gave each, 0: none)
  std::string_view rest = text;
  if (rest.substr(0, 3) == "\xEF\xBB\xBF") // (a byte order mark, as Notepad may write one)
    rest.remove_prefix(3);
  for (size_t number = 1; !rest.empty(); ++number)
  {
    size_t end = rest.find('\n');
    std::string_view line = rest.substr(0, end);
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    if (size_t comment = line.find("//"); comment != std::string_view::npos)
      line = line.substr(0, comment);
    line = trimmed(line);
    if (line.empty())
      continue;
    std::string at = path + ":" + std::to_string(number) + ": error: ";
    size_t equals = line.find('=');
    if (equals == std::string_view::npos)
    {
      errors.push_back(at + "a line of build.kpp.user is `NAME = VALUE` or a `//` comment, not `" + std::string(line) + "`");
      continue;
    }
    std::string name(trimmed(line.substr(0, equals))), value(trimmed(line.substr(equals + 1)));
    const Setting* setting = nullptr;
    for (const Setting& s : settings)
      if (name == s.name)
        setting = &s;
    if (!setting)
    {
      std::string known;
      for (const Setting& s : settings)
        known += (known.empty() ? "" : ", ") + std::string(s.name);
      errors.push_back(at + "kpp has no setting `" + name + "` (build.kpp.user's settings: " + known + ")");
      continue;
    }
    size_t& given = givenAt[setting - settings];
    if (given)
    {
      errors.push_back(at + name + " is given twice: line " + std::to_string(given) + " gave it first");
      continue;
    }
    given = number;
    uint64_t n = 0;
    bool whole = !value.empty() && value.size() <= 10;
    for (char c : value)
      if (c >= '0' && c <= '9')
        n = n * 10 + uint64_t(c - '0');
      else
        whole = false;
    if (!whole || n < setting->lowest || n > setting->highest)
    {
      errors.push_back(at + name + " is a whole number from " + std::to_string(setting->lowest) + " to " + std::to_string(setting->highest) +
                       (value.empty() ? ", and the line gives none" : ", not `" + value + "`"));
      continue;
    }
    this->*setting->value = uint32_t(n);
  }
  return errors.size() == before;
}

bool UserSettings::read(const fs::path& root, std::vector<std::string>& errors, bool* missing)
{
  fs::path path = pathIn(root);
  std::error_code ec;
  bool there = fs::exists(path, ec) || ec; // (one that cannot be looked at is read, and says why it cannot be)
  if (missing)
    *missing = !there;
  if (!there)
    return true;
  FILE* file = host::openFile(path, "rb");
  if (!file)
  {
    errors.push_back(path.string() + ": error: kpp cannot read it: " + strerror(errno));
    return false;
  }
  std::string text;
  char buffer[4096];
  for (size_t n; (n = fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, n);
  fclose(file);
  return parse(text, path.string(), errors);
}

bool UserSettings::load(const fs::path& root)
{
  fs::path path = pathIn(root);
  std::error_code ec;
  if (!fs::exists(path, ec) && !ec)
  {
    // Written to a name of this process's and moved into place: Visual Studio builds two targets at once, each of
    // which may write it (the same text), and a reader never sees half of it.
    fs::path temporary = path;
    temporary += "." + std::to_string(host::processId()) + ".tmp";
    std::string text = defaultText(), why;
    FILE* file = host::openFile(temporary, "wb");
    if (!file)
      why = strerror(errno);
    else
    {
      bool written = fwrite(text.data(), 1, text.size(), file) == text.size();
      if (fclose(file) != 0 || !written)
        why = "not all of it written";
      else
      {
        fs::rename(temporary, path, ec);
        std::error_code there;
        if (ec && !fs::exists(path, there))
          why = ec.message();
      }
    }
    fs::remove(temporary, ec);
    if (why.empty())
      printf("kpp: wrote %s, your settings for building this project, each at its default: it is yours alone, keep it out of git\n",
             path.string().c_str());
    else
      fprintf(stderr, "warning: kpp could not write %s (%s): every setting of it has its default\n", path.string().c_str(), why.c_str());
    fflush(stdout);
  }
  std::vector<std::string> errors;
  if (read(root, errors))
    return true;
  for (const std::string& e : errors)
    fprintf(stderr, "%s\n", e.c_str());
  return false;
}
