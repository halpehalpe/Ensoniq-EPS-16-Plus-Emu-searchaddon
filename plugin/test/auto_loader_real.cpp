// Runs the auto-loader against the real emulated machine (needs your own ROMs and OS disk):
//   make && c++ -O2 -std=c++17 -Isrc -Imusashi -Iplugin/source plugin/test/auto_loader_real.cpp \
//        plugin/source/auto_loader.cpp build/[a-bd-z]*.o build/efe_disk.o -o alr     (all core objects but cli.o)
//   ./alr <romdir> <slot 1-8> file.efe [file2.efe ...]
// Boots from <romdir>/os130.img, then loads each file in turn as the preset browser would, plays a
// note on MIDI channel 9 after each and reports whether sound came out.
#include "eps16.h"
#include "efe_disk.h"
#include "auto_loader.h"
#include "preset_library.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s romdir slot file.efe...\n", argv[0]); return 2; }
    const std::string romdir = argv[1];
    const int slot = atoi(argv[2]) - 1;
    Eps16 m;
    if (!m.load_rom_dir(romdir)) { fprintf(stderr, "no ROMs in %s\n", romdir.c_str()); return 1; }
    m.reset();
    m.insert_disk(romdir + "/os130.img");
    const double step = 0.01;                  // 10 ms of machine time per tick
    double t = 0;
    auto run = [&](double secs) { for (double e = t + secs; t < e; t += step) m.run((int64_t)(m.cpu_clock * step)); m.audio.clear(); };
    run(8);                                     // boot
    printf("booted: \"%s\"\n", m.panel.text().c_str());

    int failures = 0;
    for (int i = 3; i < argc; i++) {
        std::string name;
        if (!PresetLibrary::read_name(argv[i], name)) { printf("%s: not an Ensoniq file\n", argv[i]); failures++; continue; }
        AutoLoader al;
        std::string msg;
        al.press = [&](int c, bool d) { m.panel.button(c, d); };
        al.insert = [&](const std::string &f) {
            std::string path, label, err = efe::make_disk_file({ f }, false, "alr-", path, label);
            if (err.empty()) { m.eject_disk(); m.insert_disk(path); }
        };
        al.report = [&](const std::string &s) { msg = s; };
        const double t0 = t;
        al.start(argv[i], name, slot, (uint32_t)(t * 1000));
        std::string last;
        while (al.busy() && t - t0 < 180) {
            LoaderView v;
            v.disp = m.panel.text(); v.ann = m.panel.annunciators();
            for (int k = 0; k < 16; k++) v.ind[k] = m.panel.ind[k];
            v.disk = m.fdc.has_disk(); v.drive_busy = m.fdc.motor_on(); v.booted = true;
            if (v.disp != last) { printf("  %7.2f  %s\n", t - t0, v.disp.c_str()); last = v.disp; }
            al.tick(v, (uint32_t)(t * 1000));
            m.run((int64_t)(m.cpu_clock * step)); m.audio.clear();
            t += step;
        }
        // play middle C on channel 9 (instrument 1 in the OS disk's MIDI MULTI setup) and listen
        m.midi_in(0x98); m.midi_in(60); m.midi_in(100);
        float peak = 0;
        for (double e = t + 1; t < e; t += step) { m.run((int64_t)(m.cpu_clock * step)); for (float x : m.audio) peak = std::max(peak, std::fabs(x)); m.audio.clear(); }
        m.midi_in(0x98); m.midi_in(60); m.midi_in(0);
        run(1);
        const bool ok = !al.failed() && !al.busy();
        printf("%s %-14s %s in %.1f s, note peak %.3f  -- %s\n", ok ? "OK  " : "FAIL", name.c_str(), ok ? "loaded" : "not loaded", t - t0 - 2, peak, msg.c_str());
        if (!ok || (slot == 0 && peak < 0.01f)) failures++;
    }
    printf(failures ? "%d FAILED\n" : "all loaded\n", failures);
    return failures ? 1 : 0;
}
