// Switch (libnx) platform shims for the ps2-native-recomp runtime.
//
// Almost everything the runtime needs beyond ISO C++ is provided by devkitPro's
// own platform layer: libsysbase.a carries a nearly complete pthread
// implementation plus clock_gettime, nanosleep, fsync, ftruncate, the dirent
// functions, statvfs and symlink. (An early link probe that omitted -lsysbase
// overstated the gap as ~20 symbols; with the platform library linked, exactly
// one function is missing. Separately, pthread_detach resolves to a newlib
// stub that always returns ENOSYS, so host code must not call
// std::thread::detach -- see the note at the VU-thread startup in
// host/window.cpp.)
//
// That function is flock(). Its only caller is FileLock in runtime/src/os.cpp,
// which takes LOCK_EX | LOCK_NB on its lock file and releases with LOCK_UN (or
// by closing). One process runs at a time under Horizon, so the registry below
// only has to be correct inside the process; a blocking LOCK_EX from the same
// process could only ever wait on itself, so contention is reported as
// EWOULDBLOCK whether or not LOCK_NB was passed.

#include <switch.h>

#include <errno.h>
#include <string.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <unistd.h>

extern "C" int flock(int fd, int operation) {
    static Mutex lock = 0;
    static int held[32];
    static int held_count = 0;
    mutexLock(&lock);
    int result = 0;
    int index = -1;
    for (int i = 0; i < held_count; ++i)
        if (held[i] == fd) index = i;
    if (operation & LOCK_UN) {
        if (index >= 0) held[index] = held[--held_count];
    } else if (operation & (LOCK_EX | LOCK_SH)) {
        if (index >= 0) {
            errno = EWOULDBLOCK;
            result = -1;
        } else if (held_count < 32) {
            held[held_count++] = fd;
        } else {
            errno = ENOLCK;
            result = -1;
        }
    }
    mutexUnlock(&lock);
    return result;
}

// The host layer (host/main.cpp, host/window.cpp) references three more POSIX
// calls. Each degrades gracefully at its call site, which the shims rely on:
//
// pipe(): both callers check the return. The log-copy tee treats failure as
// "no disk copy" (the Switch entry redirects stderr to a file itself, so the
// log still lands on disk), and the memory-card helper simply does not start
// (normal exits still save the card through the regular path; only the
// crash-time flush is lost).
extern "C" int pipe(int[2]) {
    errno = ENOSYS;
    return -1;
}

// getrusage() + sysconf(): used together by the window's memory readout for
// the performance overlay. Zero usage and honest machine constants are all it
// needs.
extern "C" int getrusage(int, struct rusage *usage) {
    if (usage) memset(usage, 0, sizeof *usage);
    return 0;
}

extern "C" long sysconf(int name) {
    switch (name) {
        case _SC_PAGESIZE: return 0x1000;
        case _SC_CLK_TCK: return 100;
        case _SC_NPROCESSORS_ONLN: return 4;
        case _SC_PHYS_PAGES: return 786432;   // 3 GiB of 4 GiB, roughly the usable share
        case _SC_AVPHYS_PAGES: return 524288;
        default:
            errno = EINVAL;
            return -1;
    }
}
