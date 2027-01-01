#!/bin/bash
# Builds build/MiSTer_tate: Main_MiSTer at MAIN_COMMIT + patches/main.patch + src/, with Main's own ARM toolchain
# (the Docker image LinkSync's main/build.sh makes; run that once if the image is missing).
set -euo pipefail; cd "$(dirname "$0")"
case "$(uname -m)" in arm64|aarch64) h=aarch64 p=linux/arm64;; *) h=x86_64 p=linux/amd64;; esac
image=linksync-main-toolchain:10.2-2020.11-$h
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
git -C upstream archive "$(cat MAIN_COMMIT)" | tar -xf - -C "$W"
(cd "$W" && patch -s -p1) < patches/main.patch; cp src/tate.cpp src/tate.h src/tate_turn.h "$W/"
sed -i.bak 's/VDATE=\\"`date +"%y%m%d"`\\"/VDATE=\\"tate\\"/' "$W/Makefile"
tar -C "$W" -cf - . | docker run --rm -i --platform $p $image bash -c 'set -e; mkdir /src; tar -xf - -C /src; cd /src; make -j"$(nproc)" 1>&2; cat bin/MiSTer' > build/MiSTer_tate.new
mv build/MiSTer_tate.new build/MiSTer_tate; file build/MiSTer_tate | cut -c1-90; md5 -q build/MiSTer_tate 2>/dev/null || md5sum build/MiSTer_tate
