# The library registry

kpp libraries are shared as releases. A library is a directory of kpp source with its build.kpp; a release is an
archive of its files, named by the library's name, version and revision and identified by the SHA-256 of its file
tree, never changed once published; a registry is a store of releases, laid out as
[kppnet/registry/layout.md](../kppnet/registry/layout.md) says. A program names the libraries it uses with `use()` in
its build.kpp, and kpp takes one release of each, chosen by minimal version selection and pinned in build.lock, and
compiles it from source with the program. Adding a library never runs its code on your machine until you run your
program: a library has no build script and no install hook. kpp.net is the registry everyone shares: a service written
in kpp ([kovarex/kpp-net](https://github.com/kovarex/kpp-net)) that takes the releases maintainers sign with their SSH
keys.

This page is the registry's design. [build.md](build.md) has the commands and their forms ("kpp libraries",
"Publishing a library", "Adding a library", "build.lock and the copies", "licenses.txt"), and [design.md](design.md)
35 the rules.

**Built:** releases, signed and sent to a registry over HTTPS (`kpp publish --registry URL`) or written into a store
in a directory (`--store DIR`); kpp.net's service, `registry.cgi` (kovarex/kpp-net), which checks a release and its
signature and writes it into its store; builds that take libraries from a registry over HTTPS or a store in a
directory (`--registry URL|DIR`), with build.lock, kpp's cache of releases, minimal version selection and `--locked`;
a project's copies of releases (`kpp vendor`, `kpp diff`, and `kpp update` with its three-way merge); library options
and scopes; licenses.txt; and the conversion the ports share (`tools/ports/`). Not built yet: kpp.net running the
service, and so kpp.net as the registry a project names none; `kpp add`, `kpp remove`, `kpp sync`, `kpp search`,
`kpp owner` and `kpp yank`; `kpp --exports` and the checks that compare exported names; pre-releases and the rules
of versions below 1.0.0.

## The libraries the game uses, on kpp.net

The libraries a program uses are published on kpp.net and the program points to them, keeping copies of its own that
it may change and that update easily (design.md 35). The game's libraries are the first.

**The decisions:**
1. **Where a library lives:** anywhere, or nowhere. kpp.net takes released packages and asks for no repository. The
   game's converted libraries (ports) are public repositories of kovarex's, one per library (`kovarex/kpp-zlib`,
   `kovarex/kpp-minizip`); kpp's own libraries stay in this repository's `libraries/`.
2. **A port's input** is upstream's published release, its archive's SHA-256 pinned, not the game's copy. Where the
   game's copy differs from it (a Wube change), the difference is listed in the port's README and stays in the game's
   copy, as the game's own change.
3. **Versions:** upstream's release number as three numbers (opus 1.4 is 1.4.0; a dated one such as re2 is YYYY.M.D;
   one without releases takes the date of the commit converted), plus a package revision `#N` counting the conversions
   of that release: `zlib 1.3.2#1`, then `#2` ([The package revision](#versions-resolution-and-the-lockfile)).
4. **The game's copies:** the game keeps a copy of each library in `libraries/` and changes it freely: no check at
   build time, no fork. build.lock records the release each copy came from; `kpp diff` shows the game's changes, and
   `kpp update` carries them over to a newer release by a three-way merge ([build.md](build.md), "build.lock and the
   copies").
5. **The first versions published** are the ones the game uses (zlib 1.3.2, zstd 1.4.0, vorbis 1.3.3, opus 1.4,
   stb_image 2.22, imgui 1.53); newer ones follow, and the game moves with `kpp update`.
6. **The conversion recipes** (header lists, defines and macro lists of third-party code, no game code) are in the
   ports' repositories, and the scripts every port shares in kpp's `tools/ports/`, under Apache-2.0 WITH
   LLVM-exception; a library's recipe leaves `programs/factorio/c-libraries/` when it becomes a port, and a port's
   harness takes public inputs, none from the game's data ([Licensing](#licensing)).
7. **Names** are identifiers, lowercase letters, digits and `_`, since a name is the library's scope qualifier
   (`stb_image::`, `sdl3_mixer::`; [What a library is](#what-a-library-is)).
8. **kpp.net's first release** comes once its service runs, the pilot (zlib and minizip) has worked end to end from a
   store in a directory, and kovarex has looked at both.
9. **Maintainers prove who they are with their own SSH keys:** a maintainer is a name, an email kpp.net keeps private,
   and Ed25519 public keys (hardware keys too). `kpp publish` signs each release in OpenSSH's signature format, and
   kpp.net checks the signature against the library's maintainers and keeps it beside the release, so anyone can check
   who published it. A maintainer's account signs in with a code kpp.net mails to its address: on kpp.net's account
   page, and in `kpp login`, which adds the computer's key to the account. A release waits until the code kpp.net mails
   its publisher confirms it, and a new library's name until an admin approves it. kpp.net keeps no passwords and has
   no sign-in with GitHub, which would make it depend on GitHub ([Hosting on kpp.net](#hosting-on-kppnet)).

**How it fits together:**
- **A port's repository** (`kovarex/kpp-zlib`) holds build.kpp, README.md, upstream's licence files, `src/` (the
  converted kpp) and `include/` (upstream's public C headers, for C code that calls it), which make the release, and
  `upstream/` (upstream's release files, and `upstream.json`: URL, version, archive SHA-256), `convert/` (the recipe;
  a hand fix is an edit of upstream's C, listed there, since `src/` is never edited by hand) and `tests/` (the harness
  driver, public inputs, the planted bugs), which stay in the repository. `tools/ports/convert.py` makes its `src/`
  again from `upstream/` and `convert/`, and with `--check` shows any difference
  ([tools/ports/README.md](../tools/ports/README.md)). Not built yet: the port's CI, which builds and tests it with
  kpp's Latest on Windows, Linux and FreeBSD, on every push and each kpp release, and converts upstream's files again;
  a library that no longer compiles, or whose conversion changed, gets its next revision.
- **kpp.net** serves the store as static files, which a mirror or a directory serves as well, and takes new releases
  through `registry.cgi`, a kpp CGI program ([stage 2](#the-website-and-the-library-provider-in-kpp)). Each name has
  maintainers, some of them its owners: a maintainer publishes and yanks, an owner also adds and removes maintainers
  (`kpp owner add zlib alice`), and whoever first publishes a new name owns it. kovarex owns the ports and kpp's own
  libraries and is the admin, who can give a name to someone else and remove a release. `registry.cgi` checks what
  needs no compiler: the signature, a version and revision above the last, the archive's tree hash, a licence file and
  an SPDX `license`, no prebuilt binary unless the library is marked binary, a size limit, and that no exported name
  or option of the previous revision is gone. Every publish, yank, owner change and removal is a line of a public,
  append-only log. Built: `registry.cgi`'s publish, with every check but the exported names, its accounts, a release's
  wait for its publisher's code and a new name's for the admin, and the admin's commands that set the store up and add
  maintainers (kpp-net's registry/README.md); kpp.net runs it. Not built yet: yanks, owner changes and removals through
  it. `kpp publish --store DIR` writes the same store into a directory,
  after the same checks of the release but for the exported names (build.md, "Publishing a library").
- **kpp's CI** builds each new release on kpp.net with kpp's Latest on Windows, Linux and FreeBSD (a scheduled job
  reading the index), runs its tests and lists its exported names and options again, and the release's page shows the
  result. With each commit it builds the latest release of every library on kpp.net, as Rust's crater does for crates:
  a language change that breaks a port shows in its own pull request, and its author publishes the ports' new
  revisions. Not built yet.
- **A project** names its libraries with `use()` in build.kpp, build.lock pins each release, and the project keeps a
  copy in `libraries/NAME`, as the game does, or takes the release from kpp's cache.

**The pilot:** zlib and minizip are ports, published into a store in a directory, and the game keeps copies of their
releases (its build.lock). Next: kpp.net's service; its first releases, with kovarex's OK; then the rest of the game's
libraries: the ports the game already builds as kpp, the conversions checked on Linux (png, curl, SDL3, sdl3_mixer,
libbacktrace), and the C++ ones (imgui, re2, open_vcdiff, crc32fast). CommonUtil, Agui, Wube's Lua, kpp-native, glad
and the binary SDKs stay in the game.

## What a library is

- **A directory of kpp source**, a top-level code package ([design.md](design.md), "Code packages") named after the
  library, with a README.md describing it. Subdirectories are child packages as usual. A release holds no compiled
  kpp: the compile server parses a library once and keeps it, and instantiations and inlining across the library's
  boundary work as for the program's own code, which a binary library would lose.
- **Its build.kpp is its manifest** (build.md, "kpp libraries"): `project.library(NAME)` with its version, SPDX
  licence, minimum kpp, source and test roots and the libraries it uses; for the registry, its package revision, a
  port's upstream (name, version, URL, archive SHA-256) and converter version, the platforms it supports, a summary,
  homepage, repository and authors, what else its releases hold (`release(PATH)`) and its C include directories
  (`cInclude`). A library is a project, so it builds and tests on its own with the same tools.
- **A release** is an archive of those files; its identity is its name, version and revision, and the SHA-256 of its
  file tree (tree_hash.py's manifest of the files' paths, sizes and hashes, the files hashed as stored: line endings
  are not normalized). The registry stores and serves archives; the archive's format does not matter to the hash.
- **The registry name** is the library's directory name in kpp's cache and its scope qualifier (`zlib::`), so it is an
  identifier: lowercase letters, digits and `_`, starting with a letter, 2 to 48 characters (`stb_image`,
  `sdl3_mixer`), unique for ever (never used again after a removal).
- **Tests:** a library's tests (its test roots, `kpp --test`) are part of its source but outside its releases unless
  `release()` names them, so they cost its users nothing. `kpp publish` runs them, and publishes nothing when one
  fails.
- **The standard library is not in the registry:** it ships with kpp, and its version is kpp's.

## Names: library scopes

The rules are [design.md](design.md) 16's, and build.md's "Library scopes" has their forms:
- **Scoped by default.** A library's names are qualified by its registry name everywhere outside it: `json::Value`,
  `zlib::compress`. Inside the library they are bare. Registry names are unique for ever, so the qualifiers cannot
  clash, and adding a scoped library never changes or breaks the meaning of existing code. There are no per-file
  imports or aliases, so a snippet from a library's documentation means the same in every program.
- **Unscoped is the library's choice** (`lib.unscoped = true` in its build.kpp). Its names are bare and share the one
  global scope, as the standard library's do. A clash between an unscoped library and the program, another unscoped
  library or a C import is a build error that names both declarations, never a silent pick. Scoped is the norm for
  published libraries; unscoped is meant for a project's own libraries and foundations like the stdlib.
- **One version per program:** two versions of `json` would both be `json::`.

What the registry does with it:
1. **The index records `unscoped`** for each release (layout.md), and the library's page shows an *unscoped* mark next
   to its licence, with a sentence on what it means for the user's program. Changing it in either direction breaks
   programs (the qualifiers appear or disappear), so publishing refuses the change outside a new major version. Not
   built yet: the page and the refusal.
2. **The clash pre-check is for unscoped releases only.** `kpp --exports` lists a release's top-level names, and the
   registry stores the list with every release. For an unscoped one, `kpp add` checks the list against the program and
   the other unscoped libraries and refuses with the message the compiler would give, before editing anything:
   `logging 2.1.0 is unscoped and declares 'Logger' (logging/Logger.kpp:3), which the program also declares
   (src/log.kpp:5)`. Its page lists the known clashes with other unscoped libraries. A scoped release's list is stored
   too, for the page's exported names and for the version rules of [Library options](#library-options). Not built yet.
3. **Clashes with the standard library:** an unscoped library declaring `Pair` cannot be published for a kpp whose
   stdlib has `Pair`, and the stdlib's new names are checked against the most used unscoped libraries before a kpp
   release, so a compiler update does not break programs without notice. Scoped libraries cannot clash with the
   stdlib. Not built yet.
4. **Authors of unscoped libraries** are asked to keep names specific: publishing warns about generic names on a short
   list (`Node`, `Item`, `Data`, `Logger`, `Config`, `Error`, `Result`...). Not built yet.

## C dependencies

C is the only interop, so many useful libraries are a kpp face over C code. A library brings C in one of four ways:
1. **System libraries** (`kernel32`, `ssl`): named in its build.kpp (`lib.systemLibrary("ssl", Platform::FreeBSD)`),
   no files (build.md, "kpp libraries").
2. **Ports:** a C or C++ library converted to kpp by kpp's converter, released as kpp source with upstream's public C
   headers (`include/`, `cInclude`) for C code that calls it. The game's libraries are published this way ([The
   libraries the game uses, on kpp.net](#the-libraries-the-game-uses-on-kppnet)).
3. **C or C++ source compiled by kpp:** the release holds the C and C++ files and their headers, and kpp compiles them
   with its bundled clang from the short list of entries a project's C library has, with no free-form flags
   ([build.md](build.md), "C and C++ libraries"), its optimization following the program's configuration, and caches
   the objects by their content's hash. No CMake and no scripts: the library's author writes the list of files. Not
   built yet: C libraries (`cLibrary`) in a used library are an error.
4. **Prebuilt binaries** (`.lib`, `.dll`, for SDKs without source): a kind of library of its own, allowed per target,
   each file hashed, a `.dll` copied next to the executable. The release and every program using it are marked
   **binary** on its page and in build.lock, and the first publication of a binary waits for the admin's review. Not
   built yet: a release is source, so `kpp publish` refuses a prebuilt binary.

**C names are global:** two libraries each bundling zlib's C would clash, or link one copy over the other. So a C
library is a registry library of its own (`zlib`), and the kpp faces use it, so a program has one zlib. Its version is
upstream's, with the package revision counting the conversions of it.

## Versions, resolution and the lockfile

- **Versions:** `major.minor.patch`, as semver's. A new major is a new set of names in practice (the one global
  scope), so it is published as a new version of the same library, and the program moves to it as a whole.
- **The package revision:** a port's version is upstream's release number as three numbers (opus 1.4 is 1.4.0; a dated
  one such as re2 is YYYY.M.D; one without releases takes the date of the commit converted), and `#N` counts the
  conversions of that release (`zlib 1.3.2#1`, then `#2`: a converter change, a recipe fix, a licence file added).
  Releases order by version, then revision (`zlib 1.3.2#1` after `1.3.2#0`, before `1.3.3#0`); a requirement names
  upstream's version (`use("zlib", "1.3")`), and build.lock pins the revision. A revision adds and does not break:
  `kpp publish` refuses one that takes away an option of the version's last revision or changes its type, unless a kpp
  language change forces it (`--breaking`, which the index records). kpp's own libraries keep revision 0. Not built
  yet: the exported names compared too, and `kpp update` reporting a breaking revision with the names it changed.
- **Pre-releases:** a version may end in semver's pre-release suffix, `2.0.0-beta.1`, for a release that is not stable
  yet. They order as semver's (`2.0.0-alpha`, `2.0.0-beta.1`, `2.0.0-beta.2`, `2.0.0-rc.1`, then `2.0.0`), and a
  port's revision follows the suffix (`2.0.0-rc.1#1`). A build takes a pre-release only where a `use()` names it
  (`use("json", "2.0.0-beta.1")`): minimal version selection skips every other one, so a new pre-release changes no
  program that did not ask for it, and build.lock pins one as any release. `kpp update` moves a library on a
  pre-release to the newest pre-release or release of that version, and never moves a library on a release onto a
  pre-release. The checks that a release takes nothing away (exported names, options) do not hold a pre-release, and
  kpp.net's page of a library lists its pre-releases apart from its releases.
- **Below 1.0.0** a library is unstable as a whole: a `0.minor` counts as a major wherever these rules name one (`0.4`
  may break the programs of `0.3`, as cargo's caret requirements treat it), and 1.0.0 is a library's first stable
  version. Not built yet, with the pre-releases: `kpp publish`, a store's index, build.lock and `use()` refuse a
  version with a suffix, and `kpp update` moves a library from `0.3` to `0.4`.
- **Requirements:** a `use()` states a minimum (`use("json", "1.4")`), and a library states the lowest kpp it compiles
  with (`minimumKpp`). Not built yet: the next major version as a minimum's upper bound (`use("json", "1.4")` never
  takes 2.0, as with cargo's caret requirements; `kpp update` already stays within a major); `!`, a library that does
  not work with another, for clashes and known breakage; and `?`, an optional library, which needs a program to know
  at compile time whether the library is there (a generated `config::has_json` constant would do it).
- **Resolution: minimal version selection.** Each library gets the lowest release at or after the highest of the
  minimums required anywhere in the graph, build.lock's release counting as one, and of that version its last
  revision; a `use()` with no minimum of a library build.lock has no line for takes the newest release. One version
  per library is what kpp needs anyway; minimal version selection needs no solver, is deterministic, and a new release
  changes nothing until someone runs `kpp update` (build.md, "build.lock and the copies"). Not built yet: a conflict
  (minimums in two majors, or a `!`) as an error that names the chain of requirements.
- **The lockfile,** `build.lock`, committed: each library's version and revision, tree hash and the registry it came
  from. With minimal version selection it is not needed to pick versions; it is needed to detect a changed archive and
  to pin a yanked release. kpp checks a release's archive and files against the index and the tree hash when it
  unpacks it into its cache. A project's own copy of a release, in `libraries/NAME`, is not compared: the project may
  change it, and build.lock records which release it came from.
- **Yanking:** a maintainer marks a release yanked, with a reason; a new resolution skips it, build.lock's yanked
  release is still built, and kpp prints the reason. A release is deleted only by kpp.net's admin, for malware or
  legal reasons, recorded publicly; a removed release's name and number are never used again. Not built yet: `kpp
  yank`.
- **The built program remembers:** kpp embeds build.lock's content (names, versions, hashes) in the executable as a
  read-only section, and `kpp sync --from program.exe` restores the exact libraries a binary was built with, for
  reproducing a crash report. Not built yet.

## The commands

All of this is a part of kpp: one tool, whose compile server holds the program. build.md has the forms of the built
ones, `kpp vendor`, `kpp diff`, `kpp update` and `kpp publish` ("build.lock and the copies", "Publishing a library").
Adding a library is writing `project.use("json");` in build.kpp: the next build resolves the releases and writes
build.lock (build.md, "Adding a library").

Not built yet:
- `kpp add json` (or `json@1.4`): looks the library up in the index, resolves, checks an unscoped library's clashes
  and downloads into the cache, **then** inserts `project.use("json");` after the project's last `use` call (kpp
  parses kpp code, so it knows where that is) and prints the library's options. `kpp remove json` takes the line out.
- `kpp sync`: makes the cache match build.lock, as every build does for the releases it needs.
- `kpp search`, over the index.
- `kpp owner` and `kpp yank`: a library's maintainers added, removed and listed; a release yanked with a reason;
  signed as `kpp publish` is.
- `kpp publish` sending a release to kpp.net, and a build downloading one from it.

## Library options

A project that adds a library learns which values the library needs from it, with their defaults. A library declares
each option in its build.kpp with a type, a default and a description, `lib.option("debug", false, "Checks every
call's arguments")`, and its code reads it as `config::zlib::debug` ([build.md](build.md), "Library options"). The
registry carries them:
- **The index lists each release's options:** name, type, default (a JSON value) or *required* for one without a
  default, a string option's values, and the description ([kppnet/registry/layout.md](../kppnet/registry/layout.md)).
  `kpp publish` takes them from the library's build.kpp through kpp itself, so the index can never disagree with what
  the build sees.
- **The library's page** shows an Options table for the version shown (name, type, default or *required*,
  description), next to the exported names, and marks what changed from the previous version. Not built yet.
- **`kpp add`** prints, after adding, every option of each library new in the program (the ones it uses included): the
  required ones first, as what the program must set before it builds, then the rest with their defaults. Not built
  yet. `kpp options` lists every library option of a project, and the build's error for a required option nothing sets
  names the library, the option, its type and its description (build.md).
- **`kpp update`** prints the options that the new versions add, remove or change.
- **Options follow the version rules.** Within one major version, a release may add options with defaults and change
  descriptions. Adding a required option, removing or renaming one, changing its type, or changing a default breaks
  the programs that use it, so publishing refuses it outside a new major, as it refuses an exported name taken away.
  Built: `kpp publish` refuses a revision that takes away an option of its version's last revision or changes its
  type. Not built yet: the rest, across the versions of a major.

## Hosting on kpp.net

kpp.net is kovarex's domain, at NearlyFreeSpeech.NET (NFS), and the home of kpp's site, its library registry and its
repositories: it serves the compiler (its sources and releases) and the libraries. GitHub is only a mirror: nothing
may depend on it, and moving to another host must stay possible. The site and the registry are written in kpp
([below](#the-website-and-the-library-provider-in-kpp)). kpp-net's
[RUNBOOK.md](https://github.com/kovarex/kpp-net/blob/master/RUNBOOK.md) sets kpp.net up, step by step: the site exists
at NFS, and its other steps have not run yet.

### What NFS offers

What NFS's own pages say; what they leave open is a question for NFS support (kpp-net's README.md, item 4), and
RUNBOOK.md's step 2 reads the rest over SSH:
- **FreeBSD** on 64-bit AMD servers. A site's "realm" is its whole OS, language and application set; the recommended
  setting upgrades it about every six months. The FreeBSD version: unconfirmed (kpp builds for FreeBSD 14.3).
- **Web sites only:** only HTTP(S) is reachable from outside, and supporting services (a database) are allowed to a
  limited extent. kpp.net's site is of the type Apache 2.4 Generic: static files, CGI, daemons and proxies.
- **Programs of one's own:** NFS provides C and C++ compilers for CGI programs (which ones: unconfirmed), and an
  uploaded FreeBSD executable runs as well (unconfirmed).
- **CGI:** any executable named `.cgi`. CGI processes and single SSH commands get 2 to 5 minutes of CPU, and are
  killed for running too long or for behaving like daemons.
- **Daemons:** a long-running process set up in the site's panel, which a proxy maps a base path of the site to (its
  TCP port, 1024 to 65535). NFS's front end terminates TLS for the site, its proxies included, with automatic Let's
  Encrypt certificates, so a daemon speaks plain HTTP. A daemon's memory limit: unconfirmed.
- **SSH:** a shell, with Ed25519 keys in the member's keychain. Automated access must use a key and is allowed only
  for backups (at most daily) and uploads (under one file per five minutes on average).
- **Git:** not in NFS's documentation; its members keep bare repositories under `/home/private` and push to them over
  SSH, so git is there (unconfirmed).
- **Databases:** MariaDB processes, reachable only from NFS's sites. Whether SQLite's file locking is safe on the
  site's storage: unconfirmed.

### Git: canonical on kpp.net, pull requests on GitHub

- **The repositories** are bare git repositories in the site's private area (`/home/private/git/kpp.git` ...), and
  every push goes there first. GitHub is the mirror where pull requests and issues happen. Not set up yet: everyone
  pushes to GitHub until RUNBOOK.md's step 5.
- **kpp.git** holds the compiler, the standard library, projectlib, the tools, the docs and the official libraries
  (`libraries/`), whose releases are cut from their directories (the tree hash covers only the library's directory). A
  library moves to a repository of its own, `libraries/<name>.git`, once its interface settles or it has maintainers
  of its own; until then a change to the compiler and to a library lands as one commit, and run_tests builds and tests
  every library with every compiler change. kpp.net's service is a repository of its own,
  [kovarex/kpp-net](https://github.com/kovarex/kpp-net), and so is each port; the store's format stays in kpp
  (`kppnet/registry/`), beside the client that reads and writes it. Third-party libraries live wherever their authors
  keep them, or nowhere: kpp.net takes releases. The game's source is not on kpp.net.
- **Mirroring to GitHub,** one of two ways, as NFS allows:
  1. a `post-receive` hook on kpp.net pushes each update to GitHub with a deploy key, if NFS lets a site open outbound
     connections (unconfirmed). Clients then push to kpp.net only, and a GitHub ruleset lets only that deploy key
     update branches: GitHub's merge button then fails, so a pull request is merged only by a push through kpp.net;
  2. otherwise every clone's `origin` has two push URLs, kpp.net first and GitHub second (`git remote set-url --add
     --push origin ...`), and one `git push` updates both. kpp.net stays the original, being pushed first; a push that
     fails at GitHub is repeated, and GitHub's merge button is left alone by convention.
- **The workflow** ([CONTRIBUTING.md](../CONTRIBUTING.md)): a contributor forks on GitHub and opens a pull request,
  where review and issues happen; a maintainer fetches the branch, merges or rebases it locally and pushes it to
  kpp.net; the mirror updates GitHub, which shows the pull request as merged, since its commits are on master. Nothing
  on GitHub is needed to build: the code is in every clone and on kpp.net.
- **Open:** NFS allows unattended SSH only for daily backups and occasional uploads, so whether automated pushes, many
  a day, may go to kpp.net is a question for NFS (kpp-net's README.md, item 4). If they may not, they go to GitHub,
  and kpp.net pulls GitHub once a day: a copy, not the original.
- **Backups:** the git data is in every clone and on GitHub; the registry's files and the site's database are pulled
  once a day over SSH, which NFS allows for backups (kpp-net's `backup/`).

### CI

CI runs on GitHub Actions, and ci.yml runs on Forgejo Actions too ([build.md](build.md), "GitHub Actions and Forgejo
Actions"). NFS cannot be a CI runner: it has no Windows, it is web-only, and it kills long-running processes that are
not web servers. Each green master run puts kpp's packages on kpp.net (build.md, "Continuous integration":
`publish.ps1`'s kpp.net path, skipped until its credentials are set), which is then the copy installers and projects'
CI read; the GitHub release stays as a convenience. A forge on kpp.net comes later, only if NFS can run one; its CI
would still need runners of its own, for Windows, Linux, macOS and FreeBSD.

### The website and the library provider in kpp

kpp.net's site and its registry are kpp programs, in kovarex/kpp-net, and the libraries they use are kpp's official
libraries, the first ones the registry hosts. kpp-net's CI runs kppsite's tests on Linux, Windows and FreeBSD 14.3,
NFS's system. They come in three stages:

**Stage 1: static files.** NFS's Apache serves files, and the site and the registry's public part are all files:
- `kppsite` (kpp-net's site/) writes the site as HTML: kpp's documents and libraries from their Markdown, a page per
  library with its releases from the store's index, and a list of the libraries as JSON, which a search in the browser
  filters. Its output is uploaded over SSH, which NFS allows as an upload.
- The registry's store is static files too (layout.md), which `kpp publish --store DIR` writes into a directory.

**Stage 2: CGI.** CGI is the smallest step on a host: the program reads the environment and its standard input, writes
the response to its standard output and exits, with no sockets and no threads; Apache in front handles TLS, HTTP and
process limits.
- `registry.cgi` (kpp-net's registry/) takes releases over HTTPS from `kpp publish`, so uploads leave SSH and its
  automation limit. It checks them ("How it fits together" [above](#the-libraries-the-game-uses-on-kppnet)) and
  writes the store and the public log; each release is signed with a maintainer's SSH key, which it checks itself
  (SSHSIG, Ed25519), so it keeps no passwords and no API tokens. Not built yet: yanks and changes of maintainers
  through it, and CI's uploads.
- `site.cgi` serves what cannot be precomputed: search on the server, download counts, pages of a version built on
  demand. Not built yet.

State lives in the store's files. Open: the database where one is needed (download counts), SQLite compiled from its C
source by kpp or an NFS MariaDB process (the `mariadb` library), and whether SQLite's locking is safe on NFS's
storage.

**Stage 3: a daemon.** A kpp HTTP/1.1 server (the `http` library's) runs as an NFS daemon, and NFS's proxy forwards to
its port and terminates TLS. It holds the index in memory, keeps connections alive, needs no process per request, and
serves the site too. Not built yet.

**The libraries they use,** each scoped by its name (`json::`, `html::`; design.md 16), in
[libraries/](../libraries/README.md): json, markdown, html (templates that escape by context, checked at compile time)
and url, which kppsite uses; sha256 (the tree hash, HMAC-SHA-256 and a constant-time compare), base64, net (TCP), http
(requests and responses, forms, CGI and a small server), mariadb, bcrypt and httpclient (HTTPS through the system's
client). NFS terminates TLS, so the site's programs need none of their own. Not built yet: json's typed
(de)serialization of structs by compile-time iteration over their fields, and compressed archives (`kpp publish`
stores its files; kpp reads deflated ones).

## Security and moderation

- **Nothing runs when a library is added or built:** a library has no build script and no install hook (its build.kpp
  is interpreted and declares no steps), and compile-time evaluation has no I/O and calls no C. This stays a rule: a
  feature that lets compile-time code read files (embedding assets) is limited to the library's own directory.
- **What remains:** a malicious library's code runs when the program runs, and a prebuilt binary is opaque. So
  releases are source, the **binary** mark shows everywhere, and every change between two releases is a diff a person
  can read (`kpp diff` shows a copy's). A port's conversion can be made again from upstream's archive
  (`tools/ports/convert.py --check`), and a release cut from a repository can be built by its CI from a tagged commit,
  so the archive is what the repository holds.
- **Names:** the first publication of a name close to an existing one (an edit distance of 1 to 2 after dropping `_`,
  digits for letters) waits for the admin's review; some names are reserved (`kpp`, `std`, the standard library's
  packages, `factorio`, `wube`); a name with no release for a year can be reclaimed on request. Not built yet.
- **Integrity:** the tree hash in the index and in build.lock, with HTTPS. Not built yet: a transparency log over the
  index, as Go's checksum database, or signed index files, so a compromised mirror cannot serve other bytes.
- **Publishing:** each release signed with a maintainer's SSH key in OpenSSH's signature format, which kpp.net checks
  against the library's maintainers and keeps beside the release. A hardware key (ed25519-sk) is the second factor
  where a maintainer wants one, and CI gets a key of its own, a maintainer of that one library. Built: `registry.cgi`'s
  check of a signature by an Ed25519 key (kpp-net's registry/README.md). Not built yet: hardware keys' signatures
  there; short-lived keys per CI job, as crates.io's trusted publishing; a list of security advisories and
  `kpp audit`. A maintainer registers, and adds each computer's key, with `kpp login` (build.md, "Publishing a
  library"), the address proven by the code kpp.net mails there; a lost key is removed on the account page, signed in
  with such a code.
- **Moderation:** reports from users and automated checks; the admin removes malware and bans maintainers, each
  recorded in the public log, and reviews a new name close to an existing one and a library's first binary.

## Mirrors, offline and private registries

- A release is identified by its content's hash, so any copy of it is as good as the registry: kpp's cache, a mirror,
  a project's copy, a store in a directory. A build never touches the network unless build.lock names a release that
  is not in the cache.
- **Mirrors:** a mirror is a static copy of the store (a copy of its files and a file server). Not built yet: kpp
  trying the mirrors a configuration lists before kpp.net.
- **Private registries** (a company's): a store in a private directory or on a share, named in the user's or the
  project's configuration; a library's name resolves in the first registry that has it, and a project can pin a
  library to a registry, so that a public library with the name of a private one cannot take its place (dependency
  confusion). Built: one registry, over HTTPS or a store in a directory (`--registry URL|DIR`), which build.lock names
  for each release. Not built yet: several registries, and the configuration that names them.

## Licensing

**What is under which licence:**
- **kpp:** the compiler, the standard library, projectlib, the tools, kppnet, the documentation and the official
  libraries in `libraries/` are under **Apache-2.0 WITH LLVM-exception**, as LLVM and clang are, and so is kpp.net's
  service (kovarex/kpp-net). The canonical text is [LICENSE](../LICENSE): LLVM's LICENSE.TXT, whose Apache part is
  SPDX's Apache-2.0 word for word.
  - The exception's first paragraph is why this variant: a program compiled with kpp contains compiled parts of the
    standard library, and the exception lets those be distributed without Apache's conditions 4(a), 4(b) and 4(d). So
    users owe no copy of the licence, no notices and no attribution for the programs they build.
  - Its second paragraph removes Apache 2.0's incompatibility with GPLv2 for combined software.
- **No NOTICE file,** as LLVM has none: under section 4(d) every redistributor would have to carry a NOTICE file's
  text.
- **Contributions** come in under the same licence, as GitHub's Terms of Service license every contribution to a
  repository under the repository's licence (inbound = outbound, [CONTRIBUTING.md](../CONTRIBUTING.md)). There is no
  sign-off, no copyright assignment and no contributor licence agreement, so contributors keep their copyright, and
  relicensing kpp would need every contributor's consent; Apache 2.0 allows every use as it is.
- **Third-party code keeps its licence and notices:** the JSONTestSuite data in the json library's tests (MIT, its
  licence file beside it), and the converted C libraries (zlib, SDL, curl, ogg, vorbis, opus, re2, imgui, stb).
- **The game's source** is Wube's and has no open licence: it stays private and off kpp.net. In this repository,
  `programs/factorio/` (the overrides derived from the game's source, and the interfaces to its libraries) is
  unlicensed, all of it, scripts and tests included; LICENSE lists it as not covered.

**What the registry requires of a library:**
- Every release states an SPDX licence expression in its build.kpp (`license`), and its archive holds the licence
  texts (a LICENSE, LICENCE or COPYING file at its top). `kpp publish` checks the expression's form and refuses a
  release without the text. Not built yet: each identifier checked against SPDX's list.
- **Official libraries** (`libraries/`, maintained with kpp) are Apache-2.0 WITH LLVM-exception. A kpp face over a
  third-party C library is ours, and the bundled upstream code keeps its licence, so such a library's expression names
  both: `Zlib AND Apache-2.0 WITH LLVM-exception`.
- **Other libraries** may use any OSI-approved licence, or one equivalent to the public domain (CC0, Unlicense). The
  library's page shows the licence, and `kpp add` names it, with a notice when it is copyleft (GPL, LGPL, MPL), so
  that nobody adopts one by accident. Not built yet; `kpp update` names a licence that changed.
- **Converted third-party libraries** carry upstream's licence files and every notice verbatim, and the release names
  upstream's version and URL (`upstream()`). Their notices, unlike the standard library's, must ship with the programs
  that use them (zlib's need not, MIT's and BSD's must). So every build writes `build/<configuration>/licenses.txt`:
  the license texts of every library in the program with a notice requirement ([build.md](build.md), "licenses.txt").
- **Their conversion recipes** are in the ports' repositories, and the scripts every port shares in `tools/ports/`,
  under Apache-2.0 WITH LLVM-exception. A port's expression names upstream's licence and ours, which covers its
  build.kpp, README.md, recipe and tests: `Zlib AND Apache-2.0 WITH LLVM-exception`.

**What the licence protects:** section 2 grants every recipient a perpetual, irrevocable copyright licence, so once
kpp is published nobody can take away anyone's right to use, change and distribute the published code, its author's
included; section 3 grants a patent licence from every contributor for their contributions, which anyone who sues
claiming that kpp infringes a patent loses. Section 6 grants no rights to trademarks: anyone may fork kpp, and the
licence neither stops nor allows them to call their fork kpp. The name is protected only by trademark law, which is
strongest with a registration; the domain kpp.net is protected by its registration, and the service by kovarex's
accounts at NFS and GitHub. Open: a registration of the name as a trademark, and a trademark policy.
