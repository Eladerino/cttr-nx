#!/usr/bin/env bash
# The Android touch pad's arithmetic and its settings table, tested on a computer: a JDK, a C++20 compiler and SDL2's headers.
# No SDK, phone or game. SDL2_INCLUDE names SDL's include folder when sdl2-config is not there; CXX the compiler.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
out="$(mktemp -d)"
trap 'rm -r "${out:?}"' EXIT
src=android/java/org/cttrnx/test
javac -Xlint:all -d "$out" "$src"/{PadModel,TouchLayout,TouchStick,StickArea,TouchSettings,TiltSense,ShakeSense,SharedZip}.java tests/android/TouchPadTest.java
java -cp "$out" org.cttrnx.test.TouchPadTest
"${CXX:-c++}" -std=c++20 -Ihost tests/android/swipe_turn.cpp -o "$out/swipe"
"$out/swipe"
if [ -n "${SDL2_INCLUDE:-}" ]; then flags=(-I"$SDL2_INCLUDE"); else read -ra flags <<<"$(sdl2-config --cflags)"; fi
"${CXX:-c++}" -std=c++20 -Ihost -Iruntime/include "${flags[@]}" tests/android/touch_table.cpp host/keymap.cpp ${SDL2_LIB:--lSDL2} -o "$out/table"
"$out/table" >"$out/native.txt"
java -cp "$out" org.cttrnx.test.TouchPadTest table >"$out/app.txt"
diff "$out/native.txt" "$out/app.txt" || { echo "host/touch_settings.hpp and TouchSettings.java differ" >&2; exit 1; }
echo "touch settings: the app and the menu agree"
"${CXX:-c++}" -O2 -std=c++20 -w -DQM_PREVIEW_ANDROID -Ihost -Iruntime/include "${flags[@]}" tests/android/touch_menu.cpp host/quickmenu.cpp -o "$out/menu"
# ten screens and languages, side by side
pids=()
for i in 0 1 2 3 4 5 6 7 8 9; do "$out/menu" part "$i" 10 >"$out/menu.$i" 2>/dev/null & pids+=($!); done
bad=0
for i in 0 1 2 3 4 5 6 7 8 9; do wait "${pids[$i]}" || bad=1; cat "$out/menu.$i"; done
[ "$bad" = 0 ] || exit 1
[ $# = 0 ] || PICTURES=only "$out/menu" "$@"  # a folder as the script's argument gets pictures of the tabs
