// JNI bridge for the Android in-app import (work item 2): the thin layer
// between SetupActivity (Java) and the extractor's setup core
// (extractor/src/setup_core.cpp), the same verify + install pipeline the
// Switch first-run setup runs in-app (switch/first_run.cpp) and the PC
// host driver ran to stage the M1 device test.
//
// The bridge owns no rules of its own. verify_iso() decides whether the
// picked image is the disc this build was made from (every SHA gate in
// the core applies unchanged), and install_tree() writes the game folder
// only after verification passed. What the bridge adds is translation:
// paths in, a result code and a plain detail string out, and the core's
// progress lines forwarded to the activity. Native failures are caught
// here and returned as codes; nothing in this file lets an exception or
// a crash stand in for an error message.
//
// Result codes from nativeInstall:
//   0        installed; the game folder checks out
//   1..8     verify_iso() refused the image; the code is the
//            VerifyOutcome value (kCannotRead..kOutputMismatch) and the
//            activity words it for the player
//   100      install_tree() failed after verification passed;
//            nativeLastError() holds its plain-language error
//   101      the bridge itself failed (bad arguments, an exception);
//            nativeLastError() holds the detail

#include <jni.h>

#include <cstdio>
#include <exception>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "install_files.hpp"
#include "iso9660.hpp"
#include "setup_core.hpp"

// runtime/src/iop/sio2.cpp: what is wrong with a card image, "" when nothing is.
namespace ps2::iop::sio2 {
std::string card_problem(const std::uint8_t *data, std::size_t size);
}

namespace {

// The last failure's detail, for nativeLastError(). The install runs on
// one background thread at a time (the activity serialises it), so a
// plain string is enough.
std::string g_last_error;

std::string from_jstring(JNIEnv *env, jstring s) {
    if (!s) return "";
    const char *chars = env->GetStringUTFChars(s, nullptr);
    if (!chars) return "";
    std::string out(chars);
    env->ReleaseStringUTFChars(s, chars);
    return out;
}

// Forward one progress line to SetupActivity.onNativeProgress(String).
// A failure to deliver a line is not a failure of the install: the
// pending exception is cleared and the work continues.
void progress(JNIEnv *env, jobject thiz, jmethodID mid, const std::string &line) {
    if (!mid) return;
    jstring s = env->NewStringUTF(line.c_str());
    if (!s) {
        env->ExceptionClear();
        return;
    }
    env->CallVoidMethod(thiz, mid, s);
    env->DeleteLocalRef(s);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

}  // namespace

extern "C" {

// The boot program the setup core verifies against (kGameUs.boot_name).
// SetupActivity calls this once when it opens: a returned string proves
// the bridge and the setup core are loaded and linked, before any file
// work depends on them.
JNIEXPORT jstring JNICALL
Java_org_cttrnx_test_SetupActivity_nativeSetupInfo(JNIEnv *env, jobject) {
    return env->NewStringUTF(kGameUs.boot_name);
}

JNIEXPORT jstring JNICALL
Java_org_cttrnx_test_SetupActivity_nativeLastError(JNIEnv *env, jobject) {
    return env->NewStringUTF(g_last_error.c_str());
}

// CttrActivity.nativeCardProblem: what is wrong with the memory card file
// at `path` ("" when it is a whole, sound 8 MB card): the runtime's own
// test, so a card taken here is one the game will take.
JNIEXPORT jstring JNICALL
Java_org_cttrnx_test_CttrActivity_nativeCardProblem(JNIEnv *env, jclass, jstring path) {
    std::string problem;
    try {
        std::ifstream in(from_jstring(env, path), std::ios::binary);
        std::vector<char> data;
        if (in) data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        problem = in.is_open() ? ps2::iop::sio2::card_problem(reinterpret_cast<const std::uint8_t *>(data.data()), data.size())
                               : "the file cannot be read";
    } catch (const std::exception &e) {
        problem = e.what();
    }
    return env->NewStringUTF(problem.c_str());
}

// Verify the image at iso_path and, only if it verifies, install it
// into game_dir. Progress lines go to onNativeProgress. Returns the
// result code documented at the top of this file.
JNIEXPORT jint JNICALL
Java_org_cttrnx_test_SetupActivity_nativeInstall(JNIEnv *env, jobject thiz,
                                                 jstring iso_path,
                                                 jstring game_dir) {
    g_last_error.clear();
    try {
        const std::string iso = from_jstring(env, iso_path);
        const std::string dir = from_jstring(env, game_dir);
        if (iso.empty() || dir.empty()) {
            g_last_error = "the setup was handed an empty path";
            return 101;
        }
        const jmethodID mid = env->GetMethodID(env->GetObjectClass(thiz),
                                               "onNativeProgress",
                                               "(Ljava/lang/String;)V");

        progress(env, thiz, mid, "Checking the disc...");
        VerifiedIso verified;
        VerifyFacts facts;
        const VerifyOutcome outcome = verify_iso(iso, verified, facts);
        if (outcome != VerifyOutcome::kVerified) {
            g_last_error = facts.error;
            return static_cast<jint>(outcome);
        }

        Iso9660 image;
        if (!image.open(iso.c_str())) {
            g_last_error = image.error();
            return 100;
        }
        // The activity already copied the picked image into the app's own
        // storage, so that copy becomes the installed disc.iso by a move
        // on the same disk (instant), and the setup never needs room for
        // the disc twice. install_tree() sees it in place and writes only
        // the small files. If the move is refused, it copies as before.
        const std::string disc = dir + "/disc.iso";
        std::string source = iso;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (std::rename(iso.c_str(), disc.c_str()) == 0) source = disc;
        std::string error;
        auto forward = [&](const std::string &line) { progress(env, thiz, mid, line); };
        if (!install_tree(image, source, dir, verified, InstallOptions{}, forward, error)) {
            g_last_error = error;
            if (source == disc) std::rename(disc.c_str(), iso.c_str());  // the activity clears its own copy away
            return 100;
        }
        return 0;
    } catch (const std::exception &e) {
        g_last_error = e.what();
        return 101;
    } catch (...) {
        g_last_error = "an unknown error inside the setup";
        return 101;
    }
}

}  // extern "C"
