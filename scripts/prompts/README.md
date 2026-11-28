# Button prompts (prompts.bin)

`assets/prompts/prompts.bin` swaps the game's PlayStation button prompts for Nintendo Switch ones. The runtime
(`runtime/src/texswap.hpp`, loaded by `runtime/src/disc.cpp`) replaces the prompt pictures as they are read from the disc
image, matched by content, so every copy in every archive is caught and the image itself is never changed. The quick menu's
**Button layout** setting picks one of the two picture sets in the file and redraws the prompts at once (`host/window.cpp`,
`runtime/src/gs/gs.cpp`).

Rebuild it (Python 3 with Pillow and NumPy):

```
python scripts/prompts/build_swap.py <FRONTEND.RCF> "<kenney_input-prompts>/Nintendo Switch/Double" assets/prompts/prompts.bin [preview.png]
```

- `FRONTEND.RCF` comes from your own disc (`COMMON/FRONTEND.RCF`). It is only read to hash the ten PS2 prompt tiles of the
  menu font; nothing of it is written out.
- The art is Kenney's *Input Prompts* pack (CC0): https://kenney.nl/assets/input-prompts
- The build is deterministic: the same inputs give the same file.

`tests/texswap_test.cpp` checks the swap against an archive from your own disc (random chunked reads, re-reads, and a layout
change rewritten in memory).

Credit: button art by Kenney (www.kenney.nl), CC0 1.0.
