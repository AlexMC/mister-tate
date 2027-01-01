#!/bin/bash
# package.sh <version>: build/mister-tate.tar.gz from build/MiSTer_tate, for the release tagged <version>
set -euo pipefail; cd "$(dirname "$0")"; v=$1
git diff --quiet HEAD || { echo "commit first: the archive names its commit"; exit 1; }
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; mkdir "$W/tate"
cp build/MiSTer_tate tools/games.txt tools/tate.sh LICENSE "$W/tate/"; echo "$v" > "$W/tate/VERSION"
cat > "$W/tate/SOURCE.txt" <<S
mister-tate $v, GPL-3.0. Source: https://github.com/AlexMC/mister-tate/tree/$(git rev-parse HEAD)
MiSTer_tate is MiSTer's Main (https://github.com/MiSTer-devel/Main_MiSTer/tree/$(cat MAIN_COMMIT)) with patches/main.patch and src/.
S
chmod 755 "$W/tate/MiSTer_tate" "$W/tate/tate.sh"
/opt/homebrew/bin/python3 - "$W" build/mister-tate.tar.gz <<'P'
import sys,tarfile,gzip,os                       # no dates, no owners: the same files give the same archive
w,out=sys.argv[1:]
def clean(i): i.mtime=0; i.uid=i.gid=0; i.uname=i.gname='root'; return i
with open(out,'wb') as f, gzip.GzipFile('',mode='wb',fileobj=f,mtime=0) as g, tarfile.open(fileobj=g,mode='w',format=tarfile.USTAR_FORMAT) as t:
    t.add(w+'/tate','tate',recursive=False,filter=clean)
    for n in sorted(os.listdir(w+'/tate')): t.add(f'{w}/tate/{n}',f'tate/{n}',filter=clean)
P
ls -l build/mister-tate.tar.gz | awk '{print $5, "bytes"}'; shasum -a 256 build/mister-tate.tar.gz
