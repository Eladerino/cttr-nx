// The touch pad's settings table as host/touch_settings.hpp has it, and keys.ini written and read back with it:
// scripts/test-android-touch.sh compares the list with the app's own.
#include "keymap.hpp"

#include <cstdio>
#include <string>
#include <vector>

int main() {
    int failed = 0;
    for (int id = 0; id < touch_settings::kCount; ++id) {
        const touch_settings::Setting &s = touch_settings::kTable[id];
        std::printf("%s %d %d\n", s.key, s.start, s.steps);
        for (int v = 0; v < s.steps; ++v) {
            std::vector<std::string> problems;
            keymap::Config c;
            keymap::parse(keymap::with_touch_more("touch = on\ntouch_opacity = 60\n", id, v), c, problems);
            bool ok = problems.empty() && c.touch_on == 1 && c.touch_opacity == 60;
            for (int other = 0; other < touch_settings::kCount; ++other)
                ok = ok && c.touch_more[other] == (other == id ? v : touch_settings::kTable[other].start);
            if (!ok) {
                std::fprintf(stderr, "FAIL %s = %s does not read back\n", s.key, s.word[v]);
                ++failed;
            }
        }
    }
    for (int on = 0; on < 3; ++on) {
        std::vector<std::string> none;
        keymap::Config c;
        keymap::parse(keymap::with_touch("touch = on\n", on), c, none);
        if (c.touch_on != on || !none.empty()) {
            std::fprintf(stderr, "FAIL touch = %d does not read back\n", on);
            ++failed;
        }
    }
    for (int which = 0; which < keymap::kPadMapCount; ++which)
        for (int button = 0; button < keymap::kPadMapCount; ++button) {
            std::vector<std::string> none;
            keymap::Config c;
            keymap::parse(keymap::with_pad_map("touch = on\n", which, button), c, none);
            bool ok = none.empty();
            for (int i = 0; i < keymap::kPadMapCount; ++i) ok = ok && c.pad_map[i] == (i == which ? button : i);
            if (!ok) {
                std::fprintf(stderr, "FAIL %s = %s does not read back\n", keymap::kPadMapKey[which], keymap::kPadMapWord[button]);
                ++failed;
            }
        }
    std::vector<std::string> problems;
    keymap::Config c;
    keymap::parse("touch_tilt = sideways\n", c, problems);
    if (c.touch_more[touch_settings::kTilt] != 0 || problems.size() != 1) {
        std::fprintf(stderr, "FAIL a word that is not a value is reported and ignored\n");
        ++failed;
    }
    return failed ? 1 : 0;
}
