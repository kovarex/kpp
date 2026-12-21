#!/bin/sh
# test-deploy.sh PACKAGE [DATABASE]: kpp-deploy.sh against a package (PACKAGE and PACKAGE.sha256) in a
# made-up server: PUBLIC, STATE and the configuration under a new directory, DATABASE the client
# command of a scratch database (its migrations' table is dropped first), none for an app without one.
# Checks: an install refused without the migrations' table and with pending migrations, then --migrate
# (without a database: --mark-applied and a package with a migration refused, then an install); the
# program installed with mode 755 and its smoke tests; kpp-deploy.conf beside the script read; a broken
# program put back by itself; --rollback; a wrong SHA-256; --if-new against releases in a made-up GitHub
# (file:// URLs): the latest installed, then nothing and no output while it is installed, a broken one
# rolled back once and not tried again. The last line says ALL PASSED or what failed. gorating's and kpp-net's CI run it in their FreeBSD VMs; it runs on Linux too.
#   sh test-deploy.sh gorating-site.tar.gz "mysql -h 127.0.0.1 -u gorating -pX gorating_kpp_tests"
#   TEST_DEPLOY_APP=deploy/kpp-deploy.conf sh test-deploy.sh kpp-net-site.tar.gz
# The app's values come from TEST_DEPLOY_APP, its kpp-deploy.conf (none: the script's own, gorating's);
# its configuration from TEST_DEPLOY_CONFIG or GORATING_TEST_CONFIG, a file copied in (none: the app
# has no configuration file).
package=$1
database=${2:-}
here=$(cd "$(dirname "$0")" && pwd)
root=$(mktemp -d)
failed=0
check() # WHAT COMMAND...: the command must succeed
{
  what=$1; shift
  if "$@" > "$root/out.txt" 2>&1; then echo "ok   $what"; else echo "FAIL $what:"; sed 's/^/    /' "$root/out.txt"; failed=$((failed + 1)); fi
}
refused() # WHAT TEXT COMMAND...: the command must fail saying TEXT
{
  what=$1; text=$2; shift 2
  if "$@" > "$root/out.txt" 2>&1; then echo "FAIL $what: it succeeded"; sed 's/^/    /' "$root/out.txt"; failed=$((failed + 1))
  elif grep -q "$text" "$root/out.txt"; then echo "ok   $what"
  else echo "FAIL $what: no \"$text\" in:"; sed 's/^/    /' "$root/out.txt"; failed=$((failed + 1)); fi
}
sha() # FILE: its SHA-256
{
  if command -v sha256 > /dev/null 2>&1; then sha256 -q "$1"; else sha256sum "$1" | cut -d' ' -f1; fi
}
# A copy of the package with one change: CHANGE runs in its unpacked folder (DIR/TOP); NAME.tar.gz and
# its .sha256 land in DIR.
variant() # DIR NAME CHANGE
{
  mkdir "$1" && tar -xzf "$package" -C "$1" && (cd "$1/$top" && eval "$3") && (cd "$1" && tar -czf "$2.tar.gz" "$top") &&
    sha "$1/$2.tar.gz" > "$1/$2.tar.gz.sha256"
}

# The app's values, as kpp-deploy.sh takes them; the made-up server's after them.
PROGRAM=gorating.cgi
REPOSITORY=kovarex/gorating
ASSET=gorating-site.tar.gz
app=""
if [ -n "${TEST_DEPLOY_APP:-}" ]; then
  app=$(cd "$(dirname "$TEST_DEPLOY_APP")" && pwd)/$(basename "$TEST_DEPLOY_APP")
  . "$app"
fi
config=${TEST_DEPLOY_CONFIG:-${GORATING_TEST_CONFIG:-}}
mkdir -p "$root/public" "$root/state"
if [ -n "$config" ]; then
  cp "$config" "$root/config.json" && chmod 640 "$root/config.json"
fi
group=$(id -gn)
{
  [ -n "$app" ] && cat "$app"
  echo "PUBLIC=$root/public"
  echo "STATE=$root/state"
  if [ -n "$config" ]; then echo "CONFIG=$root/config.json"; else echo "CONFIG="; fi
  echo "CONFIG_GROUP=$group"
  echo "DATABASE=\"$database\""
  echo "GITHUB=file://$root/github"
  echo "GITHUB_API=file://$root/github-api"
} > "$root/deploy.conf"
export DEPLOY_CONF="$root/deploy.conf"
deploy="sh $here/kpp-deploy.sh"
top=$(tar -tzf "$package" | head -n 1 | cut -d/ -f1)

if [ -n "$database" ]; then
  echo "DROP TABLE IF EXISTS deploy_migration" | $database || { echo "FAIL the scratch database ($database)"; exit 1; }
  refused "no migrations' table" "no deploy_migration table" $deploy --from "$package" v1
  check "--mark-applied, none" $deploy --mark-applied
  refused "pending migrations" "needs these migrations" $deploy --from "$package" v1
  [ ! -f "$root/public/$PROGRAM" ] && echo "ok   nothing installed while refused" || { echo "FAIL a refused install wrote the program"; failed=$((failed + 1)); }
  check "--migrate and install v1" $deploy --migrate --from "$package" v1
else
  refused "--mark-applied, no database" "has no database" $deploy --mark-applied 001-x.sql
  variant "$root/migrating" migrating 'echo "migration 001-x.sql" >> MANIFEST'
  refused "a package with a migration, no database" "has migrations" $deploy --from "$root/migrating/migrating.tar.gz" v0
  [ ! -f "$root/public/$PROGRAM" ] && echo "ok   nothing installed while refused" || { echo "FAIL a refused install wrote the program"; failed=$((failed + 1)); }
  check "install v1" $deploy --from "$package" v1
fi
mode=$(ls -l "$root/public/$PROGRAM" | cut -c1-10)
[ "$mode" = "-rwxr-xr-x" ] && echo "ok   the program's mode" || { echo "FAIL the program is $mode"; failed=$((failed + 1)); }
# Every file of the package's public/ in PUBLIC (gorating's CSS and JS are named by their contents).
missing=$(cd "$root/state/releases/v1/site/public" && find . -type f | while read -r file; do [ -f "$root/public/$file" ] || echo "$file"; done)
[ -z "$missing" ] && echo "ok   the static files" || { echo "FAIL static files missing:" $missing; failed=$((failed + 1)); }
check "a second install, nothing pending" $deploy --from "$package" v2
check "--status" $deploy --status

# kpp-deploy.conf beside the script stands for DEPLOY_CONF: a copy of the script with the made-up
# server's values beside it, run without DEPLOY_CONF, names v2 as installed.
mkdir "$root/bin" && cp "$here/kpp-deploy.sh" "$root/bin/" && cp "$root/deploy.conf" "$root/bin/kpp-deploy.conf"
if (unset DEPLOY_CONF; sh "$root/bin/kpp-deploy.sh" --status) > "$root/out.txt" 2>&1 && grep -q "^installed: v2 " "$root/out.txt"; then
  echo "ok   kpp-deploy.conf beside the script"
else
  echo "FAIL kpp-deploy.conf beside the script:"; sed 's/^/    /' "$root/out.txt"; failed=$((failed + 1))
fi

# --rollback: v1's program back; then v2 again.
check "--rollback" $deploy --rollback
[ -f "$root/public/$PROGRAM.failed" ] && [ "$(cat "$root/state/current")" = "v1" ] && echo "ok   v1 current, the replaced program kept as .failed" ||
  { echo "FAIL after --rollback: current $(cat "$root/state/current")"; failed=$((failed + 1)); }
check "v2 again" $deploy --from "$package" v2

# A broken program: its smoke test fails and v2 comes back.
variant "$root/broken" broken "printf '#!/bin/sh\\necho \"Status: 500 Internal Server Error\"\\necho\\n' > public/$PROGRAM"
refused "a broken program is rolled back" "failed its smoke test" $deploy --from "$root/broken/broken.tar.gz" v3
cmp -s "$root/public/$PROGRAM" "$root/state/releases/v2/site/public/$PROGRAM" && echo "ok   v2's program back after v3 failed" || { echo "FAIL the program is not v2's"; failed=$((failed + 1)); }
[ "$(cat "$root/state/current")" = "v2" ] && echo "ok   v2 current" || { echo "FAIL current is $(cat "$root/state/current")"; failed=$((failed + 1)); }

# A wrong SHA-256 installs nothing.
cp "$package" "$root/bad.tar.gz" && echo 0000 > "$root/bad.tar.gz.sha256"
refused "a wrong SHA-256" "not the" $deploy --from "$root/bad.tar.gz" v4

# --if-new: the made-up GitHub's latest release (RELEASE: TAG and its package's folder and name).
release() # TAG DIR NAME
{
  mkdir -p "$root/github-api/repos/$REPOSITORY/releases" "$root/github/$REPOSITORY/releases/download/$1" &&
    echo "{\"tag_name\": \"$1\"}" > "$root/github-api/repos/$REPOSITORY/releases/latest" &&
    cp "$2/$3.tar.gz" "$root/github/$REPOSITORY/releases/download/$1/$ASSET" &&
    cp "$2/$3.tar.gz.sha256" "$root/github/$REPOSITORY/releases/download/$1/$ASSET.sha256"
}
silent() # WHAT COMMAND...: the command must succeed and print nothing
{
  what=$1; shift
  if "$@" > "$root/out.txt" 2>&1 && [ ! -s "$root/out.txt" ]; then echo "ok   $what"
  else echo "FAIL $what:"; sed 's/^/    /' "$root/out.txt"; failed=$((failed + 1)); fi
}
mkdir "$root/good" && cp "$package" "$root/good/good.tar.gz" && sha "$package" > "$root/good/good.tar.gz.sha256"
release v5 "$root/good" good
check "--if-new installs the latest, v5" $deploy --if-new
[ "$(cat "$root/state/current")" = "v5" ] && echo "ok   v5 current" || { echo "FAIL current is $(cat "$root/state/current")"; failed=$((failed + 1)); }
silent "--if-new with v5 installed: nothing" $deploy --if-new
release v6 "$root/broken" broken
refused "--if-new: a broken v6 is rolled back" "failed its smoke test" $deploy --if-new
[ "$(cat "$root/state/current")" = "v5" ] && echo "ok   v5 current after v6 failed" || { echo "FAIL current is $(cat "$root/state/current")"; failed=$((failed + 1)); }
silent "--if-new: v6 failed before, not tried again" $deploy --if-new
refused "--if-new with a VERSION" "no VERSION or --from" $deploy --if-new v6

rm -rf "$root"
if [ $failed -ne 0 ]; then echo "test-deploy: $failed FAILED"; exit 1; fi
echo "test-deploy: ALL PASSED"
