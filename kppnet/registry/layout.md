# The registry's file store on kpp.net

Every file kpp downloads comes from here: library releases, the files CI needs from third parties,
and kpp's own releases. All of it is static files that NFS's Apache serves from the site's
`/home/public/registry/` as https://kpp.net/registry/. There is no server code in stage 1, so a
mirror is just a copy of this directory on any web server. Library releases are written only by the
registry's CGI program, `registry.cgi` (github.com/kovarex/kpp-net, registry/), from `kpp publish`
requests signed with a maintainer's SSH key; `kpp publish --store DIR` writes the same files into a
directory, and kpp reads such a store with `--registry DIR` and a registry over HTTPS with
`--registry URL` (docs/build.md, "build.lock and the copies"). kpp's own packages and `mirror/` keep
CI's upload over SSH (`publish.ps1`). Design: [docs/library-registry.md](../../docs/library-registry.md), "Hosting
on kpp.net" and "The libraries the game uses, on kpp.net".

```
https://kpp.net/registry/
  .htaccess                   cache headers (below)
  index/
    config.json               {"format": 1, "hash": "sha256-tree", "archives": "https://kpp.net/registry/archives/",
                               "publish": "https://kpp.net/registry.cgi/publish"}
    <name>.json               one file per library: every release (below); the only files that change
  archives/
    <hh>/<hex>.zip            a release's files; <hex> is its tree hash, <hh> its first two digits
    <hh>/<hex>.manifest       the manifest the tree hash is the SHA-256 of (tree_hash.py)
    <hh>/<hex>.exports        its top-level names (kpp --exports): the clash check before download, for unscoped releases
    <hh>/<hex>.sig            the publisher's signature, in OpenSSH's format, over the release's name, version, revision and tree
                              (the text below)
  log/
    <yyyy>-<mm>.jsonl         every publish, yank, owner change and removal, one JSON line each (who, what, when, the tree); append only
  mirror/
    <sha256>/<file name>      third-party files CI and builds download (SDL3-devel-3.4.18-VC.zip...),
                              named by the SHA-256 of the file itself
  kpp/
    releases/<version>/       kpp's own packages: kpp-<version>.zip, kpp-<version>-setup.exe, kpp-vscode.vsix
    latest.json               {"version", "commit", "zip", "sha256"}: what GitHub's "latest" prerelease is today;
                              "zip" is relative to registry/kpp/ (releases/<version>/kpp-<version>.zip)
```

**A release in `index/<name>.json`:**

```json
{
  "name": "json",
  "releases": [
    {
      "version": "1.4.2",
      "revision": 0,
      "tree": "sha256-tree:3f9c...",
      "archive": "archives/3f/3f9c....zip",
      "archive_sha256": "9a1b...",
      "size": 48213,
      "kpp": "0.2",
      "license": "Apache-2.0 WITH LLVM-exception",
      "targets": ["windows", "linux", "freebsd"],
      "unscoped": false,
      "dependencies": [{"name": "zlib", "min": "1.3.1"}],
      "options": [
        {"name": "debug", "type": "bool", "default": false, "description": "Checks every call's arguments"},
        {"name": "max_depth", "type": "int", "required": true, "description": "Deepest nesting the parser accepts"}
      ],
      "published": "2026-11-12T10:31:07Z",
      "commit": "8d0c...",
      "publisher": "kovarex",
      "signature": "archives/3f/3f9c....sig",
      "checks": [{"kpp": "0.2.2100", "target": "windows", "result": "pass"}],
      "yanked": null
    }
  ]
}
```

**`.htaccess`** (NFS's Apache reads it; archives and mirrored files never change, the index does):

```apache
Options -Indexes
<If "%{REQUEST_URI} =~ m#^/registry/(archives|mirror|kpp/releases)/#">
  Header set Cache-Control "public, max-age=31536000, immutable"
</If>
<If "%{REQUEST_URI} =~ m#^/registry/(index/|log/|kpp/latest\.json)#">
  Header set Cache-Control "public, max-age=60"
</If>
```

**Rules.**
- A library version is `name` + `version` + `tree`, and build.lock records all three. kpp downloads
  `archive` from kpp.net (or a configured mirror), unpacks it, recomputes the tree hash and refuses
  a mismatch. It never downloads from GitHub.
- Write once: `tree_hash.py pack` skips an archive already in the store (the same hash is the same
  content) and never replaces one. Every upload keeps what is there. CI's
  `tools/release/publish.ps1` uses OpenSSH's ssh and scp, since Windows runners have no rsync. It
  skips a file whose path exists (`test -e`), copies to a temporary name and moves it into place
  with `mv -n`. Only `kpp/latest.json` is replaced, by a rename. A maintainer's upload from
  PC-PRACOVNA may use `rsync --ignore-existing`, which follows the same rule. A release's entry in
  the index changes only to set `yanked` (a reason string) and to add the check job's results
  (`checks`).
- Fields of 2026-12-03: `revision` is the package revision (`zlib 1.3.2#1` is version 1.3.2,
  revision 1; kpp's own libraries keep 0); a port's entry also has `upstream` (`{"name", "version",
  "url", "sha256"}` of upstream's archive) and `converter` (the kpp version whose converter wrote
  its sources); `license` is the SPDX expression; `targets` the platforms the release supports
  (windows, linux, mac, freebsd; absent: every one); `summary`, `homepage`, `repository` and
  `authors` the library page's (each absent when build.kpp gives none); `publisher` the maintainer
  who signed it, and `signature` the `.sig` file; `checks` what kpp's CI found building the release
  with a newer kpp, which never removes it.
- Publishing (`registry.cgi`): a maintainer's `kpp publish` sends the release in one HTTPS request, a
  `multipart/form-data` POST to `config.json`'s `publish` of three parts: `release`, a JSON object of the
  release's `name`, `version`, `revision` and `tree` and the index entry's fields the release gives
  (`kpp`, `license`, `targets`, `unscoped`, `dependencies`, `options`, `summary`, `homepage`,
  `repository`, `authors`, `upstream`, `converter`, `breaking`); `archive`, the zip; `signature`, the
  `.sig`. The answer is text: 200 and what was done (`published zlib 1.3.2#1 (sha256-tree:...) by
  kovarex`), or another status and `error: ` with the reason (400 a malformed release, 403 a signature or
  a maintainer refused, 409 a release that is not after the last, 413 too large). A release kept back until
  its publisher confirms it is a 200 with the header `kpp-publish: pending` and what it waits for; the
  code the registry mailed the publisher confirms it, in an `application/x-www-form-urlencoded` POST to
  `publish` + `/confirm` of `name` (the library's) and `code`, answered as a publish is (403 a wrong code).
  kpp login's requests go beside `publish` (its last `/publish` left out): `.../login/code` with `email`
  mails a code to the address, and `.../login/key` with `email`, `code`, `key` (an OpenSSH public key line),
  `computer` and, for an address no account has, `name` adds the key to the address's account (404 when
  no account has the address and no `name` came). The program checks the signature against the name's maintainers
  (the first publisher of a new name owns it), a version and revision above the last, the archive's
  tree hash, a licence file and an SPDX `license`, no prebuilt binary unless the library is marked
  binary, a size limit, and that no exported name or option of the previous revision is gone. Then it
  writes the archive, its manifest, exports and signature, then the index entry, then the log line.
- The signature (`kpp publish`, docs/build.md "Publishing a library", 2026-12-03) is `ssh-keygen -Y sign`'s
  in the namespace `kpp-release`, over this text, a line each, LF line ends:

  ```
  kpp release 1
  name zlib
  version 1.3.2
  revision 1
  tree sha256-tree:3f9c...
  ```

  `ssh-keygen -Y verify -f ALLOWED_SIGNERS -I MAINTAINER -n kpp-release -s <hex>.sig < TEXT` checks it.
- A store in a directory (`kpp publish --store DIR`; a build reads one with `--registry DIR`): the same files, its
  `config.json` with `"archives": "archives/"` (relative to the store) and no `publish`, each entry's `publisher` the
  signing key's fingerprint (`SHA256:...`) where kpp.net names the maintainer, and `"breaking": true`
  on a revision `kpp publish --breaking` published. Archives are stored zips until kpp's downloads
  compress them; `.exports` is not written yet (`kpp --exports` is not built), nor `commit`. Reading it, kpp
  takes `index/NAME.json` (`config.json`'s `format` must be 1), unpacks a release's `archive` (a path in
  the store; stored or deflated entries) after checking its `archive_sha256`, and checks the files' tree
  hash against the entry's `tree`; it skips `yanked` and `removed` releases when it chooses one, and
  does not check `.sig`. It reads a registry over HTTPS the same way, downloading `index/config.json`
  and `index/NAME.json` from its URL, and a release's `archive` from the URL plus that path.
- `unscoped` is true when the library's build.kpp says `lib.unscoped = true` (docs/design.md
  section 16): its names are bare instead of `json::...`. The library page shows it.
- `options` are the library's build.kpp options for that release (docs/library-registry.md,
  "Library options"): `default` is the option's value as JSON; an option without a default has
  `"required": true` and no `default`.
- Removal (malware, legal) deletes the archive and keeps the index entry with `"removed": "<reason>"`,
  so the version number is never reused.
- `tree_hash.py verify` recomputes every archive's hash; the daily backup pull runs it on its copy.
- `mirror/` holds what CI used to download from github.com (`ci.yml`'s SDL3 headers, which it now
  fetches from here by SHA-256, with github.com as the fallback). CI's
  `publish.ps1 -Mirror -KppNet <user@host> -Files F` puts a file there. `tree_hash.py mirror FILE
  STORE` does the same into a local copy of the store.
