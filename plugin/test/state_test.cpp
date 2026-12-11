// Snapshot round trip against the real emulated machine (needs your own ROMs and OS disk):
//   make && c++ -O2 -std=c++17 -Isrc -Imusashi -Iplugin/source plugin/test/state_test.cpp \
//        plugin/source/auto_loader.cpp build/[a-bd-z]*.o build/efe_disk.o -o st
//   ./st <romdir> file.efe
// Boots, loads the instrument, plays a note, then takes a snapshot. Machine A carries on playing a
// phrase; machine B starts from nothing, loads the snapshot and plays the same phrase. Both must
// produce the same sound and end with the same memory.
#include "eps16.h"
#include "efe_disk.h"
#include "auto_loader.h"
#include "preset_library.h"
#include "state_io.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static const double STEP = 0.01;

static void phrase(Eps16 &m, std::vector<float> &rec) {
    const int notes[] = { 60, 64, 67, 72, 67, 64 };
    for (int n : notes) {
        m.midi_in(0x98); m.midi_in((uint8_t)n); m.midi_in(100);
        for (int k = 0; k < 25; k++) { m.run((int64_t)(m.cpu_clock * STEP)); rec.insert(rec.end(), m.audio.begin(), m.audio.end()); m.audio.clear(); }
        m.midi_in(0x98); m.midi_in((uint8_t)n); m.midi_in(0);
        for (int k = 0; k < 10; k++) { m.run((int64_t)(m.cpu_clock * STEP)); rec.insert(rec.end(), m.audio.begin(), m.audio.end()); m.audio.clear(); }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s romdir file.efe\n", argv[0]); return 2; }
    const std::string romdir = argv[1];
    std::vector<float> recA, recB;
    std::vector<uint8_t> snap;
    std::vector<uint8_t> ramA, ramB; std::vector<uint16_t> waveA, waveB;
    std::string dispA, dispB;
    {
        Eps16 m;
        if (!m.load_rom_dir(romdir)) { fprintf(stderr, "no ROMs\n"); return 1; }
        m.reset();
        m.insert_disk(romdir + "/os130.img");
        double t = 0;
        auto run = [&](double s) { for (double e = t + s; t < e; t += STEP) m.run((int64_t)(m.cpu_clock * STEP)); m.audio.clear(); };
        run(8);
        std::string name; PresetLibrary::read_name(argv[2], name);
        AutoLoader al;
        al.press = [&](int c, bool d) { m.panel.button(c, d); };
        al.insert = [&](const std::string &f) {
            std::string path, label, err = efe::make_disk_file({ f }, false, "st-", path, label);
            if (err.empty()) { m.eject_disk(); m.insert_disk(path); }
        };
        al.start(argv[2], name, 0, (uint32_t)(t * 1000));
        for (double t0 = t; al.busy() && t - t0 < 180; t += STEP) {
            LoaderView v; v.disp = m.panel.text(); v.ann = m.panel.annunciators();
            for (int k = 0; k < 16; k++) v.ind[k] = m.panel.ind[k];
            v.disk = m.fdc.has_disk(); v.drive_busy = m.fdc.motor_on(); v.booted = true;
            al.tick(v, (uint32_t)(t * 1000));
            m.run((int64_t)(m.cpu_clock * STEP)); m.audio.clear();
        }
        printf("loaded %s: %s, display \"%s\"\n", name.c_str(), al.failed() ? "FAILED" : "ok", m.panel.text().c_str());
        // a held note across the snapshot, so the snapshot catches a voice mid-sound
        m.midi_in(0x98); m.midi_in(55); m.midi_in(90);
        for (int k = 0; k < 37; k++) { m.run((int64_t)(m.cpu_clock * STEP) + 17); m.audio.clear(); }
        snap = m.save_state();
        const std::vector<uint8_t> packed = state_pack(snap);
        printf("snapshot %zu bytes, packed %zu bytes\n", snap.size(), packed.size());
        std::vector<uint8_t> unpacked;
        if (!state_unpack(packed.data(), packed.size(), unpacked) || unpacked != snap) { printf("FAIL: pack round trip\n"); return 1; }
        // machine A carries on
        m.midi_in(0x98); m.midi_in(55); m.midi_in(0);
        phrase(m, recA);
        ramA = m.ram; waveA = m.wave; dispA = m.panel.text();
    }
    {
        Eps16 m;                                   // machine B: nothing loaded, no disk
        m.load_rom_dir(romdir);
        m.reset();
        m.run((int64_t)(m.cpu_clock * 0.3));       // let it get somewhere else first
        m.audio.clear();
        std::string why;
        if (!m.load_state(snap, &why)) { printf("FAIL: load_state: %s\n", why.c_str()); return 1; }
        printf("restored, display \"%s\"\n", m.panel.text().c_str());
        m.midi_in(0x98); m.midi_in(55); m.midi_in(0);
        phrase(m, recB);
        ramB = m.ram; waveB = m.wave; dispB = m.panel.text();
        // a damaged snapshot is refused and leaves the machine alone
        std::vector<uint8_t> bad(snap.begin(), snap.begin() + (long)snap.size() / 2);
        const std::vector<uint8_t> before = m.ram;
        printf("half a snapshot: %s\n", m.load_state(bad, &why) ? "accepted (FAIL)" : ("refused: " + why).c_str());
        if (m.ram != before) { printf("FAIL: refused snapshot changed the machine\n"); return 1; }
    }
    const size_t skip = 0;
    size_t n = std::min(recA.size(), recB.size()), diff = 0; double peak = 0, maxd = 0;
    for (size_t i = skip; i < n; i++) { peak = std::max(peak, (double)std::fabs(recA[i])); const double d = std::fabs(recA[i] - recB[i]); if (d > 0) diff++; maxd = std::max(maxd, d); }
    printf("audio: %zu samples, peak %.3f, %zu differ, max difference %.2e\n", n, peak, diff, maxd);
    printf("RAM same: %s, sound memory same: %s, display A \"%s\" B \"%s\"\n", ramA == ramB ? "yes" : "NO", waveA == waveB ? "yes" : "NO", dispA.c_str(), dispB.c_str());
    const bool ok = recA.size() == recB.size() && diff == 0 && ramA == ramB && waveA == waveB && dispA == dispB && peak > 0.01;
    printf(ok ? "PASS\n" : "FAIL\n");
    return ok ? 0 : 1;
}
