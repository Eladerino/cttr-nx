// First-run setup built into cttr-nx.nro (see first_run.cpp).
#pragma once

// Returns true at once when switch/cttr-ps2/games/cttr_us/ is already set up. Otherwise shows the
// setup screen, finds and checks the player's ISO and builds the folder; returns true when the
// game can start, false when the player quit setup.
bool cttr_first_run_setup();
