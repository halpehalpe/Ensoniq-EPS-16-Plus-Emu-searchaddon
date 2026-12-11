// Machine snapshots: the state of every chip, the CPU and the memories, so that a project reopens
// exactly as it was saved (the OS in memory, the instruments, every edit, the effect running).
//
// Not kept: host callbacks and settings that come from the program (clock rates, options), the
// Flash Bank's contents (they live in its own file) and the SCSI drives' contents (their image files).
#include "eps16.h"
#include "state_io.h"
#include <cstring>
extern "C" {
#include "m68k.h"
}

// ------------------------------------------------------------------ chips

void Duart::snapshot(StateIO &io) {
    io.pod(ip); io.pod(opr); io.pod(ivr);
    for (auto &c : chan) {
        io.pod(c.mr1); io.pod(c.mr2); io.pod(c.csr); io.pod(c.sr); io.pod(c.mrptr);
        io.pod(c.rx_en); io.pod(c.tx_en);
        io.deq(c.rxq);
        io.pod(c.fifo); io.pod(c.fifo_n);
        io.pod(c.thr); io.pod(c.thr_full);
        io.pod(c.tx_busy); io.pod(c.tx_t); io.pod(c.tx_sh);
        io.pod(c.rx_t);
    }
    io.pod(acr); io.pod(imr); io.pod(isr); io.pod(ipcr); io.pod(opcr);
    io.pod(ctur); io.pod(ctlr); io.pod(counter);
    io.pod(ct_running); io.pod(ct_half); io.pod(half_period_irq);
    io.pod(ct_acc); io.pod(irq_state);
}

void Hd63450::snapshot(StateIO &io) {
    io.pod(chan); io.pod(gcr); io.pod(irq_state);
}

void ES5505::snapshot(StateIO &io) {
    io.pod(m_voice); io.pod(m_active); io.pod(m_irqv); io.pod(m_page); io.pod(m_sermode);
    io.pod(m_ch); io.pod(ser3_in);
}

void ES5510::snapshot(StateIO &io) {
    io.pod(state); io.pod(alu); io.pod(mulacc); io.pod(ram); io.pod(ram_p); io.pod(ram_pp);
    io.pod(halt_asserted); io.pod(read_pending); io.pod(pc); io.pod(refresh_pc);
    io.pod(gpr); io.pod(ser); io.pod(machl); io.pod(mac_overflow); io.pod(dil);
    io.pod(memsiz); io.pod(memmask); io.pod(memincrement); io.pod(memshift);
    io.pod(dlength); io.pod(abase); io.pod(bbase); io.pod(dbase); io.pod(sigreg);
    io.pod(mulshift); io.pod(ccr); io.pod(cmr); io.pod(dol); io.pod(dol_count);
    io.pod(instr); io.pod(dec);
    io.pod(dram_mask);
    io.vec(dram, DRAM_SIZE);
    if (io.storing() && dram.size() != DRAM_SIZE) dram.resize(DRAM_SIZE, 0);
    io.pod(dol_latch); io.pod(dil_latch); io.pod(gpr_latch); io.pod(dadr_latch); io.pod(instr_latch);
    io.pod(ram_ctl); io.pod(host_control); io.pod(host_serial);
}

void Panel::snapshot(StateIO &io) {
    io.pod(disp); io.pod(attr); io.pod(ind); io.pod(ind2); io.pod(ind3);
    io.pod(meter); io.pod(meter_a); io.pod(meter_peak); io.pod(cx); io.pod(mode60);
    io.pod(attr_active); io.pod(field_start); io.pod(field_end); io.pod(field_old_end); io.pod(field_writes);
    io.pod(field_open); io.pod(field_rewrite); io.pod(updates); io.pod(pending);
    if (io.storing()) { held = 0; updates++; }   // no button is held down in the reopened project
}

void Wd1772::snapshot(StateIO &io) {
    io.str(path);
    io.vec(ede_header, 1u << 16);
    io.vec(hfe_img.file, 8u << 20);
    io.pod(hfe_img.first_id);
    io.vec(disk, 8u << 20);
    io.pod(tracks); io.pod(heads); io.pod(spt); io.pod(ssize); io.pod(mirage_);
    io.pod(write_protect); io.pod(side); io.pod(first_sector); io.pod(dirty); io.pod(activity);
    io.pod(status); io.pod(track); io.pod(sector); io.pod(data); io.pod(cmd);
    io.pod(head_pos); io.pod(dir); io.pod(m_drq); io.pod(m_intrq); io.pod(m_motor);
    io.pod(step_count); io.pod(state); io.pod(delay); io.pod(byte_timer); io.pod(pos);
    io.pod(multi); io.pod(type1);
    io.vec(buf, 1u << 16);
}

void Wd33c93::snapshot(StateIO &io) {
    io.pod(phase); io.pod(regs); io.pod(addr); io.pod(aux);
    io.deq(irqs, 1024);
    io.vec(buf, 64u << 20);
    uint64_t p = pos; io.pod(p); if (io.storing()) pos = (size_t)p;
    io.pod(xfer_left); io.pod(target); io.pod(cdb); io.pod(cdb_len); io.pod(irq_state);
    // the activity counters: the machine compares their sum with the last one it saw (disk_act)
    uint32_t act = activity.load(), wr = writes.load();
    io.pod(act); io.pod(wr);
    if (io.storing()) { activity = act; writes = wr; }
}

void DacOut::snapshot(StateIO &io) {
    io.pod(hist); io.pod(hp_x); io.pod(hp_y); io.pod(n); io.pod(t_next); io.pod(noise);
}

void FlashBank::snapshot(StateIO &io) {
    io.pod(chip); io.pod(all_read); io.pod(activity);
}

// ------------------------------------------------------------------ the machine

static const uint32_t STATE_MAGIC = 0x53535045;   // "EPSS"
static const uint32_t STATE_VERSION = 1;

static uint64_t fnv(const std::vector<uint8_t> &v) {
    uint64_t h = 1469598103934665603ull;
    for (uint8_t b : v) { h ^= b; h *= 1099511628211ull; }
    return h;
}

// The order of everything below is the snapshot's format: change it only with STATE_VERSION.
static void machine_state(Eps16 &m, StateIO &io, uint64_t rom_hash, std::vector<uint8_t> &cpu) {
    uint32_t magic = STATE_MAGIC, version = STATE_VERSION;
    io.keep(magic); io.keep(version);
    if (magic != STATE_MAGIC || version != STATE_VERSION) { io.ok = false; return; }
    uint64_t h = rom_hash; io.keep(h);
    if (h != rom_hash) { io.ok = false; return; }   // another ROM: its OS state would not fit
    uint32_t n = (uint32_t)cpu.size(); io.keep(n);
    if (n != m68k_state_size()) { io.ok = false; return; }
    cpu.resize(n);
    io.keep_bytes(cpu.data(), n);
    m.state_body(io);
}

void Eps16::state_body(StateIO &io) {
    io.vec(ram, 16u << 20);
    if (io.storing()) ram_mask = (uint32_t)ram.size() - 1;
    io.vec(wave, 32u << 20);
    if (io.storing()) wave_words = (uint32_t)wave.size();
    io.pod(total_cycles); io.pod(disk_clock); io.pod(disk_act);
    io.pod(otis_acc); io.pod(duart_acc); io.pod(boot_overlay);
    io.pod(irq_duart); io.pod(irq_dmac); io.pod(irq_otis);
    io.pod(ser_clock); io.pod(ser_next); io.pod(esp_rate);
    io.pod(in_pos); io.pod(in_last); io.pod(dskchg); io.pod(last_steps);
    io.pod(op_pins); io.pod(analog);
    io.vec(audio, 1u << 20); io.vec(audio_aux, 3u << 20);   // output made but not yet taken by the host
    duart.snapshot(io);
    fdc.snapshot(io);
    dmac.snapshot(io);
    otis.snapshot(io);
    esp.snapshot(io);
    panel.snapshot(io);
    scsi.snapshot(io);
    flash.snapshot(io);
    dac.snapshot(io);
}

std::vector<uint8_t> Eps16::save_state() {
    std::vector<uint8_t> out;
    out.reserve(ram.size() + wave.size() * 2 + (4u << 20));
    std::vector<uint8_t> cpu(m68k_state_size());
    m68k_state_get(cpu.data());
    StateIO io = StateIO::saver(out);
    machine_state(*this, io, fnv(rom), cpu);
    return out;
}

bool Eps16::load_state(const std::vector<uint8_t> &data, std::string *why) {
    const uint64_t rh = fnv(rom);
    {   // read it through once without changing anything: a damaged or foreign snapshot is refused whole
        std::vector<uint8_t> cpu(m68k_state_size());
        StateIO chk = StateIO::loader(data, true);
        machine_state(*this, chk, rh, cpu);
        if (!chk.ok || chk.pos != data.size()) {
            if (why) *why = "the saved machine state is damaged or from another ROM or emulator version";
            return false;
        }
    }
    std::vector<uint8_t> cpu(m68k_state_size());
    StateIO io = StateIO::loader(data, false);
    machine_state(*this, io, rh, cpu);
    if (!io.ok) { if (why) *why = "the saved machine state could not be read"; return false; }
    m68k_state_set(cpu.data());
    {   // the input queue and the converters start afresh
        std::lock_guard<std::mutex> g(input_mx);
        input.clear();
    }
    return true;
}
