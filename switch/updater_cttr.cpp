// cttr-nx in-app updater: game-side glue over the shared self-updater core.
// See updater_cttr.hpp for the contract.

#include "updater_cttr.hpp"

#include "self_updater.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#ifdef __SWITCH__
#include <switch.h>  // appletRestartProgram
#endif

#ifndef CTTR_NX_VERSION
#define CTTR_NX_VERSION "0.0.0-dev"
#endif

namespace {

// The folder holding cttr-nx.nro, in the stdio form the rest of the port uses (a leading slash,
// no "sdmc:"; newlib's default device is the SD card). A host test can override it.
#ifndef CTTR_UPDATE_ROOT
#define CTTR_UPDATE_ROOT "/switch/cttr-ps2"
#endif
constexpr const char *kRoot = CTTR_UPDATE_ROOT;
constexpr const char *kCaCert = CTTR_UPDATE_ROOT "/cacert.pem";

// Longest prefix wins; anything not listed is overwritten by the release copy.
//   games/      the player's disc image, memory card, keys and patches. Never written.
//   config.txt  the quick menu writes its settings here. Created on a fresh install, never
//               replaced, so an update keeps every setting.
//   *.log       this run's logs (the files are open while the game runs).
//   update*     the updater's own working files; a release zip has no business carrying them.
const selfupd::FileRule kRules[] = {
    {"games/", selfupd::RuleMode::Deny},
    {"config.txt", selfupd::RuleMode::CreateOnly},
    {"stderr.log", selfupd::RuleMode::Deny},
    {"stdout.log", selfupd::RuleMode::Deny},
    {"update", selfupd::RuleMode::Deny},
};

std::once_flag g_init_once;
std::atomic<bool> g_spanish{false};
bool g_restart_requested = false;  // the player pressed "Restart to update"
bool g_later = false;              // the player pressed Later this session
bool g_restart_failed = false;     // appletRestartProgram refused (e.g. started as an applet)
std::atomic<bool> g_wants_quit{false};
std::atomic<unsigned> g_generation{1};
selfupd::Status g_seen{};
char g_text[64];

const char *tr(const char *en, const char *es) { return g_spanish.load(std::memory_order_relaxed) ? es : en; }

// Called from every menu-facing read: notices state/progress changes (generation counter) and
// fires the restart once an accepted install has landed. Never blocks.
selfupd::Status observe() {
    const selfupd::Status st = selfupd::status();
    if (st.state != g_seen.state || st.progress_permille != g_seen.progress_permille ||
        std::strcmp(st.latest, g_seen.latest) != 0) {
        g_seen = st;
        g_generation.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_restart_requested && selfupd::applied() && !g_wants_quit.load(std::memory_order_relaxed) && !g_restart_failed) {
#ifdef __SWITCH__
        // No launch buffer: the restarted boot is a plain start. The relaunch happens when this
        // process exits, which the menu's own Quit path does once it sees cttr_update_wants_quit().
        const Result rc = appletRestartProgram(nullptr, 0);
        if (R_FAILED(rc)) {
            std::fprintf(stderr, "[updater] installed; appletRestartProgram failed (rc 0x%x), restart the game by hand\n", (unsigned)rc);
            g_restart_failed = true;
        } else {
            std::fprintf(stderr, "[updater] installed; relaunch queued, quitting into the new version\n");
            g_wants_quit.store(true, std::memory_order_relaxed);
        }
#else
        g_wants_quit.store(true, std::memory_order_relaxed);
#endif
        g_generation.fetch_add(1, std::memory_order_relaxed);
    }
    return st;
}

} // namespace

const char *cttr_update_version() { return CTTR_NX_VERSION; }

void cttr_update_init() {
    std::call_once(g_init_once, [] {
        selfupd::Config cfg{};
        cfg.repo = "Eladerino/CTTR-NX";
        cfg.app_id = "cttr-nx";  // release asset: cttr-nx-<version>.zip
        cfg.user_agent = "cttr-nx-updater/1.0 (+https://github.com/Eladerino/CTTR-NX)";
        cfg.endpoint = selfupd::Endpoint::List;
        cfg.asset_match = selfupd::AssetMatch::PrefixZip;
        cfg.asset_template = nullptr;
        cfg.baked_version = CTTR_NX_VERSION;
        cfg.compare = selfupd::compare_semver_prerelease;
        cfg.channel = nullptr;
        cfg.install_root = kRoot;
        cfg.zip_prefix = "switch/cttr-ps2/";
        cfg.nro_name = "cttr-nx.nro";
        cfg.file_rules = kRules;
        cfg.file_rule_count = sizeof(kRules) / sizeof(kRules[0]);
        cfg.default_mode = selfupd::RuleMode::Overwrite;
        cfg.cacert_path = kCaCert;
        cfg.auto_download = false;  // the player sees the version first, then chooses to download
        selfupd::init(cfg);         // also resumes an update downloaded on an earlier run
        std::fprintf(stderr, "[updater] version %s, menu-triggered only%s\n", CTTR_NX_VERSION,
                     selfupd::status().state == selfupd::State::ReadyToApply ? "; a downloaded update is waiting" : "");
    });
}

void cttr_update_set_spanish(bool spanish) {
    if (g_spanish.exchange(spanish, std::memory_order_relaxed) != spanish) g_generation.fetch_add(1, std::memory_order_relaxed);
}

const char *cttr_update_label() {
    const selfupd::Status st = observe();
    switch (st.state) {
    case selfupd::State::Available:
        std::snprintf(g_text, sizeof g_text, tr("Download %s", "Descargar %s"), st.latest);
        return g_text;
    case selfupd::State::ReadyToApply:
        if (selfupd::applied()) return g_restart_failed ? tr("Updated: restart the game", "Actualizado: reinicia el juego") : tr("Restarting...", "Reiniciando...");
        return tr("Restart to update", "Reiniciar para actualizar");
    case selfupd::State::Applying:
        return tr("Installing...", "Instalando...");
    case selfupd::State::Failed:
        return tr("Try again", "Reintentar");
    case selfupd::State::Checking:
        return tr("Checking for updates", "Buscando actualizaciones");
    case selfupd::State::Downloading:
    case selfupd::State::Verifying:
        std::snprintf(g_text, sizeof g_text, tr("Downloading %s", "Descargando %s"), st.latest);
        return g_text;
    default:
        return tr("Check for updates", "Buscar actualizaciones");
    }
}

const char *cttr_update_state_text() {
    const selfupd::Status st = observe();
    switch (st.state) {
    case selfupd::State::Checking: return tr("Checking...", "Buscando...");
    case selfupd::State::UpToDate: return tr("Up to date", "Al día");
    case selfupd::State::Available:
        std::snprintf(g_text, sizeof g_text, tr("%s available", "%s disponible"), st.latest);
        return g_text;
    case selfupd::State::Downloading:
        std::snprintf(g_text, sizeof g_text, tr("Downloading %d%%", "Descargando %d%%"), st.progress_permille / 10);
        return g_text;
    case selfupd::State::Verifying: return tr("Verifying...", "Verificando...");
    case selfupd::State::ReadyToApply:
        std::snprintf(g_text, sizeof g_text, tr("%s ready", "%s lista"), st.latest);
        return g_text;
    case selfupd::State::Applying: return tr("Installing...", "Instalando...");
    case selfupd::State::Failed:
        switch (st.reason) {
        case selfupd::FailReason::Offline: return tr("No connection", "Sin conexión");
        case selfupd::FailReason::AssetMissing: return tr("No Switch build in release", "La versión no trae build de Switch");
        case selfupd::FailReason::Tls: return tr("Missing cacert.pem", "Falta cacert.pem");
        default: return tr("Couldn't update", "No se pudo actualizar");
        }
    case selfupd::State::Idle:
    default: return "";
    }
}

const char *cttr_update_help() {
    const selfupd::Status st = observe();
    switch (st.state) {
    case selfupd::State::Available:
        return tr("Download the new version. Your saves, settings and game files are not touched.",
                  "Descarga la nueva versión. Tus partidas, ajustes y archivos del juego no se tocan.");
    case selfupd::State::ReadyToApply:
        return tr("Install the downloaded version and restart the game. The memory card is written first.",
                  "Instala la versión descargada y reinicia el juego. Antes se guarda la tarjeta de memoria.");
    case selfupd::State::Failed:
        return tr("The update could not finish. Nothing was changed. Check the connection and try again.",
                  "La actualización no pudo terminar. No se cambió nada. Revisa la conexión y reinténtalo.");
    default:
        return tr("Look for a newer version of the port online. Only runs when you press it.",
                  "Busca en línea una versión más nueva del port. Solo se ejecuta al pulsarlo.");
    }
}

void cttr_update_tap() {
    switch (selfupd::status().state) {
    case selfupd::State::Idle:
    case selfupd::State::UpToDate:
    case selfupd::State::Failed:
        g_restart_requested = false;
        g_restart_failed = false;
        g_later = false;
        selfupd::request_check();
        break;
    case selfupd::State::Available:
        selfupd::request_download();
        break;
    case selfupd::State::ReadyToApply:
        g_restart_requested = true;
        if (!selfupd::applied()) selfupd::request_apply();  // the restart fires from observe() once it lands
        break;
    default:
        break;  // work in flight: the press changes nothing
    }
    g_generation.fetch_add(1, std::memory_order_relaxed);
    observe();
}

bool cttr_update_later_visible() {
    const selfupd::Status st = observe();
    return st.state == selfupd::State::ReadyToApply && !selfupd::applied() && !g_later;
}

void cttr_update_later() {
    g_later = true;
    std::fprintf(stderr, "[updater] restart declined; the update stays downloaded and is offered again next start\n");
    g_generation.fetch_add(1, std::memory_order_relaxed);
}

unsigned cttr_update_generation() {
    observe();
    return g_generation.load(std::memory_order_relaxed);
}

bool cttr_update_wants_quit() {
    observe();
    return g_wants_quit.load(std::memory_order_relaxed);
}
