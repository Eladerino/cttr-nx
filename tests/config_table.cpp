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
        std::fputs("# a comment\nPS2_TEST_LINE=from the file\r\nPS2_TEST_KEEP=1\nPS2_TEST_EMPTY=\nPS2_TEST_OUT=0\nPS2_CONFIG_PATH=elsewhere\nOTHER=1\n", f);
        std::fclose(f);
    }
    check(g_early.empty(), "a read before the file has a name finds nothing");
    setenv("PS2_CONFIG_PATH", path.c_str(), 1);
    check(ps2::os::env("PS2_TEST_LINE") == "from the file", "a read after it has one finds the line");
    ps2::os::set_env("PS2_TEST_LINE", "from the menu");
    check(ps2::os::env("PS2_TEST_LINE") == "from the menu", "a setting made during the run wins");
    check(ps2::os::env("PS2_TEST_KEEP") == "1", "and the other lines stay");
    // the readers that ask getenv see the file's lines too, once they are put there (the menu's Resolution did nothing before)
    check(!std::getenv("PS2_TEST_KEEP"), "getenv does not know the file by itself");
    const std::vector<std::string> put = ps2::os::config_to_environment({"PS2_TEST_OUT"});
    check(put.size() == 2, "two lines go in: not the empty one, the one left out, the file's own name or another program's");
    check(std::getenv("PS2_TEST_KEEP") && std::string(std::getenv("PS2_TEST_KEEP")) == "1", "getenv finds a line");
    check(!std::getenv("PS2_TEST_EMPTY") && !std::getenv("PS2_TEST_OUT") && !std::getenv("OTHER"), "and none of the others");
    check(std::string(std::getenv("PS2_CONFIG_PATH")) == path, "the file keeps its name");
    std::remove(path.c_str());
    return g_failed ? 1 : 0;
}
