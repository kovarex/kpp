#!/bin/bash
# One heavy job: build the PR branch's kpp (pr/), then iter.sh NAME CPPINPUT_OUT (cppinput of that build, the working
# branch's build, OpenSSL's Linux conversion and kpp check): job-pr-iter.sh NAME CPPINPUT_OUT
set -u
W=/home/kovarex/threads/openssl/work
$W/scripts/build-kpp.sh /home/kovarex/threads/openssl/pr || exit 1
/home/kovarex/threads/openssl/pr/compiler/build/kpp --version | head -1
$W/scripts/iter.sh "$1" "$2"
