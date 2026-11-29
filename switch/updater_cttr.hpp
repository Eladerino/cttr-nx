// cttr-nx in-app updater: the menu-facing surface.
//
// The work is done by the shared self-updater core (self_updater.h/.cpp, the same file the
// other Switch ports ship). This header is the small, game-side layer the quick menu calls.
//
// Rules this layer keeps:
//   - Menu-triggered only. cttr_update_init() stores the config and resumes an update that was
//     already downloaded on an earlier run; it never touches the network. Nothing checks for
//     updates unless the player presses the row.
//   - Every call here is cheap and non-blocking, safe to call every frame from the menu thread.
//     Network, download, verify and install run on the core's own worker thread.
//   - The release zip mirrors the SD card (switch/cttr-ps2/...). The player's own files are never
//     written: games/ (disc image, memory card, keys) and the logs are denied outright, and
//     config.txt is only created when missing, so menu settings survive an update.
#pragma once

// Baked version (the VERSION file at the repo root, passed in by the build).
const char *cttr_update_version();

// Call once at startup, before the menu can open. No network, no threads.
void cttr_update_init();

// Strings follow the menu language. Call when the language changes (calling it every time the
// menu opens is fine too).
void cttr_update_set_spanish(bool spanish);

// The update row's label, e.g. "Check for updates", "Download 0.2.0", "Restart to update".
const char *cttr_update_label();
// The update row's value/status text: "", "Checking...", "Up to date", "Downloading 42%",
// "0.2.0 ready", "Couldn't check". Never null. Points at a static buffer that the next call
// rewrites, so copy it if you keep it.
const char *cttr_update_state_text();
// One line of help for the row (the menu's help strip).
const char *cttr_update_help();

// A pressed on the update row. Dispatches on the current state: check, download, or install and
// restart. A press while work is in flight does nothing.
void cttr_update_tap();

// The "Later" row exists only while an update is downloaded and waiting for the restart.
bool cttr_update_later_visible();
// A pressed on the Later row: the update stays downloaded and is offered again on the next start.
void cttr_update_later();

// Bumps whenever the state or the download progress changes; repaint the menu when it differs
// from the value seen at the last paint.
unsigned cttr_update_generation();

// True once the new version is installed and the relaunch is queued. The menu should then run
// its normal Quit path (memory card write, then halt): the system starts the new version as
// soon as this process exits.
bool cttr_update_wants_quit();
