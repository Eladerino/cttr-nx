// The small authored files of a games/cttr_us/ install, and the
// per-game constants the setup tool verifies against. Everything here
// is data the PC flow itself produces from the user's ISO (see
// QOL-EXTRACTOR-DESIGN.md); no game data is included anywhere — the
// patched ELF and the lists are computed on-device from the ISO.
#pragma once

#include <cstdint>
#include <string>

// The PCSX2 patch file for SLUS-21191 (CRC AA525269), as fetched by the
// PC installer from PCSX2/pcsx2_patches (games/patches_us/). Authors:
// Arapapa, nemesis2000, PeterDelta (widescreen), asasega (60 FPS),
// CRASHARKI (PSP unlock). Bundled so setup needs no network; a copy at
// switch/cttr-ps2/games/patches_us/SLUS-21191_AA525269.pnach on the
// card, when present, is used instead (the PC layout).
inline const char kPnachUs[] =
    "gametitle=Crash Tag Team Racing (U) (SLUS-21191) AA525269\n"
    "\n"
    "[Widescreen 16:9]\n"
    "gsaspectratio=16:9\n"
    "author=Arapapa, nemesis2000, PeterDelta\n"
    "description=Patches the game to run at 16:9 Widescreen Aspect Ratio.\n"
    "patch=1,EE,002D919C,word,3C013FAB //3C013F80 X-FOV\n"
    "patch=1,EE,002D91C0,word,3C013FAB //3C013F80 Render Fix\n"
    "patch=1,EE,002D9AC8,word,00000000 //46000346 turbo fix\n"
    "patch=1,EE,002D9ACC,word,00000000 //4600A306\n"
    "patch=1,EE,002D9AD0,word,00000000 //0040F809\n"
    "\n"
    "[60 FPS]\n"
    "//02 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 C1 03 00 00 01 00 00 00 01 00 00 00 30 95 57 00\n"
    "author=asasega\n"
    "description=Patches the game to run at 60 FPS (Might need 180% EE Overclock to be stable).\n"
    "patch=1,EE,207A9E5C,extended,00000001 //00000002\n"
    "\n"
    "[Unlock PSP Exclusive Content]\n"
    "author=CRASHARKI\n"
    "description=Unlocks the PSP Exclusive Content (Cars, Battle Arenas and Co-op mode).\n"
    "patch=1,EE,209D488C,byte,1 //0\n";

// Section names in kPnachUs, in the installer's roles: the widescreen
// section is applied to the executable; all three become runtime lists.
inline const char kSectionWidescreen[] = "Widescreen 16:9";
inline const char kSectionFps[] = "60 FPS";
inline const char kSectionPsp[] = "Unlock PSP Exclusive Content";

// What the shipping cttr-nx build expects for the US game. The patched
// ELF hash is the load-bearing one: the NRO's recompiled code was
// translated from exactly this patched ELF, so setup refuses to
// install anything else. Values measured from Brandon's PC install
// (games/cttr_us/) on Nov 17, 2026.
struct SupportedGame {
    const char *boot_name;      // as named in SYSTEM.CNF
    const char *folder;         // games/<folder>/
    std::uint32_t elf_crc;      // pnach.py's XOR CRC of the raw boot ELF
    const char *raw_elf_sha256;
    const char *patched_elf_sha256;
    const char *patches_run_sha256;
};

inline const SupportedGame kGameUs = {
    "SLUS_211.91",
    "cttr_us",
    0xAA525269,
    "4d6b079858b5aa362507b5e5218aa54e41fff7715a60d5c6c54ef4badbd476c3",
    "374eb20c463d468acfad01e48c9b0b3847a75d95fa46b71f0c972e7fc58ae43d",
    "1b443e5697676a9876eda5996faba8519e7b27ebafdc4560e4d415bf6b49d1e1",  // widescreen + 60 FPS (the PSP unlock moved to CHEATS)
};

// games/cttr_us/region.json, byte-identical to the PC installer's
// (tools/Instalar.ps1 writes it with ConvertTo-Json; the launcher
// lists the version only when this file exists). CRLF line endings,
// two spaces after each colon, no trailing newline — verified byte
// for byte against the install's file (126 B).
inline std::string region_json_us() {
    return "{\r\n"
           "    \"name\":  \"cttr_us\",\r\n"
           "    \"region\":  \"us\",\r\n"
           "    \"elf\":  \"SLUS_211.91\",\r\n"
           "    \"widescreen\":  true,\r\n"
           "    \"languages\":  1\r\n"
           "}";
}

// games/cttr_us/keys.ini as the Switch staging ships it: the install's
// file (vsync = on / scale = 2 / look = sharp_edges / right_invert = x)
// with the stage-build.sh scale fix applied (scale = 1). The install
// file is 57 B with LF endings; this is 57 B too.
inline std::string keys_ini_switch() {
    return "vsync = on\n"
           "scale = 1\n"
           "look = sharp_edges\n"
           "right_invert = x\n";
}
