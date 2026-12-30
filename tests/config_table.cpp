// The settings file of the ports that keep one (ps2/os.hpp, PS2_CONFIG_FILE), on the build machine: ninja ps2configtabletest.
// On Android the file's place is only known once the entry runs, while constants all over the runtime read their switches when the
// library loads. A read that early must not decide what the rest of the run sees.
#define PS2_CONFIG_FILE 1
#define PS2_CONFIG_PATH "no-such-config.txt"
#define PS2_CONFIG_PATH_AT_RUN 1
#include "ps2/os.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

static const std::string g_early = ps2::os::env("PS2_TEST_LINE");  // runs before main, as the runtime's constants do

static int g_failed = 0;
static void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failed;
}

int main() {
    const std::string path = "config_table_test.txt";
    {
        std::FILE *f = std::fopen(path.c_str(), "w");
        std::fputs("# a comment\nPS2_TEST_LINE=from the file\r\nPS2_TEST_KEEP=1\n", f);
        std::fclose(f);
    }
    check(g_early.empty(), "a read before the file has a name finds nothing");
    setenv("PS2_CONFIG_PATH", path.c_str(), 1);
    check(ps2::os::env("PS2_TEST_LINE") == "from the file", "a read after it has one finds the line");
    ps2::os::set_env("PS2_TEST_LINE", "from the menu");
    check(ps2::os::env("PS2_TEST_LINE") == "from the menu", "a setting made during the run wins");
    check(ps2::os::env("PS2_TEST_KEEP") == "1", "and the other lines stay");
    std::remove(path.c_str());
    return g_failed ? 1 : 0;
}
