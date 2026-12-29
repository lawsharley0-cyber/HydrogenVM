#!/bin/bash
# Builds and runs the tests of the app's code that needs no screen: saves, backups, mods, settings, the player's geometry.
#
#   tools/tests/swift/run.sh [name...]      all of them, or only e.g. "saves mods"
#
# On a Mac with Xcode's Swift, on Linux with any Swift 6 (GitHub's ubuntu-24.04 runners have one). The tests are built
# side by side. SWIFTC names another compiler, OUT another folder for what is built.
set -u
cd "$(dirname "$0")/../../.."
A=app/HydrogenVM; T=tools/tests/swift; OUT=${OUT:-build/swift-tests}; mkdir -p "$OUT"
if [ -z "${SWIFTC:-}" ]; then
  if command -v xcrun >/dev/null; then SWIFTC="xcrun swiftc"; else SWIFTC=swiftc; fi
fi
FLAGS=(-swift-version 6); MORE=(); PLACE=${TMPDIR:-/tmp}
if [ "$(uname)" = Linux ]; then
  # Apple's Swift knows the system's zlib by itself.
  mkdir -p "$OUT/zlib"
  printf '#include <zlib.h>\n' >"$OUT/zlib/shim.h"
  printf 'module zlib [system] {\n  header "shim.h"\n  link "z"\n  export *\n}\n' >"$OUT/zlib/module.modulemap"
  FLAGS+=(-I "$OUT/zlib")
  # A temporary folder with two names, as on an iPhone: see TwoNames.swift.
  MORE=("$T/TwoNames.swift")
  mkdir -p "$OUT/private"; ln -sfn "$(cd "$OUT/private" && pwd)" "$OUT/tmp"; PLACE=$(cd "$OUT" && pwd)/tmp
fi

RULES="ValueFile SaveCompression GameValues GameTweaks PlayEffect RemixCode"   # a mod can be one of game tweaks
sources() {   # what each test needs beside itself
  case $1 in
    profiles) echo ProfileTests CommunityPack ;;
    pages) echo HomePagesTests HomePages ;;
    saves) echo SavesTests FileModels SaveCatalog SaveSnapshotStore SaveCompression ConsoleReport ModPackage ZipWriter SavePackage PlayerSaves BackupCopies ;;
    files) echo FileModelsTests FileModels SaveCatalog SaveSnapshotStore SaveCompression ConsoleReport ;;
    mods) echo ModTests ModPackage ModStore SaveSnapshotStore ZipWriter Workshop GameMuseum SpriteSheet $RULES ;;
    workshop) echo WorkshopTests Workshop Recording GameMuseum SpriteSheet ModPackage ModStore SaveSnapshotStore ZipWriter $RULES ;;
    settings) echo PlaySettingsTests PlaySettings ;;
    retro) echo RetroTests RetroCore ;;
    player) echo PlayerTests PlayerGeometry PlayerActivity PlayerOverlay PlayerTools ScreenNumber PhotoFrame OutgoingFile HomeScreenLink ;;
    diary) echo DiaryTests PlayDiary ;;
    numbers) echo NumberTests ScreenNumber ;;
    values) echo ValueTests ValueFile SaveCompression ;;
    rules) echo GameValueTests $RULES SaveValues FileSwap FileModels SaveCatalog SaveSnapshotStore ConsoleReport ModPackage ModStore ZipWriter Workshop GameMuseum SpriteSheet ;;
    playrules) echo PlayRuleTests PlayRules PlayEffect ;;
    enhance) echo EnhanceTests Enhance PlaySettings ;;
    mesh) echo MeshTests MuseumMesh ;;
    museum) echo MuseumTests SpriteSheet GameMuseum SaveSnapshotStore ;;
    surfaces) echo SurfaceTests Surfaces ;;
    recent) echo RecentSaveFilesTests RecentSaveFiles ;;
    batch) echo BatchSelectionTests BatchSelection BatchSnapshot ;;
    editor) echo SaveFileStoreTests SaveFileStore FileSwap SaveCompression SaveTextCodec SQLiteEditStore SaveSnapshotStore SaveConfigLine JSONSaveDocument PlistSaveDocument ;;
    *) return 1 ;;
  esac
}

all="retro profiles pages saves files mods settings player numbers values rules playrules diary recent batch museum mesh workshop surfaces enhance"
[ "$(uname)" = Darwin ] && all="$all editor"   # the editors use Apple's SQLite module
names=${*:-$all}
build() {
  local name=$1 files libs=(-lz)
  read -ra files <<<"$(sources "$name")"
  [ "$name" = editor ] && libs+=(-lsqlite3)
  $SWIFTC "${FLAGS[@]}" -o "$OUT/$name" "$T/${files[0]}.swift" $(printf "$A/%s.swift " "${files[@]:1}") ${MORE[@]+"${MORE[@]}"} "${libs[@]}"
}
failed=0
report() {   # the lines that say why, or the last ones
  failed=1
  echo "FAILED  $1"
  grep -E "error:|Fatal|Precondition|FAILED" "$OUT/$1.log" | head -20 | grep . || tail -20 "$OUT/$1.log"
}
pids=(); list=()
for name in $names; do
  sources "$name" >/dev/null || { echo "There is no test called $name." >&2; exit 2; }
  # No more at once than there are processors.
  while [ "$(jobs -rp | wc -l)" -ge "$(getconf _NPROCESSORS_ONLN)" ]; do sleep 0.1; done
  build "$name" >"$OUT/$name.log" 2>&1 &
  pids+=($!); list+=("$name")
done
# One after the other: two of the app's own test programs would use the same temporary folder, which one app never does.
for i in "${!pids[@]}"; do
  name=${list[$i]}
  if ! wait "${pids[$i]}"; then report "$name"
  elif TMPDIR=$PLACE "$OUT/$name" >"$OUT/$name.log" 2>&1; then echo "ok      $name: $(tail -1 "$OUT/$name.log")"
  else report "$name"; fi
done
exit $failed
