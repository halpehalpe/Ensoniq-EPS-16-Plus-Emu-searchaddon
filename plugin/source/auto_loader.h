// Preset browser auto-load: puts one instrument file (.efe) in the drive and drives the front panel
// the way a person would (LOAD, find the file, YES, instrument button), watching the display,
// the annunciators and the instrument LEDs to know when each step is done.
//
// It has no dependency on the plug-in or the machine: the editor feeds it what the panel shows
// (tick()) and carries out what it asks for (the press / insert callbacks), so it can be tested on
// its own (test/auto_loader_test.cpp).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

struct LoaderView {
    std::string disp;          // the 22-character display line
    std::string ann;           // lit annunciators, e.g. "LOAD* INST | STOP" (* = blinking)
    uint8_t ind[16] = {};      // 0-7 red "loaded" LEDs, 8-15 yellow "selected" LEDs (0 off 1 on 2 blink)
    bool disk = false;         // a disk is in the drive
    bool drive_busy = false;   // the drive (or SCSI) is working
    bool booted = false;       // the machine runs
};

class AutoLoader {
public:
    // panel button codes (see src/rack_ui.cpp)
    static constexpr int BTN_LOAD = 26, BTN_INST = 15, BTN_YES = 35, BTN_NO = 33, BTN_UP = 10, BTN_DOWN = 11;
    static constexpr int SLOT_BTN[8] = { 2, 8, 14, 20, 4, 34, 28, 22 };   // instrument buttons 1-8

    std::function<void(int code, bool down)> press;          // panel button down / up
    std::function<void(const std::string &efe)> insert;      // put the file on a temporary floppy in the drive
    std::function<void(const std::string &msg)> report;      // a line for the status bar

    // name = the instrument name stored in the file (12 characters, as the display shows it)
    void start(const std::string &efe_path, const std::string &name, int slot /*0-7*/, uint32_t now_ms);
    void cancel();
    void tick(const LoaderView &v, uint32_t now_ms);

    bool busy() const { return st != IDLE && st != DONE && st != FAILED; }
    bool failed() const { return st == FAILED; }
    const std::string &file() const { return path; }
    const std::string &last_error() const { return err; }

    static std::string trim(const std::string &s);
    static bool shows_name(const std::string &disp, const std::string &name);   // the display names the file

private:
    enum State { IDLE, INSERT, WAIT_DISK, LOAD, WAIT_LIST, FIND, ENTER, SLOT, WAIT_LOADED, DONE, FAILED };
    void go(State s, uint32_t now);
    void tap(int code, uint32_t now, uint32_t hold_ms = 120);
    void fail(const std::string &why, const LoaderView &v);
    bool stable(uint32_t now, uint32_t ms) const { return now - disp_changed >= ms; }
    bool question(const LoaderView &v) const;

    State st = IDLE;
    std::string path, name, err;
    int slot = 0;
    uint32_t t_state = 0;      // when the current state began
    uint32_t disp_changed = 0; // when the display last changed
    std::string last_disp, last_ann;
    int held = -1; uint32_t release_at = 0; uint32_t next_ok = 0;   // a button being held / settle time
    int steps = 0;             // arrow presses while looking for the file
    int tried_inst = 0;        // INST pressed to show the instrument files
    int answers = 0;           // questions answered with YES
    bool saw_busy = false;     // the drive worked after the instrument button
    uint8_t ind_before = 0;    // that slot's LED before loading
};
