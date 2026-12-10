#!/bin/sh
# Put the licence notices a machine's binaries must carry into its release archive.
#
#   shared/package_licences.sh DEST FOLDER...
#
# Copies the repository's LICENSE (AGPL-3.0) and every tracked LICENSE* file under the given source
# folders, and under each shared folder their files include from by relative path (a core in
# shared/chips/ or ensoniq/: "../../shared/chips/z80/z80.h" brings shared/chips/z80/), into
# DEST/licences/, keeping each file's path so its origin is plain. The third-party cores
# built into the plugins (the MAME ES5510 and m6800 ports, floooh's chips, m8080) are BSD-3, zlib or MIT:
# their notices have to travel with the binaries, not only with the source.
#
# Run from the repository root (plugin.yml's Package steps). Only tracked files are read, so build
# folders and fetched dependencies inside a machine's folder are left out.
set -eu
dest="$1/licences"; shift
mkdir -p "$dest"
cp LICENSE "$dest/LICENSE"
# each folder, and what "../(../)dir/file" paths in its files name (a path that names no folder at
# the root, or one without a LICENSE*, adds nothing)
# (shared/fonts always: every plugin carries the panel fonts, shared/fonts/README.md)
dirs=$({ echo shared/fonts; for d in "$@"; do
    echo "$d"
    git grep -ohE '"(\.\./)+[^"]+/[^"/]+"' -- "$d" | sed -E 's|^"(\.\./)+||; s|/[^/]*"$||'
done; } | sort -u)
git ls-files -- $dirs | while IFS= read -r f; do
    case "${f##*/}" in
        LICENSE*) mkdir -p "$dest/${f%/*}"; cp "$f" "$dest/$f" ;;
    esac
done
