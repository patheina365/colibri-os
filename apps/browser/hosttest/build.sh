#!/bin/sh
# Builds the host test renderer (macOS). Usage: sh hosttest/build.sh
cd "$(dirname "$0")"
ROOT=../../..
OUT=${OUT:-/tmp/browser-host}
mkdir -p $OUT/inc/include
ABS=$(cd $ROOT && pwd)
ln -sf "$ABS/sdk/include/colibri.h" $OUT/inc/include/colibri.h
ln -sf "$ABS/sdk/abi.h" $OUT/inc/abi.h
CFLAGS="-I. ${OPT:--O1 -g -fsanitize=address,undefined} -Wall -Wno-unused-function -I.. -I$OUT/inc/include -I$ROOT/sdk/lib -I$ROOT/reader"
SDKFLAGS="-include stdio.h -Dfopen=host_fopen -DFILE_HOST"
clang $CFLAGS -c -o $OUT/colibri.o $ROOT/sdk/lib/colibri.c -Wno-everything -DFOPEN_HOST -DCFile=__sFILE -include stdio.h -Dfopen=host_fopen -include fopen_decl.h || exit 1
# the other SDK parts the engine draws and measures with
SDKOBJS="$OUT/colibri.o"
for f in font office paint raster ttf outline glyphs symbols filetype file utf8 lang; do
  clang $CFLAGS -c -o $OUT/sdk_$f.o $ROOT/sdk/lib/$f.c -Wno-everything -include stdio.h -Dfopen=host_fopen -include fopen_decl.h || exit 1
  SDKOBJS="$SDKOBJS $OUT/sdk_$f.o"
done
clang $CFLAGS -c -o $OUT/shim.o host_shim.c || exit 1
SRCS="../util.c $ROOT/sdk/lib/url.c ../html.c ../css.c ../layout.c ../paint.c"
SRCS="$SRCS ../image.c $ROOT/sdk/lib/picture.c $ROOT/sdk/lib/pack.c $ROOT/reader/picture.c"     # (pictures: in Colibri the file reader decodes them)
clang $CFLAGS -o $OUT/render render.c prof.c $SRCS $SDKOBJS $OUT/shim.o || exit 1
echo built $OUT/render
# with JavaScript (QuickJS): render_js; JS=ms runs the page's scripts first
if [ -n "$WITH_JS" ]; then
  clang -O2 -w -c -o $OUT/js_engine.o ../js_engine.c -D_GNU_SOURCE || exit 1
  clang $CFLAGS -DWITH_JS -o $OUT/render_js render.c prof.c fetch_host.c ../js.c $SRCS $OUT/js_engine.o $SDKOBJS $OUT/shim.o -lm || exit 1
  echo built $OUT/render_js
fi
