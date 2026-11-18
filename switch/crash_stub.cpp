// Switch substitute for host/crash.cpp.
//
// The desktop crash reporter installs POSIX signal handlers (or a Windows
// exception filter) and writes a register-level report from ucontext when the
// program faults. Horizon has no equivalent surface for that machinery, and
// the OS already produces its own crash reports for homebrew. The host's
// crash interface is a single function, so the Switch build implements it as
// a no-op and host/crash.cpp stays out of this build entirely; the runtime's
// own ps2::crash thread tracking is unaffected (it lives in the runtime).

#include "crash.hpp"

namespace crash {

void install(After) {}

}  // namespace crash
