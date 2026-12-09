// Checks the auto-loader's steps against a simulated panel (no ROMs needed):
//   c++ -std=c++17 -Iplugin/source plugin/test/auto_loader_test.cpp plugin/source/auto_loader.cpp -o alt && ./alt
// The simulation follows the EPS-16 Plus manual's order: LOAD, (INST), arrows to the file, YES,
// then an instrument button; loading keeps the drive busy for a while and lights that LED.
#include "auto_loader.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

struct FakeEps {
    bool needs_inst = false;          // the LOAD page first shows something else until INST is pressed
    bool yes_loads_directly = false;  // YES alone starts loading (no instrument button needed)
    bool ask_replace = false;         // a question before replacing an instrument
    std::vector<std::string> files;   // names on the disk
    int stage = 0, cursor = 0, busy_until = 0, slot = -1;
    bool disk = false, asked = false;
    LoaderView v;
    std::vector<int> log;

    void show(const std::string &s) { v.disp = (s + std::string(22, ' ')).substr(0, 22); }
    void press(int code, bool down, int now) {
        if (!down) return;
        log.push_back(code);
        if (code == AutoLoader::BTN_LOAD) { stage = 1; v.ann = "LOAD* |"; if (needs_inst) show("LOAD BANK  MYBANK"); else { cursor = 0; show("INST " + files[0]); } }
        else if (code == AutoLoader::BTN_INST && stage == 1) { cursor = 0; show("INST " + files[0]); }
        else if (code == AutoLoader::BTN_DOWN && stage == 1) { cursor = (cursor + 1) % (int)files.size(); show("INST " + files[cursor]); }
        else if (code == AutoLoader::BTN_YES && stage == 1) {
            if (yes_loads_directly) { stage = 3; slot = 0; busy_until = now + 3000; show("LOADING..."); }
            else { stage = 2; show("SELECT INST LOCATION"); }
        }
        else if (stage == 2) for (int i = 0; i < 8; i++) if (code == AutoLoader::SLOT_BTN[i]) {
            slot = i;
            if (ask_replace && v.ind[i]) { stage = 4; show("REPLACE INST? "); }
            else { stage = 3; busy_until = now + 3000; show("LOADING..."); }
        }
        if (code == AutoLoader::BTN_YES && stage == 4 && !asked) { asked = true; }
    }
    void run(int now) {
        if (stage == 4 && asked) { stage = 3; busy_until = now + 3000; show("LOADING..."); }
        v.drive_busy = stage == 3 && now < busy_until;
        if (stage == 3 && now >= busy_until) { stage = 0; v.ind[slot] = 1; v.ann = "| "; show("INST " + files[cursor] + " LOADED"); }
    }
};

static bool scenario(const char *title, FakeEps eps, const std::string &want, int slot, bool expect_ok) {
    AutoLoader al;
    int now = 0;
    al.press = [&](int c, bool d) { eps.press(c, d, now); };
    al.insert = [&](const std::string &) { eps.disk = true; eps.v.disk = true; };
    std::string last;
    al.report = [&](const std::string &m) { last = m; };
    eps.v.booted = true;
    eps.show("EPS-16 PLUS READY");
    al.start("x.efe", want, slot, now);
    for (; now < 200000 && al.busy(); now += 33) { eps.run(now); al.tick(eps.v, now); }
    const bool ok = !al.failed() && !al.busy();
    printf("%-38s %s  (%.1f s) %s\n", title, ok == expect_ok ? "PASS" : "FAIL", now / 1000.0, last.c_str());
    return ok == expect_ok;
}

int main() {
    bool all = true;
    FakeEps a; a.files = { "PIANO 1     " };
    all &= scenario("file shown right after LOAD", a, "PIANO 1", 0, true);
    FakeEps b; b.files = { "STRINGS     " }; b.needs_inst = true;
    all &= scenario("needs INST after LOAD", b, "STRINGS", 3, true);
    FakeEps c; c.files = { "BASS        ", "DRUMS       ", "CHOIR GIRLS " };
    all &= scenario("third file on the disk", c, "CHOIR GIRLS", 1, true);
    FakeEps d; d.files = { "PAD         " }; d.yes_loads_directly = true;
    all &= scenario("YES starts loading by itself", d, "PAD", 0, true);
    FakeEps e; e.files = { "FLUTE       " }; e.ask_replace = true; e.v.ind[2] = 1;
    all &= scenario("replace question answered", e, "FLUTE", 2, true);
    FakeEps f; f.files = { "SAX         " };
    all &= scenario("name not on the disk -> stops", f, "TRUMPET", 0, false);
    FakeEps g; g.files = { "SAX         " };
    {   // the machine is not running: stops with a message
        AutoLoader al; int now = 0; std::string last;
        al.report = [&](const std::string &m) { last = m; };
        al.press = [&](int, bool) {}; al.insert = [&](const std::string &) {};
        al.start("x.efe", "SAX", 0, 0);
        for (; now < 20000 && al.busy(); now += 33) al.tick(g.v, now);
        bool ok = al.failed();
        printf("%-38s %s  %s\n", "not booted -> stops", ok ? "PASS" : "FAIL", last.c_str());
        all &= ok;
    }
    printf(all ? "all passed\n" : "SOME FAILED\n");
    return all ? 0 : 1;
}
