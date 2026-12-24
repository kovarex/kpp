// The driver: profile guided optimization (docs/build.md, "Profile guided optimization"); its declarations, in namespace
// driver (Driver.hpp includes this), the definitions in Profile.cpp.
  // What --profile-generate and --profile-use add to clang's flags and to the link, the counts merged first. False when
  // they cannot be had, its error printed.
  bool profileOptions(Options& options);
  // clang's messages but for its lines of the functions that changed since --profile-use's profile was made.
  std::string withoutProfileChanges(const std::string& messages);
  // A module's IR and what clang said of it, their files.
  struct ProfiledModule
  {
    std::string ir, messages;
  };
  // Says how many of the functions the profile counts changed since it was made, which clang optimizes without their counts,
  // how many no module has any more, and which share of its counts that is.
  void reportProfile(const Options& options, const std::vector<ProfiledModule>& modules);
