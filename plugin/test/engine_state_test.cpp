// A project saved and reopened, through the plug-in's engine (needs your own ROMs and OS disk):
//   make && c++ -O2 -std=c++17 -Isrc -Imusashi -Iplugin/source plugin/test/engine_state_test.cpp \
//        plugin/source/eps16_engine.cpp plugin/source/auto_loader.cpp plugin/source/preset_library.cpp \
//        src/settings.cpp build/[a-bd-z]*.o build/efe_disk.o -o est
//   ./est <romdir with eps16plus-u27/u28.bin and os130.img> file.efe
// Engine A boots from the OS disk and loads the instrument as the preset browser does; its state
// is saved. Engine B starts with NO OS disk available, takes the saved state, and must then show
// the same display and play the same notes, sample for sample.
#include "eps16_engine.h"
#include "auto_loader.h"
#include "preset_library.h"
#include "state_io.h"
#include "efe_disk.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

namespace fs = std::filesystem;
static const int BLOCK = 256;

static void blocks(Eps16Engine &e, int n, std::vector<float> *rec = nullptr, const std::vector<EngineMidi> &first = {}) {
    std::vector<float> l(BLOCK), r(BLOCK);
    float *out[8] = { l.data(), r.data(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
    const bool aux[3] = { false, false, false };
    for (int i = 0; i < n; i++) {
        e.process(out, nullptr, nullptr, BLOCK, i == 0 ? first : std::vector<EngineMidi>{}, aux);
        if (rec) for (int k = 0; k < BLOCK; k++) { rec->push_back(l[k]); rec->push_back(r[k]); }
    }
}
static std::vector<EngineMidi> note(int k, int vel) { EngineMidi m{ 0, { 0x90, (uint8_t)k, (uint8_t)vel }, 3 }; return { m }; }
static void phrase(Eps16Engine &e, std::vector<float> &rec) {
    for (int k : { 60, 64, 67, 72 }) { blocks(e, 60, &rec, note(k, 100)); blocks(e, 30, &rec, note(k, 0)); }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s romdir file.efe\n", argv[0]); return 2; }
    const fs::path base = fs::temp_directory_path() / "eps-state-test";
    fs::remove_all(base);
    const fs::path resA = base / "resA", resB = base / "resB", userA = base / "userA", userB = base / "userB";
    for (auto &d : { resA, resB, userA / "roms", userB / "roms" }) fs::create_directories(d);
    for (auto *f : { "eps16plus-u27.bin", "eps16plus-u28.bin" }) {
        fs::copy_file(fs::path(argv[1]) / f, userA / "roms" / f);
        fs::copy_file(fs::path(argv[1]) / f, userB / "roms" / f);
    }
    fs::copy_file(fs::path(argv[1]) / "os130.img", resA / "os130.img");   // only A has the OS disk
    setenv("XDG_DATA_HOME", (base / "xdg").c_str(), 1);

    std::vector<uint8_t> saved;
    std::vector<float> recA, recB;
    std::string dispA, dispB;
    {
        Eps16Engine a;
        a.set_sample_rate(44100);
        if (!a.boot(resA.string(), userA.string())) { printf("FAIL: boot A: %s\n", a.error().c_str()); return 1; }
        blocks(a, 44100 * 8 / BLOCK);
        printf("A booted: \"%s\"\n", a.snapshot().panel.text().c_str());
        std::string name; PresetLibrary::read_name(argv[2], name);
        AutoLoader al;
        al.press = [&](int c, bool d) { a.button(c, d); };
        al.insert = [&](const std::string &f) { a.insert_files({ f }); };
        uint32_t ms = 0;
        al.start(argv[2], name, 0, ms);
        while (al.busy() && ms < 180000) {
            EngineSnapshot s = a.snapshot();
            LoaderView v; v.disp = s.panel.text(); v.ann = s.panel.annunciators();
            for (int k = 0; k < 16; k++) v.ind[k] = s.panel.ind[k];
            v.disk = s.disk; v.drive_busy = s.drive_busy; v.booted = s.booted;
            al.tick(v, ms);
            blocks(a, 4); ms += 4 * BLOCK * 1000 / 44100;
        }
        // (wait until the disk has been quiet for a while: while it is busy the engine runs the machine
        // ahead by the computer's clock, which no two runs do alike)
        blocks(a, 44100 * 3 / BLOCK);
        dispA = a.snapshot().panel.text();
        printf("A loaded %s: %s, \"%s\"\n", name.c_str(), al.failed() ? "FAILED" : "ok", dispA.c_str());
        auto t0 = std::chrono::steady_clock::now();
        saved = a.save_snapshot();
        printf("project state: %zu bytes (%.1f ms)\n", saved.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        blocks(a, 1);                 // (B runs one block when it restores)
        if (getenv("DBG")) { auto x = a.save_snapshot(); FILE *f = fopen("/tmp/snapA.bin", "wb"); fwrite(x.data(), 1, x.size(), f); fclose(f); }
        phrase(a, recA);
    }
    {
        Eps16Engine b;
        b.set_sample_rate(44100);
        if (!b.boot(resB.string(), userB.string())) { printf("FAIL: boot B: %s\n", b.error().c_str()); return 1; }
        blocks(b, 50);
        printf("B before restore: \"%s\" (%s)\n", b.snapshot().panel.text().c_str(), b.snapshot().status.c_str());
        b.restore("", {}, saved);
        blocks(b, 1);                 // the restore runs at the start of the next block
        EngineSnapshot s = b.snapshot();
        dispB = s.panel.text();
        if (getenv("DBG")) { auto x = b.save_snapshot(); FILE *f = fopen("/tmp/snapB.bin", "wb"); fwrite(x.data(), 1, x.size(), f); fclose(f); }
        printf("B restored: \"%s\" (%s)\n", dispB.c_str(), s.status.c_str());
        phrase(b, recB);
    }
    size_t n = std::min(recA.size(), recB.size()), diff = 0; double peak = 0;
    for (size_t i = 0; i < n; i++) { peak = std::max(peak, (double)std::fabs(recA[i])); if (recA[i] != recB[i]) diff++; }
    if (getenv("DBG")) {
        FILE *f = fopen("/tmp/recA.raw", "wb"); fwrite(recA.data(), 4, recA.size(), f); fclose(f);
        f = fopen("/tmp/recB.raw", "wb"); fwrite(recB.data(), 4, recB.size(), f); fclose(f);
    }
    printf("phrase: %zu samples, peak %.3f, %zu differ\n", n, peak, diff);
    // an older project (no machine state) whose disk in the drive was an instrument disk: the EPS must
    // start from the OS disk and get the project's disk afterwards
    bool old_ok = false;
    {
        std::string disk, label;
        efe::make_disk_file({ argv[2] }, false, "est-", disk, label);
        const fs::path keep = base / "project-disk.img";
        fs::copy_file(disk, keep);
        fs::create_directories(base / "userC" / "roms");
        for (auto *f : { "eps16plus-u27.bin", "eps16plus-u28.bin" }) fs::copy_file(fs::path(argv[1]) / f, base / "userC" / "roms" / f);
        Eps16Engine c;
        c.set_sample_rate(44100);
        c.boot(resA.string(), (base / "userC").string());
        c.restore(keep.string(), {}, {});
        blocks(c, 44100 * 10 / BLOCK);
        EngineSnapshot s = c.snapshot();
        old_ok = s.panel.text().find("NOT ON DISK") == std::string::npos && s.floppy == keep.string();
        printf("older project: \"%s\", drive: %s -> %s\n", s.panel.text().c_str(), s.floppy.c_str(), old_ok ? "ok" : "FAIL");
    }
    const bool ok = dispA == dispB && diff == 0 && peak > 0.01 && old_ok;
    printf(ok ? "PASS\n" : "FAIL\n");
    fs::remove_all(base);
    return ok ? 0 : 1;
}
