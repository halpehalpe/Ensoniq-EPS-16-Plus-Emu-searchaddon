#include "auto_loader.h"
#include <algorithm>
#include <cctype>

constexpr int AutoLoader::SLOT_BTN[8];

namespace {
// how long each step may take before the loader gives up (ms)
constexpr uint32_t T_DISK = 6000, T_LIST = 8000, T_STEP = 4000, T_SLOT = 6000, T_LOADED = 120000;
std::string upper(std::string s) { for (auto &c : s) c = (char)std::toupper((unsigned char)c); return s; }
}

std::string AutoLoader::trim(const std::string &s) {
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

bool AutoLoader::shows_name(const std::string &disp, const std::string &nm) {
    const std::string n = upper(trim(nm)), d = upper(disp);
    if (n.empty()) return false;
    if (d.find(n) != std::string::npos) return true;
    // the display may cut long names: the first 8 characters are enough
    return n.size() > 8 && d.find(n.substr(0, 8)) != std::string::npos;
}

bool AutoLoader::question(const LoaderView &v) const { return v.disp.find('?') != std::string::npos; }

void AutoLoader::start(const std::string &efe, const std::string &nm, int s, uint32_t now) {
    cancel();
    path = efe; name = trim(nm); slot = std::clamp(s, 0, 7);
    err.clear(); steps = 0; tried_inst = 0; answers = 0; saw_busy = false;
    go(INSERT, now);
}

void AutoLoader::cancel() {
    if (held >= 0 && press) press(held, false);
    held = -1;
    if (busy()) st = IDLE;
}

void AutoLoader::go(State s, uint32_t now) { st = s; t_state = now; }

void AutoLoader::tap(int code, uint32_t now, uint32_t hold_ms) {
    if (press) press(code, true);
    held = code; release_at = now + hold_ms;
    next_ok = release_at + 250;            // let the OS react before looking again
}

void AutoLoader::fail(const std::string &why, const LoaderView &v) {
    err = why + " (display: \"" + trim(v.disp) + "\"" + (v.ann.empty() ? "" : ", " + v.ann) + ")";
    st = FAILED;
    if (report) report("Auto-load stopped: " + err);
}

void AutoLoader::tick(const LoaderView &v, uint32_t now) {
    if (v.disp != last_disp || v.ann != last_ann) { last_disp = v.disp; last_ann = v.ann; disp_changed = now; }
    if (held >= 0) {                        // finish a button press first
        if ((int32_t)(now - release_at) < 0) return;
        if (press) press(held, false);
        held = -1;
    }
    if (!busy() || (int32_t)(now - next_ok) < 0) return;
    const uint32_t in_state = now - t_state;

    switch (st) {
    case INSERT:
        if (!v.booted) { if (in_state > T_DISK) fail("the sampler has not started", v); return; }
        if (insert) insert(path);
        go(WAIT_DISK, now);
        return;
    case WAIT_DISK:
        if (v.disk && !v.drive_busy && in_state > 600) { go(LOAD, now); return; }
        if (in_state > T_DISK) fail("the instrument did not go in the drive", v);
        return;
    case LOAD:
        ind_before = v.ind[slot];
        tap(BTN_LOAD, now);
        go(WAIT_LIST, now);
        return;
    case WAIT_LIST:
        if (v.drive_busy || !stable(now, 500) || in_state < 700) {
            if (in_state > T_LIST) fail("LOAD did not show the disk", v);
            return;
        }
        if (shows_name(v.disp, name)) { go(ENTER, now); return; }
        if (!tried_inst) { tried_inst = 1; tap(BTN_INST, now); go(WAIT_LIST, now); return; }   // "LOAD, then INST"
        go(FIND, now);
        return;
    case FIND:
        if (v.drive_busy || !stable(now, 300)) { if (in_state > T_STEP) fail("the display does not settle", v); return; }
        if (shows_name(v.disp, name)) { go(ENTER, now); return; }
        if (++steps > 40) { fail("could not find \"" + name + "\" in the LOAD list", v); return; }
        tap(BTN_DOWN, now);
        go(FIND, now);
        return;
    case ENTER:
        tap(BTN_YES, now);
        go(SLOT, now);
        return;
    case SLOT:
        if (v.drive_busy) { saw_busy = true; go(WAIT_LOADED, now); return; }   // YES already started loading
        if (!stable(now, 400)) { if (in_state > T_SLOT) fail("no answer after YES", v); return; }
        tap(SLOT_BTN[slot], now);
        go(WAIT_LOADED, now);
        return;
    case WAIT_LOADED: {
        // the OS 1.30 says "LOADING <name>" and blinks the instrument's LED, then "FILE LOADED"
        const bool loading_shown = v.disp.find("LOADING") != std::string::npos || v.ind[slot] % 3 == 2;
        if (v.drive_busy || loading_shown) { saw_busy = true; if (v.drive_busy) return; }
        if (question(v) && answers < 2 && stable(now, 300)) { answers++; tap(BTN_YES, now); return; }   // a question: answer YES
        const bool loaded_shown = v.disp.find("LOADED") != std::string::npos;
        if (saw_busy && !loading_shown && v.ind[slot] % 3 == 1 && (loaded_shown || stable(now, 800))) {
            st = DONE;
            if (report) report("Loaded " + name + " into instrument " + std::to_string(slot + 1));
            return;
        }
        if (in_state > T_LOADED) fail("loading did not finish", v);
        else if (!saw_busy && in_state > T_SLOT) fail("the instrument button did not start loading", v);
        return;
    }
    default:
        return;
    }
}
