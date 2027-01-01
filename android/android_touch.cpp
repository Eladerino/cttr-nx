// The Android touch pad's native half (work item 3): the state the Java pad
// feeds, the flags the window thread consumes, and the JNI surface
// CttrActivity declares. The header (android_touch.hpp) says the shape and
// why; this file is only storage and translation at the JNI edge — every
// decision (what a button does to the game, what a flag does to the menu,
// what the settings mean) lives in host/window.cpp, which reads this state
// in its pad poll exactly as it reads a controller's.

#include "android_touch.hpp"

#include <SDL_system.h>
#include <jni.h>

#include <atomic>
#include <deque>
#include <mutex>

namespace {

std::atomic<std::uint32_t> g_buttons{0};
std::atomic<float> g_lx{0}, g_ly{0}, g_rx{0}, g_ry{0};
std::atomic<double> g_sx{0}, g_sy{0};
std::atomic<bool> g_swipe_held{false};
std::atomic<float> g_tilt{0};
std::atomic<bool> g_menu_button{false}, g_menu_back{false};
std::mutex g_pointer_lock;
std::deque<android_touch::Pointer> g_pointers;  // posted by the app, taken by the window thread
std::atomic<bool> g_menu_open{false};

// The published settings and their revision (see the header).
std::atomic<bool> g_set_on{true};
std::atomic<int> g_set_right{0}, g_set_opacity{80};
std::atomic<bool> g_set_controller{false};
std::atomic<int> g_set_more[touch_settings::kCount] = {};
std::atomic<unsigned> g_revision{0};

std::atomic<int> g_request{android_touch::kNoRequest};

}  // namespace

namespace android_touch {

State snapshot() {
    State s;
    s.buttons = g_buttons.load(std::memory_order_relaxed);
    s.lx = g_lx.load(std::memory_order_relaxed);
    s.ly = g_ly.load(std::memory_order_relaxed);
    s.rx = g_rx.load(std::memory_order_relaxed);
    s.ry = g_ry.load(std::memory_order_relaxed);
    s.sx = g_sx.load(std::memory_order_relaxed);
    s.sy = g_sy.load(std::memory_order_relaxed);
    s.swipe_held = g_swipe_held.load(std::memory_order_relaxed);
    s.tilt = g_tilt.load(std::memory_order_relaxed);
    return s;
}

bool take_menu_button() { return g_menu_button.exchange(false, std::memory_order_acq_rel); }
bool take_menu_back() { return g_menu_back.exchange(false, std::memory_order_acq_rel); }

bool take_menu_pointer(Pointer &out) {
    const std::lock_guard<std::mutex> held(g_pointer_lock);
    if (g_pointers.empty()) return false;
    out = g_pointers.front();
    g_pointers.pop_front();
    return true;
}

void set_menu_open(bool open) { g_menu_open.store(open, std::memory_order_release); }
bool menu_open() { return g_menu_open.load(std::memory_order_acquire); }

void publish_settings(bool on, int right_mode, int opacity, bool controller, const int *more) {
    bool same = true;
    for (int i = 0; i < touch_settings::kCount; ++i) same = same && g_set_more[i].load(std::memory_order_relaxed) == more[i];
    if (same && g_set_on.load(std::memory_order_relaxed) == on && g_set_right.load(std::memory_order_relaxed) == right_mode &&
        g_set_opacity.load(std::memory_order_relaxed) == opacity && g_set_controller.load(std::memory_order_relaxed) == controller)
        return;  // nothing moved: the app's next poll has nothing to do
    g_set_on.store(on, std::memory_order_relaxed);
    g_set_right.store(right_mode, std::memory_order_relaxed);
    g_set_opacity.store(opacity, std::memory_order_relaxed);
    g_set_controller.store(controller, std::memory_order_relaxed);
    for (int i = 0; i < touch_settings::kCount; ++i) g_set_more[i].store(more[i], std::memory_order_relaxed);
    g_revision.fetch_add(1, std::memory_order_release);
}

unsigned settings_revision() { return g_revision.load(std::memory_order_acquire); }

void ask(int request) { g_request.store(request, std::memory_order_release); }
int take_request() { return g_request.exchange(kNoRequest, std::memory_order_acq_rel); }

void phone_rumble(int strength, int ms) {
    JNIEnv *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());  // a local reference: this thread never returns to Java, so it is let go here
    if (!env || !activity) return;
    static jmethodID method = nullptr;
    if (!method) {
        jclass cls = env->GetObjectClass(activity);
        method = env->GetMethodID(cls, "phoneRumble", "(II)V");
        env->DeleteLocalRef(cls);
    }
    if (method) env->CallVoidMethod(activity, method, static_cast<jint>(strength), static_cast<jint>(ms));
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(activity);
}

}  // namespace android_touch

extern "C" {

// CttrActivity.nativeSetTouchState: what the pad holds now (the model's
// buttons in window.cpp's mask terms, the two sticks). From the UI thread,
// on every change the view sees.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeSetTouchState(JNIEnv *, jclass, jint buttons, jfloat lx, jfloat ly, jfloat rx,
                                                                             jfloat ry) {
    g_buttons.store(static_cast<std::uint32_t>(buttons), std::memory_order_relaxed);
    g_lx.store(lx, std::memory_order_relaxed);
    g_ly.store(ly, std::memory_order_relaxed);
    g_rx.store(rx, std::memory_order_relaxed);
    g_ry.store(ry, std::memory_order_relaxed);
}

// CttrActivity.nativeSetTouchSwipe: the right-side drag's finger place, in
// screen heights (Touch camera: Swipe), and whether a drag is down at all.
// Its movement is added to the travel here, on the app's one UI thread, so
// every event counts and a finger landing somewhere else counts for nothing.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeSetTouchSwipe(JNIEnv *, jclass, jfloat sx, jfloat sy, jboolean held) {
    static float at_x = 0, at_y = 0;
    static bool down = false;
    if (held == JNI_TRUE && down) {
        g_sx.store(g_sx.load(std::memory_order_relaxed) + (sx - at_x), std::memory_order_relaxed);
        g_sy.store(g_sy.load(std::memory_order_relaxed) + (sy - at_y), std::memory_order_relaxed);
    }
    at_x = sx;
    at_y = sy;
    down = held == JNI_TRUE;
    g_swipe_held.store(held == JNI_TRUE, std::memory_order_relaxed);
}

// CttrActivity.nativeSetTilt: how far the phone is turned, -1..1.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeSetTilt(JNIEnv *, jclass, jfloat tilt) {
    g_tilt.store(tilt, std::memory_order_relaxed);
}

// CttrActivity.nativeMenuButton: the pad's MENU button. The window thread
// toggles the quick menu; nothing here touches it from the UI thread.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeMenuButton(JNIEnv *, jclass) {
    g_menu_button.store(true, std::memory_order_release);
}

// CttrActivity.nativeMenuBack: the app's Back while the menu is open.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeMenuBack(JNIEnv *, jclass) {
    g_menu_back.store(true, std::memory_order_release);
}

// CttrActivity.nativeMenuPointer: the finger on the menu (android_touch::Pointer::Phase), as fractions of the window, with the
// event's own time in milliseconds. A row of moves that nobody has taken yet becomes its last one, so a window thread that was
// held up does not walk through old places.
JNIEXPORT void JNICALL Java_org_cttrnx_test_CttrActivity_nativeMenuPointer(JNIEnv *, jclass, jint phase, jfloat fx, jfloat fy, jlong ms) {
    using android_touch::Pointer;
    const Pointer p{static_cast<int>(phase), fx, fy, static_cast<double>(ms) / 1000.0};
    const std::lock_guard<std::mutex> held(g_pointer_lock);
    if (p.phase == Pointer::kMove && !g_pointers.empty() && g_pointers.back().phase == Pointer::kMove) g_pointers.back() = p;
    else if (g_pointers.size() < 256) g_pointers.push_back(p);
}

// CttrActivity.nativeMenuOpen: whether the quick menu is up.
JNIEXPORT jint JNICALL Java_org_cttrnx_test_CttrActivity_nativeMenuOpen(JNIEnv *, jclass) {
    return android_touch::menu_open() ? 1 : 0;
}

// CttrActivity.nativeTouchSettings: the touch settings in order (controls
// on, right side, opacity percent, a controller is in use, then the table
// in host/touch_settings.hpp in its order) with the new revision last, when they changed since `revision`; else null (SPM's
// nativeTouchSettings shape).
JNIEXPORT jintArray JNICALL Java_org_cttrnx_test_CttrActivity_nativeTouchSettings(JNIEnv *env, jclass, jint revision) {
    const unsigned now = android_touch::settings_revision();
    if (static_cast<unsigned>(revision) == now) return nullptr;
    constexpr int kFirst = 4, kAll = kFirst + touch_settings::kCount + 1;
    jint values[kAll] = {g_set_on.load(std::memory_order_relaxed) ? 1 : 0, g_set_right.load(std::memory_order_relaxed),
                         g_set_opacity.load(std::memory_order_relaxed), g_set_controller.load(std::memory_order_relaxed) ? 1 : 0};
    for (int i = 0; i < touch_settings::kCount; ++i) values[kFirst + i] = g_set_more[i].load(std::memory_order_relaxed);
    values[kAll - 1] = static_cast<jint>(now);
    jintArray out = env->NewIntArray(kAll);
    if (out) env->SetIntArrayRegion(out, 0, kAll, values);
    return out;
}

// CttrActivity.nativeTakeTouchRequest: what the menu asked the app to do
// (android_touch::Request), or 0 for nothing.
JNIEXPORT jint JNICALL Java_org_cttrnx_test_CttrActivity_nativeTakeTouchRequest(JNIEnv *, jclass) {
    return android_touch::take_request();
}

}  // extern "C"
