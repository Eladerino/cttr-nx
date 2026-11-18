#pragma once
// Thread-local variables for builds where the compiler's own TLS model
// cannot be used. On the Switch (libnx/newlib), the hardware thread
// pointer register does not hold the C++ TLS base: libnx keeps the base
// behind __aarch64_read_tp() for its GCC-built code, the register itself
// reads 0, and clang-compiled code that addresses a thread_local through
// the register faults on first touch. TlsVar keeps the same source-level
// behaviour (one value per thread, set from an initial value) on top of
// pthread keys, which the platform does maintain per thread.
//
// One key is created per TlsVar object, in its constructor, so static
// and namespace-scope instances behave like the thread_local they
// replace. Values are heap cells, freed by the key destructor when a
// thread exits.
#include <pthread.h>

namespace ps2 {

template <typename T>
class TlsVar {
public:
    TlsVar() { pthread_key_create(&key_, &destroy_cell); }
    explicit TlsVar(const T &initial) : initial_(initial) { pthread_key_create(&key_, &destroy_cell); }

    T &get() {
        if (void *cell = pthread_getspecific(key_)) return *static_cast<T *>(cell);
        T *cell = new T(initial_);
        pthread_setspecific(key_, cell);
        return *cell;
    }
    operator T &() { return get(); }
    TlsVar &operator=(const T &value) {
        get() = value;
        return *this;
    }

private:
    static void destroy_cell(void *cell) { delete static_cast<T *>(cell); }
    pthread_key_t key_{};
    T initial_{};
};

}  // namespace ps2
