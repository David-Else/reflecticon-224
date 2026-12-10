#!/bin/sh
# Build the web page's machine modules, page/machines/<id>.js (wasm embedded), from the machines built on shared/,
# and page/machines/list.mjs, the page's list of them. The machines are those whose add_machine_plugin(...) says
# WEB (shared/machines.cmake), read from a configure-only run of the root CMake project; nothing here names them.
# Needs emscripten (em++ on PATH) and CMake. Holds no ROM bytes: the page asks for the user's files.
#   web/build.sh [id ...]            (default: all the machines)
#   web/build.sh stub                the kit's test machine (shared/tests/stub), for the pull-request checks;
#                                    not on the page
#   python3 -m http.server -d web/page 8323
set -e
cd "$(dirname "$0")"
ROOT=..
OUT=page/machines
mkdir -p $OUT build page/fonts
F=$ROOT/shared/fonts; cp $F/Jost-*.ttf $F/NimbusSans-Regular.ttf $F/NimbusSans-Bold.ttf $F/ArchivoExpanded-*.ttf $F/NimbusSansNarrow-Bold.ttf page/fonts/   # the panel lettering (style.css), as the plugins carry it
FLAGS="-std=c++20 -O3 -ffp-contract=off -Wall -I$ROOT/shared/core"
LINK="-sMODULARIZE=1 -sEXPORT_ES6=1 -sSINGLE_FILE=1 -sENVIRONMENT=web,worker,worklet,node -sALLOW_MEMORY_GROWTH=1 \
  -sSTACK_SIZE=1048576 -sINCOMING_MODULE_JS_API=print,printErr \
  -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8,HEAPU8,HEAPF32 \
  -sEXPORTED_FUNCTIONS=_malloc,_free"

build() {   # id namespace [extra C or C++ sources]; DIR = the machine's folder (default $ROOT/<id>), XFLAGS = extra em++ flags
    id=$1 ns=$2; shift 2
    dir=${DIR:-$ROOT/$id}
    # the shim is in build/, so its include goes up one level to reach $dir (relative to web/)
    printf '#include "%s"\nconst kit::MachineType& kw_machine_type() { return %s::machine_type(); }\n' \
        "../$dir/plugin/${id}_machine.hpp" "$ns" > build/shim_$id.cpp
    objs=""
    for c in "$@"; do
        case "$c" in
        *.cpp) objs="$objs $c" ;;   # compiled with the rest
        *) o=build/$id-$(basename "$c" .c).o
           emcc -std=c11 -O3 -ffp-contract=off -c "$c" -o "$o"
           objs="$objs $o" ;;
        esac
    done
    em++ $FLAGS ${XFLAGS:-} $LINK -sEXPORT_NAME=create_$id kit_web.cpp build/shim_$id.cpp \
        $dir/plugin/${id}_machine.cpp $objs -o $OUT/$id.js
    printf "// written by build.sh\nimport create from './machines/%s.js';\nimport { register } from './worklet.mjs';\nregister('kit-%s', create);\n" $id $id > page/worklet-$id.mjs
    echo "built $OUT/$id.js ($(wc -c < $OUT/$id.js | tr -d ' ') bytes)"
}

want() { [ $# -eq 0 ] && return 0; for w in $ARGS; do [ "$w" = "$1" ] && return 0; done; return 1; }
ARGS="$*"

# The machine list: configure the root project (JUCE-free, nothing compiled) and read its machines.tsv. Configuring
# also writes what a machine generates for itself, such as the DMX repair masks header its WEB_FLAGS point at.
cmake -S $ROOT -B build/cfg -DKIT_CHECKS_ONLY=ON > build/cfg.log 2>&1 || { cat build/cfg.log; exit 1; }
grep -v '^#' build/cfg/machines.tsv > build/machines.tsv
TAB=$(printf '\t')
{ echo "// written by build.sh from the root CMake project's machines.tsv"
  echo "export default ["
  while IFS="$TAB" read -r id product name mfr code web flags sources roms au; do
      [ "$web" = 1 ] && printf "  { id: '%s', label: '%s' },\n" "$id" "${name#Reflecticon }"
  done < build/machines.tsv
  echo "];"; } > $OUT/list.mjs
while IFS="$TAB" read -r id product name mfr code web flags sources roms au; do
    [ "$web" = 1 ] || continue
    [ -z "$ARGS" ] || want $id || continue
    [ "$flags" = - ] && flags=""
    srcs=""
    [ "$sources" = - ] || for src in $sources; do srcs="$srcs $ROOT/$src"; done
    XFLAGS="$flags" build $id ${id}plug $srcs < /dev/null
done < build/machines.tsv
if want stub && [ -n "$ARGS" ]; then DIR=$ROOT/shared/tests/stub build stub stubplug; fi
