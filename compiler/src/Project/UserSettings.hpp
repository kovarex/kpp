#pragma once
// build.kpp.user (docs/build.md, "build.kpp.user"; design.md 12): how kpp builds a project for one person on one
// machine. A file in the project's directory beside build.kpp, written by kpp with every setting at its default when
// it is missing, and kept out of git: `kpp new`'s .gitignore names it, and *.user (Visual Studio's own per-user files)
// is in most .gitignores already. Its lines are `NAME = VALUE`, `//` comments and blank lines; a setting it does not
// give has its default. A name kpp does not know, a setting given twice and a value out of its range are errors, and a
// project's command then builds nothing.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct UserSettings
{
  // The file of the project whose build.kpp is in root.
  static std::filesystem::path pathIn(const std::filesystem::path& root) { return root / "build.kpp.user"; }
  // What kpp writes into a project that has none: every setting at its default, with what it does.
  static std::string defaultText();

  // The settings text gives, the file at path, which its errors name: false when it has one, each error in errors
  // (`PATH:LINE: error: ...`); the settings it gave right are set all the same.
  bool parse(const std::string& text, const std::string& path, std::vector<std::string>& errors);
  // The settings of the project in root: its file's, every default when there is none (missing, when given, says so).
  // False, as parse, when the file has an error or cannot be read.
  bool read(const std::filesystem::path& root, std::vector<std::string>& errors, bool* missing = nullptr);
  // A project's command (Project/Build.cpp, act): its file read, written first with the defaults when it is missing
  // (`kpp: wrote ...`; one that cannot be written is said, and the defaults hold). False, its errors printed, when it
  // has one: the command builds nothing.
  bool load(const std::filesystem::path& root);

  // The most of the project's configurations whose compile servers are kept in memory at once, a server for each target
  // built in the configuration, kept for its next build, which is then incremental (docs/compile-speed.md, "The compile
  // server: protocol"). One configuration more, and the servers of the one built least recently exit (server.cpp,
  // beyondProjectLimit).
  uint32_t maxConfigurationsInMemory = 2;
  // The minutes a compile server of the project's cells stays in memory without a build before it exits (server.cpp);
  // a build's --server-idle says another for its server.
  uint32_t serverIdleMinutes = 60;
};
