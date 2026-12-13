#!/bin/sh
# Build the Windows release folder + zip: launcher, recompiler data, runtime source, language tables, bundled
# compiler. Contains no game code or data (the launcher builds those from the player's own discs).
# usage: tools/make_release.sh <zig-windows-dir (the 'ziglang' folder of the win_amd64 wheel)> <outdir>
set -e
ZIGWIN="$1"; OUT="$2"; ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -f "$ZIGWIN/zig.exe" ] || { echo "need the Windows zig folder (with zig.exe)"; exit 1; }
R="$OUT/AC3Recomp"
[ -e "$R" ] && { echo "$R already exists - use an empty output folder"; exit 1; }
mkdir -p "$R/roms" "$R/data/recomp" "$R/data/runtime" "$R/lang" "$R/compiler" "$R/licenses"
# launcher (includes the C build core)
x86_64-w64-mingw32-gcc -O2 -w -o "$R/AC3Launcher.exe" "$ROOT/src/launcher/launcher.c" "$ROOT/src/builder/gen_core.c" \
    -mwindows -lcomdlg32 -lcomctl32 -lshell32 -static
x86_64-w64-mingw32-strip "$R/AC3Launcher.exe"
# model viewer + command-line exporter (read the discs in roms\ directly)
x86_64-w64-mingw32-gcc -O2 -w -o "$R/AC3ModelViewer.exe" "$ROOT/src/modelviewer/viewer_win32.c" "$ROOT/src/modelviewer/ac3model.c" \
  "$ROOT/src/builder/gen_core.c" -mwindows -lopengl32 -lgdi32 -lcomctl32 -lcomdlg32 -lshell32 -lole32 -static -s
x86_64-w64-mingw32-gcc -O2 -w -o "$R/ac3modeltool.exe" "$ROOT/src/modelviewer/modeltool.c" "$ROOT/src/modelviewer/ac3model.c" \
  "$ROOT/src/builder/gen_core.c" -static -s
# music player ("Sound Room") + command-line exporter (read the discs in roms\ directly)
x86_64-w64-mingw32-gcc -O2 -w -o "$R/AC3MusicPlayer.exe" "$ROOT/src/musicplayer/player_win32.c" "$ROOT/src/musicplayer/ac3music.c" \
  "$ROOT/src/musicplayer/flac_enc.c" "$ROOT/src/musicplayer/ui.c" "$ROOT/src/formats/xa.c" "$ROOT/src/builder/gen_core.c" \
  -mwindows -lwinmm -lgdi32 -lcomdlg32 -lshell32 -lole32 -static -s
x86_64-w64-mingw32-gcc -O2 -w -o "$R/ac3musictool.exe" "$ROOT/src/musicplayer/musictool.c" "$ROOT/src/musicplayer/ac3music.c" \
  "$ROOT/src/musicplayer/flac_enc.c" "$ROOT/src/musicplayer/ui.c" "$ROOT/src/modelviewer/ac3model.c" "$ROOT/src/formats/xa.c" \
  "$ROOT/src/builder/gen_core.c" -static -s
# recompiler hints (addresses only) and the runtime the game is compiled against
cp "$ROOT"/recomp/*_extra*.txt "$ROOT"/recomp/patches_*.txt "$R/data/recomp/"
cp "$ROOT"/src/runtime/*.c "$ROOT"/src/runtime/*.h "$ROOT/src/formats/psy.c" "$ROOT/src/platform/win32_main.c" "$R/data/runtime/"
rm -f "$R/data/runtime/boot_main.c"
for f in text.tsv subtitles.tsv clips_jp.tsv custom_pack_template.tsv custom_text_template.tsv glossary.tsv; do cp "$ROOT/lang/$f" "$R/lang/"; done
# bundled compiler: zig for Windows, trimmed to what targeting x86_64-windows-gnu needs
mkdir -p "$R/compiler/zig"
cp "$ZIGWIN/zig.exe" "$ZIGWIN/LICENSE" "$R/compiler/zig/"
cp -r "$ZIGWIN/lib" "$R/compiler/zig/lib"
( cd "$R/compiler/zig/lib" && rm -rf libcxx libcxxabi libtsan libunwind docs build-web lldb
  cd libc && for d in *; do case "$d" in mingw|include) ;; *) rm -rf "./$d";; esac; done
  cd include && for d in *; do case "$d" in any-windows-any) ;; *) rm -rf "./$d";; esac; done )
cp "$ZIGWIN/LICENSE" "$R/licenses/zig-LICENSE.txt"
cat > "$R/licenses/README.txt" <<'EOF'
compiler\zig: Zig (https://ziglang.org), MIT licence (zig-LICENSE.txt). It bundles the mingw-w64 headers and
runtime (mostly public domain / ZPL) and LLVM/Clang (Apache 2.0 with LLVM exception); see compiler\zig\lib.
EOF
cat > "$R/roms/PUT YOUR DISCS HERE.txt" <<'EOF'
Put your own Ace Combat 3: Electrosphere disc rips here: .cue + .bin (raw MODE2/2352).
Japan disc 1 (+ disc 2) and/or USA. Subfolders are fine; the launcher recognises the discs by their contents.
EOF
# readme
sed -e 's/\r$//' "$ROOT/README.md" > "$R/README.txt"
sed -e 's/$/\r/' "$ROOT/BETA_NOTES.md" > "$R/BETA_NOTES.txt"
# sanity: no game code or game-derived data in the release
if ls "$R" | grep -q -e '\.act$' -e '\.fnt$'; then echo "game data in release!"; exit 1; fi
if grep -rl --include='*.c' -e '_funcs_' -e 'PSX_TICK(c,0x8' "$R/data" >/dev/null 2>&1; then echo "generated code in release!"; exit 1; fi
ZIPNAME="AC3Recomp_${RELEASE_TAG:-win64}.zip"
( cd "$OUT" && rm -f "$ZIPNAME" && zip -qr9 "$ZIPNAME" AC3Recomp )
du -sh "$R" "$OUT/$ZIPNAME"
