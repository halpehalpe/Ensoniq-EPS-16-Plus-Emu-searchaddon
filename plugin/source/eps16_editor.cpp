#include "eps16_editor.h"
#include "efe_disk.h"
#include "vstgui/lib/platform/iplatformbitmap.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cdatabrowser.h"
#include "vstgui/lib/idatabrowserdelegate.h"
#include <cstring>
#include <string>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <functional>
#include <filesystem>

namespace Eps16Vst {

using namespace VSTGUI;

static uint32_t now_ms() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// disk images (.img, Giebler .ede/.eda, SCSI images) go in the drive / on the SCSI bus; instrument
// files (.efe/.efa) given together go on one temporary floppy
static void put_in_drive(Plugin *plug, const std::vector<std::string> &files) {
    std::vector<std::string> efes;
    for (auto &f : files) { if (efe::is_single_file(f)) efes.push_back(f); else plug->engine().insert_disk(f); }
    if (!efes.empty()) plug->engine().insert_files(efes);
}

// ------------------------------------------------------------------ drop target
class RackDrop : public NonAtomicReferenceCounted, public DropTargetAdapter {
public:
    explicit RackDrop(Plugin *p) : plug(p) {}
    DragOperation onDragEnter(DragEventData d) override { return has_file(d) ? DragOperation::Copy : DragOperation::None; }
    DragOperation onDragMove(DragEventData d) override { return has_file(d) ? DragOperation::Copy : DragOperation::None; }
    bool onDrop(DragEventData d) override {
        bool any = false;
        std::vector<std::string> files;
        for (uint32_t i = 0; i < d.drag->getCount(); i++) {
            const void *buf = nullptr; IDataPackage::Type t;
            d.drag->getData(i, buf, t);
            if (t != IDataPackage::kFilePath || !buf) continue;
            files.push_back((const char *)buf);
            any = true;
        }
        put_in_drive(plug, files);
        return any;
    }
private:
    static bool has_file(DragEventData d) {
        for (uint32_t i = 0; d.drag && i < d.drag->getCount(); i++) if (d.drag->getDataType(i) == IDataPackage::kFilePath) return true;
        return false;
    }
    Plugin *plug;
};

// ------------------------------------------------------------------ rack view
class RackView : public CView {
public:
    RackView(const CRect &r, Plugin *p, int render_px)
        : CView(r), plug(p), off(render_px) {
        bmp = makeOwned<CBitmap>(CPoint(r.getWidth(), r.getHeight()), (double)render_px / r.getWidth());
        drop = makeOwned<RackDrop>(p);
    }
    bool ready() const { return off.ok() && bmp && bmp->getPlatformBitmap(); }

    void update(const EngineSnapshot &snap) {
        if (!ready()) return;
        bool held[64] = {};
        if (held_button >= 0 && held_button < 64) held[held_button] = true;
        if (arrows_both) held[10] = held[11] = true;
        if (rec_latched) held[3] = true;
        RackState rs;
        rs.panel = &snap.panel; rs.ticks = now_ms(); rs.held = held;
        rs.volume = (float)volume_value(); rs.data = (float)data;
        rs.disk = snap.disk; rs.drive_busy = snap.drive_busy; rs.scsi_activity = snap.scsi_activity; rs.scsi_writes = snap.scsi_writes;
        rs.power_held = power_held;
        // draw only when something visible changed (the panel is drawn by the software renderer)
        {
            const uint32_t t = rs.ticks;
            if (snap.scsi_activity != seen_scsi || snap.scsi_writes != seen_scsiw) { seen_scsi = snap.scsi_activity; seen_scsiw = snap.scsi_writes; scsi_t = t; }
            uint64_t hb = 0;
            for (int i = 0; i < 64; i++) if (held[i]) hb |= 1ull << i;
            char k[256];
            snprintf(k, sizeof k, "%llu %u %llx %.4f %.4f %d %d %u %d", (unsigned long long)snap.panel.updates, (t / 250) & 1, (unsigned long long)hb,
                     rs.volume, rs.data, (int)snap.disk, (int)snap.drive_busy, t - scsi_t < 1500 ? t / 25 : 0, (int)power_held);
            size_t n = strlen(k);
            (void)n;
            std::string key = k;                 // (and the display itself)
            const Panel &pn = snap.panel;
            key.append(pn.disp, Panel::COLS);
            key.append((const char *)pn.attr, Panel::COLS);
            key.append((const char *)pn.ind, 16); key.append((const char *)pn.ind2, 16); key.append((const char *)pn.ind3, 16);
            key += std::to_string(pn.meter) + "," + std::to_string(pn.meter_a) + "," + std::to_string(pn.meter_peak);
            if (last_key == key) return;
            last_key = key;
        }
        // only what changed is drawn again, copied, and invalidated
        if (!off.render(rs)) return;
        const SDL_Rect d = off.dirty();
        copy_pixels(d.x, d.y, d.w, d.h);
        const CRect v = getViewSize();
        const double sc = v.getWidth() / (double)off.width();
        CRect inv(v.left + std::floor(d.x * sc) - 1, v.top + std::floor(d.y * sc) - 1, v.left + std::ceil((d.x + d.w) * sc) + 1, v.top + std::ceil((d.y + d.h) * sc) + 1);
        invalidRect(inv);
    }

    void draw(CDrawContext *ctx) override {
        if (bmp) bmp->draw(ctx, getViewSize());
        setDirty(false);
    }

    void onMouseDownEvent(MouseDownEvent &e) override {
        CPoint p = to_px(e.mousePosition);
        RackUI &ui = off.ui();
        int bi = ui.button_at((int)p.x, (int)p.y);
        Eps16Engine &eng = plug->engine();
        if (!e.buttonState.isLeft()) {
            // right click on an arrow = both arrows: the OS jumps to the middle of the range
            if (e.buttonState.isRight() && (bi == 10 || bi == 11)) {
                arrows_both = true; eng.button(10, true); eng.button(11, true); e.consumed = true;
            }
            return;
        }
        if (bi == 3) { rec_latched = !rec_latched; eng.button(3, rec_latched); }   // RECORD latches
        else if (bi >= 0) { held_button = bi; eng.button(bi, true); }
        else {
            RackUI::Area a = ui.area_at((int)p.x, (int)p.y);
            if (a == RackUI::POWER) { power_held = true; power_t = now_ms(); }
            else if (a == RackUI::EJECT) eng.eject_disk();
            else if (a == RackUI::DRIVE) { if (on_drive) on_drive(); }
            else if (hit(ui.volume_slider(), p)) { drag = 1; drag_to(p); }
            else if (hit(ui.data_slider(), p)) { drag = 2; drag_to(p); }
        }
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent &e) override {
        if (drag) { drag_to(to_px(e.mousePosition)); e.consumed = true; }
    }
    void onMouseUpEvent(MouseUpEvent &e) override {
        Eps16Engine &eng = plug->engine();
        if (power_held) {
            power_held = false;
            if (now_ms() - power_t >= 700) eng.power_reset();
        }
        if (arrows_both) { eng.button(11, false); eng.button(10, false); arrows_both = false; }
        if (held_button >= 0) { eng.button(held_button, false); held_button = -1; }
        drag = 0;
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent &e) override {
        if (held_button >= 0) { plug->engine().button(held_button, false); held_button = -1; }
        drag = 0; power_held = false;
        e.consumed = true;
    }
    void onMouseWheelEvent(MouseWheelEvent &e) override {      // wheel = up / down arrows
        if (e.deltaY == 0) return;
        int idx = e.deltaY > 0 ? 10 : 11;
        plug->engine().button(idx, true); plug->engine().button(idx, false);
        e.consumed = true;
    }
    SharedPointer<IDropTarget> getDropTarget() override { return drop; }

    std::function<void()> on_drive;

private:
    double volume_value() { return plug->getParamNormalized(kVolume); }
    CPoint to_px(CPoint where) const {
        CPoint p = where - getViewSize().getTopLeft();
        double k = (double)off.width() / getViewSize().getWidth();
        return CPoint(p.x * k, p.y * k);
    }
    static bool hit(const RackUI::Slider &s, CPoint p) {
        double m = s.w;                      // the knob overhangs the travel
        return p.x >= s.x - 4 && p.x < s.x + s.w + 4 && p.y >= s.y - m && p.y < s.y + s.h + m;
    }
    void drag_to(CPoint p) {
        RackUI::Slider s = drag == 1 ? off.ui().volume_slider() : off.ui().data_slider();
        double v = 1.0 - (p.y - s.y) / s.h;
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        if (drag == 1) plug->edit_volume(v), plug->engine().analog(Eps16::AN_VOLUME, (uint16_t)(v * 1023));
        else { data = v; plug->engine().analog(Eps16::AN_DATA, (uint16_t)(280 + v * (985 - 280))); }
    }
    void copy_pixels(int x0, int y0, int cw, int ch) {
        auto pb = bmp->getPlatformBitmap();
        auto acc = pb->lockPixels(true);
        if (!acc) return;
        uint8_t *dst = acc->getAddress();
        uint32_t bpr = acc->getBytesPerRow();
        int w = std::min<int>(off.width(), (int)pb->getSize().x), h = std::min<int>(off.height(), (int)pb->getSize().y);
        auto fmt = acc->getPixelFormat();
        const int xe = std::min(w, x0 + cw), ye = std::min(h, y0 + ch);
        for (int y = std::max(0, y0); y < ye; y++) {
            const uint32_t *src = (const uint32_t *)((const uint8_t *)off.pixels() + (size_t)y * off.pitch());
            uint8_t *d = dst + (size_t)y * bpr;
            d += (size_t)std::max(0, x0) * 4;
            for (int x = std::max(0, x0); x < xe; x++, d += 4) {
                uint32_t c = src[x];
                uint8_t r = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c, a = 255;
                switch (fmt) {
                case IPlatformBitmapPixelAccess::kARGB: d[0] = a; d[1] = r; d[2] = g; d[3] = b; break;
                case IPlatformBitmapPixelAccess::kRGBA: d[0] = r; d[1] = g; d[2] = b; d[3] = a; break;
                case IPlatformBitmapPixelAccess::kABGR: d[0] = a; d[1] = b; d[2] = g; d[3] = r; break;
                case IPlatformBitmapPixelAccess::kBGRA: d[0] = b; d[1] = g; d[2] = r; d[3] = a; break;
                }
            }
        }
    }

    Plugin *plug;
    RackOffscreen off;
    SharedPointer<CBitmap> bmp;
    SharedPointer<RackDrop> drop;
    int held_button = -1, drag = 0;
    bool rec_latched = false, power_held = false, arrows_both = false;
    uint32_t power_t = 0;
    double data = 0.5;
    std::string last_key;                 // what the last drawing showed
    uint32_t seen_scsi = 0, seen_scsiw = 0, scsi_t = 0;
};


// ------------------------------------------------------------------ preset list
// three columns (folder, file, instrument name); choosing a row (click, arrow keys, < >) loads it
class PresetDelegate : public DataBrowserDelegateAdapter {
public:
    explicit PresetDelegate(Editor *e) : ed(e) {}
    int32_t dbGetNumRows(CDataBrowser *) override { return (int32_t)ed->presets().visible().size(); }
    int32_t dbGetNumColumns(CDataBrowser *) override { return 3; }
    CCoord dbGetRowHeight(CDataBrowser *) override { return 20; }
    CCoord dbGetHeaderHeight(CDataBrowser *) override { return 20; }
    CCoord dbGetCurrentColumnWidth(int32_t c, CDataBrowser *b) override {
        const CCoord w = b->getWidth() - 18;
        return c == 0 ? std::floor(w * 0.34) : c == 1 ? std::floor(w * 0.40) : w - std::floor(w * 0.34) - std::floor(w * 0.40);
    }
    bool dbGetLineWidthAndColor(CCoord &w, CColor &c, CDataBrowser *) override { w = 1; c = CColor(36, 39, 43); return true; }
    void dbDrawHeader(CDrawContext *ctx, const CRect &r, int32_t c, int32_t, CDataBrowser *) override {
        static const char *t[3] = { "Folder", "File", "Instrument name" };
        ctx->setFillColor(CColor(30, 33, 37)); ctx->drawRect(r, kDrawFilled);
        ctx->setFont(kNormalFontSmall); ctx->setFontColor(CColor(150, 160, 170));
        CRect tr = r; tr.left += 8;
        ctx->drawString(t[c], tr, kLeftText);
    }
    void dbDrawCell(CDrawContext *ctx, const CRect &r, int32_t row, int32_t c, int32_t flags, CDataBrowser *) override {
        const auto &vis = ed->presets().visible();
        if (row < 0 || row >= (int32_t)vis.size()) return;
        const int item = vis[row];
        const PresetEntry &e = ed->presets().all()[item];
        const bool sel = (flags & kRowSelected) != 0;
        ctx->setFillColor(sel ? CColor(44, 86, 120) : (row & 1) ? CColor(22, 24, 27) : CColor(18, 20, 23));
        ctx->drawRect(r, kDrawFilled);
        std::string txt = c == 0 ? e.folder : c == 1 ? e.file : e.name;
        if (c == 2) {
            if (item == ed->loading_index()) txt = "... " + txt;          // being loaded
            else if (item == ed->loaded_index()) txt = "> " + txt;        // the last one loaded
        }
        ctx->setFont(kNormalFontSmall);
        ctx->setFontColor(sel ? CColor(240, 245, 250) : c == 2 ? CColor(210, 230, 200) : CColor(195, 200, 205));
        CRect tr = r; tr.left += 8; tr.right -= 4;
        ctx->drawString(txt.c_str(), tr, kLeftText, true);
    }
    void dbSelectionChanged(CDataBrowser *b) override { ed->preset_selected(b->getSelectedRow()); }
private:
    Editor *ed;
};

// a folder dropped on the list becomes the browser's folder (a file: its folder)
class FolderDrop : public NonAtomicReferenceCounted, public DropTargetAdapter {
public:
    explicit FolderDrop(Editor *e) : ed(e) {}
    DragOperation onDragEnter(DragEventData d) override { return path(d).empty() ? DragOperation::None : DragOperation::Copy; }
    DragOperation onDragMove(DragEventData d) override { return path(d).empty() ? DragOperation::None : DragOperation::Copy; }
    bool onDrop(DragEventData d) override { std::string p = path(d); if (!p.empty()) ed->use_folder(p); return !p.empty(); }
private:
    static std::string path(DragEventData d) {
        for (uint32_t i = 0; d.drag && i < d.drag->getCount(); i++) {
            const void *buf = nullptr; IDataPackage::Type t;
            d.drag->getData(i, buf, t);
            if (t == IDataPackage::kFilePath && buf) return (const char *)buf;
        }
        return "";
    }
    Editor *ed;
};

class PresetList : public CDataBrowser {
public:
    PresetList(const CRect &r, IDataBrowserDelegate *d, int32_t style, CCoord sb, Editor *e)
        : CDataBrowser(r, d, style, sb), drop(makeOwned<FolderDrop>(e)) {}
    SharedPointer<IDropTarget> getDropTarget() override { return drop; }
private:
    SharedPointer<FolderDrop> drop;
};

// ------------------------------------------------------------------ editor

static int rack_height() {
    static int h = 0;
    if (!h) { RackUI r((float)Editor::W); h = (int)(r.height() + RackUI::OY * Editor::W / 1400.0f + 2); }
    return h;
}

static int total_height() { return rack_height() + Editor::BROWSER_H; }

int Editor::editor_height() const { return browser_on ? total_height() : rack_height(); }

Editor::Editor(Plugin *p) : VSTGUIEditor(p), plug(p) {
    browser_on = PresetLibrary::load_settings(eps16_user_dir()).shown;
    ViewRect vr(0, 0, W, editor_height());
    setRect(vr);
    loader.press = [this](int code, bool down) { plug->engine().button(code, down); };
    loader.insert = [this](const std::string &f) { plug->engine().insert_files({ f }); };
    loader.report = [this](const std::string &m) { plug->engine().message(m); };
}

Editor::~Editor() = default;

bool PLUGIN_API Editor::open(void *parent, const PlatformType &type) {
    if (frame) return false;
    CRect size(0, 0, W, editor_height());
    frame = new CFrame(size, this);
    frame->setBackgroundColor(CColor(12, 13, 14));
    frame->open(parent, type);

    rack = new RackView(CRect(0, 0, W, rack_height()), plug, W * 2);    // 2x pixels: sharp on Retina
    // a click on the drive slot opens a file chooser (dropping files on the panel works too, where
    // the host passes drops on to plug-ins)
    rack->on_drive = [this]() {
        CNewFileSelector *sel = frame ? CNewFileSelector::create(frame, CNewFileSelector::kSelectFile) : nullptr;
        if (!sel) { plug->engine().message("Drop a disk image (.img, .ede, .eda, .hfe) or an instrument (.efe/.efa) on the panel to put it in the drive"); return; }
        sel->setTitle("Put a disk image or instrument files in the drive");
        sel->setAllowMultiFileSelection(true);
        sel->addFileExtension(CFileExtension("Disk images and instruments", "img"));
        sel->addFileExtension(CFileExtension("Giebler disk image (EPS / EPS-16 Plus / ASR)", "ede"));
        sel->addFileExtension(CFileExtension("Giebler disk image (ASR-10 HD)", "eda"));
        sel->addFileExtension(CFileExtension("HxC floppy image", "hfe"));
        sel->addFileExtension(CFileExtension("Ensoniq instrument file", "efe"));
        sel->addFileExtension(CFileExtension("Ensoniq instrument file (ASR)", "efa"));
        sel->addFileExtension(CNewFileSelector::getAllFilesExtension());
        std::vector<std::string> files;      // app-modal, like the browser's folder panel
        if (sel->runModal()) for (uint32_t i = 0; i < sel->getNumSelectedFiles(); i++) if (const char *f = sel->getSelectedFile(i)) files.push_back(f);
        sel->forget();
        put_in_drive(plug, files);
    };
    frame->addView(rack);

    // ---- preset browser under the panel
    const CCoord y0 = rack_height() + 8, H = total_height();
    auto button = [this](const CRect &r, int tag, const char *title) {
        auto *b = new CTextButton(r, this, tag, title);
        b->setFont(kNormalFontSmall);
        b->setTextColor(CColor(220, 225, 230)); b->setTextColorHighlighted(CColor(255, 255, 255));
        b->setGradient(CGradient::create(0, 1, CColor(58, 62, 68), CColor(40, 43, 48)));
        b->setGradientHighlighted(CGradient::create(0, 1, CColor(44, 86, 120), CColor(34, 66, 94)));
        b->setFrameColor(CColor(20, 22, 25)); b->setRoundRadius(3);
        frame->addView(b);
        browser_views.push_back(b);
        return b;
    };
    button(CRect(10, y0, 100, y0 + 24), kTagFolder, "Folder...");
    folder_label = new CTextLabel(CRect(108, y0, 470, y0 + 24), "Choose a folder with .efe instruments");
    folder_label->setFont(kNormalFontSmall); folder_label->setFontColor(CColor(160, 170, 180));
    folder_label->setBackColor(CColor(0, 0, 0, 0)); folder_label->setFrameColor(CColor(0, 0, 0, 0));
    folder_label->setHoriAlign(kLeftText); folder_label->setTextTruncateMode(CTextLabel::kTruncateHead);
    frame->addView(folder_label); browser_views.push_back(folder_label);
    search = new CTextEdit(CRect(478, y0, 728, y0 + 24), this, kTagSearch, "");
    search->setPlaceholderString("Search (folder, file or name)");
    search->setImmediateTextChange(true);
    search->setFont(kNormalFontSmall); search->setFontColor(CColor(230, 235, 240));
    search->setBackColor(CColor(24, 26, 29)); search->setFrameColor(CColor(60, 64, 70));
    search->setTextInset(CPoint(6, 0)); search->setHoriAlign(kLeftText);
    frame->addView(search); browser_views.push_back(search);
    slot_menu = new COptionMenu(CRect(736, y0, 846, y0 + 24), this, kTagSlot);
    for (int i = 1; i <= 8; i++) slot_menu->addEntry(("Load into inst " + std::to_string(i)).c_str());
    slot_menu->setCurrent(slot);
    slot_menu->setFont(kNormalFontSmall); slot_menu->setFontColor(CColor(220, 225, 230));
    slot_menu->setBackColor(CColor(40, 43, 48)); slot_menu->setFrameColor(CColor(60, 64, 70));
    frame->addView(slot_menu); browser_views.push_back(slot_menu);
    button(CRect(854, y0, 890, y0 + 24), kTagPrev, "<");
    button(CRect(894, y0, 930, y0 + 24), kTagNext, ">");
    button(CRect(938, y0, 1010, y0 + 24), kTagRescan, "Rescan");
    count_label = new CTextLabel(CRect(1014, y0, W - 10, y0 + 24), "");
    count_label->setFont(kNormalFontSmall); count_label->setFontColor(CColor(130, 140, 150));
    count_label->setBackColor(CColor(0, 0, 0, 0)); count_label->setFrameColor(CColor(0, 0, 0, 0));
    count_label->setHoriAlign(kRightText);
    frame->addView(count_label); browser_views.push_back(count_label);

    delegate = std::make_unique<PresetDelegate>(this);
    browser = new PresetList(CRect(10, y0 + 32, W - 10, H - 36), delegate.get(),
                             CDataBrowser::kDrawRowLines | CDataBrowser::kDrawHeader | CScrollView::kVerticalScrollbar |
                             CScrollView::kDontDrawFrame, 14, this);
    browser->setBackgroundColor(CColor(18, 20, 23));
    frame->addView(browser); browser_views.push_back(browser);
    if (lib.root().empty()) rescan(PresetLibrary::load_settings(eps16_user_dir()).root);
    else { refilter(); }

    // show / hide the browser: a small button on the left rack ear, always visible
    toggle = button(CRect(4, rack_height() - 30, 54, rack_height() - 10), kTagToggle, "Presets");
    browser_views.pop_back();

    // messages (disk inserted, auto-load, errors...) appear for a few seconds at the bottom
    status = new CTextLabel(CRect(10, H - 30, W - 10, H - 8), "");
    status->setFont(kNormalFontSmall);
    status->setFontColor(CColor(200, 225, 245));
    status->setBackColor(CColor(0, 0, 0, 190));
    status->setFrameColor(CColor(0, 0, 0, 0));
    status->setHoriAlign(kLeftText);
    status->setTextInset(CPoint(8, 0));
    status->setVisible(false);
    frame->addView(status);
    show_browser(browser_on, false);

    timer = makeOwned<CVSTGUITimer>([this](CVSTGUITimer *) { tick(); }, 33, true);
    tick();
    return true;
}

void PLUGIN_API Editor::close() {
    if (timer) { timer->stop(); timer = nullptr; }
    if (frame) { frame->forget(); frame = nullptr; }
    browser_views.clear(); toggle = nullptr;
    rack = nullptr; status = nullptr; browser = nullptr; folder_label = count_label = nullptr; search = nullptr; slot_menu = nullptr;
}

// ------------------------------------------------------------------ preset browser

void Editor::rescan(const std::string &root) {
    lib.scan(root);
    loading = loaded = pending = -1;
    if (folder_label) folder_label->setText(root.empty() ? "Choose a folder with .efe instruments" : root.c_str());
    refilter();
}

void Editor::refilter() {
    lib.apply_filter(search ? search->getText().getString() : std::string());
    if (browser) { selecting = true; browser->recalculateLayout(false); browser->setSelectedRow(CDataBrowser::kNoSelection); selecting = false; browser->invalid(); }
    if (count_label) {
        const size_t n = lib.visible().size(), all = lib.all().size();
        count_label->setText(n == all ? (std::to_string(all) + " instruments").c_str() : (std::to_string(n) + " of " + std::to_string(all)).c_str());
    }
}

void Editor::choose_folder() {
    // an app-modal panel: a sheet on the plug-in's window does not show in every host
    CNewFileSelector *sel = frame ? CNewFileSelector::create(frame, CNewFileSelector::kSelectDirectory) : nullptr;
    if (!sel) { plug->engine().message("Drag a folder with .efe instruments onto the list"); return; }
    sel->setTitle("Folder with Ensoniq instruments (.efe)");
    if (!lib.root().empty()) sel->setInitialDirectory(lib.root().c_str());
    std::string chosen;
    if (sel->runModal() && sel->getNumSelectedFiles() > 0) chosen = sel->getSelectedFile(0);
    sel->forget();
    if (!chosen.empty()) use_folder(chosen);
}

void Editor::use_folder(const std::string &path) {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::u8path(path);
    if (!std::filesystem::is_directory(p, ec)) p = p.parent_path();       // a file: its folder
    const std::string root = p.u8string();
    PresetLibrary::Settings st = PresetLibrary::load_settings(eps16_user_dir());
    st.root = root;
    PresetLibrary::save_settings(eps16_user_dir(), st);
    rescan(root);
    plug->engine().message(std::to_string(lib.all().size()) + " instruments found in " + root);
}

void Editor::show_browser(bool on, bool resize_host) {
    browser_on = on;
    for (CView *v : browser_views) v->setVisible(on);
    if (toggle) toggle->setTitle(on ? "Hide" : "Presets");
    const int h = editor_height();
    if (status) status->setViewSize(CRect(10, h - 30, W - 10, h - 8));
    if (resize_host) {
        PresetLibrary::Settings st = PresetLibrary::load_settings(eps16_user_dir());
        st.shown = on;
        PresetLibrary::save_settings(eps16_user_dir(), st);
        ViewRect r(0, 0, W, h);
        if (plugFrame && plugFrame->resizeView(this, &r) == kResultTrue) return;   // the host calls onSize()
        setRect(r);
        if (frame) frame->setSize(W, h);
    }
}

void Editor::preset_selected(int row) {
    if (selecting || row < 0 || row >= (int)lib.visible().size()) return;
    start_load(lib.visible()[row]);
}

void Editor::start_load(int item) {
    if (item < 0 || item >= (int)lib.all().size()) return;
    if (!plug->engine().booted()) { plug->engine().message("The sampler is not running: check the ROMs and the OS disk"); return; }
    if (loader.busy()) {                     // one load at a time: the last choice waits its turn
        pending = item;
        plug->engine().message("Next: " + lib.all()[item].name + " (after " + lib.all()[loading].name + ")");
        return;
    }
    const PresetEntry &e = lib.all()[item];
    loading = item;
    loader.start(e.path, e.name, slot, now_ms());
    plug->engine().message("Loading " + e.name + " into instrument " + std::to_string(slot + 1) + "...");
    if (browser) browser->invalid();
}

void Editor::step_preset(int dir) {
    const auto &vis = lib.visible();
    if (vis.empty() || !browser) return;
    int row = browser->getSelectedRow();
    row = row < 0 ? (dir > 0 ? 0 : (int)vis.size() - 1) : (row + dir + (int)vis.size()) % (int)vis.size();
    browser->setSelectedRow(row, true);     // loads it (dbSelectionChanged)
}

void Editor::tick() {
    if (!rack) return;
    if (++settings_ticks >= 60) { settings_ticks = 0; plug->engine().check_settings(); plug->engine().flash_tick(); }   // ~2 s
    EngineSnapshot s = plug->engine().snapshot();
    rack->update(s);

    // the auto-loader watches the panel and presses its buttons
    if (loader.busy()) {
        LoaderView v;
        v.disp.assign(s.panel.disp, Panel::COLS);
        v.ann = s.panel.annunciators();
        std::copy(s.panel.ind, s.panel.ind + 16, v.ind);
        v.disk = s.disk; v.drive_busy = s.drive_busy; v.booted = s.booted;
        loader.tick(v, now_ms());
        if (!loader.busy()) {
            if (!loader.failed()) loaded = loading;
            loading = -1;
            if (browser) browser->invalid();
            if (pending >= 0) { int p = pending; pending = -1; start_load(p); }
        }
    }
    const std::string &err = plug->engine().error();
    if (status && !err.empty()) {                   // the machine could not start: say why, for good
        if (!status->isVisible() || status->getText() != err.c_str()) { status->setText(err.c_str()); status->setVisible(true); }
    } else if (status && s.status_serial != last_status) {
        last_status = s.status_serial;
        if (!s.status.empty()) { status->setText(s.status.c_str()); status->setVisible(true); status_until = now_ms() + 5000; }
    } else if (status && status->isVisible() && now_ms() > status_until) status->setVisible(false);
}

void Editor::valueChanged(CControl *c) {
    switch (c->getTag()) {
    case kTagFolder: if (c->getValue() > 0.5f) choose_folder(); break;
    case kTagRescan: if (c->getValue() > 0.5f) rescan(lib.root()); break;
    case kTagToggle: if (c->getValue() > 0.5f) show_browser(!browser_on, true); break;
    case kTagPrev: if (c->getValue() > 0.5f) step_preset(-1); break;
    case kTagNext: if (c->getValue() > 0.5f) step_preset(+1); break;
    case kTagSearch: refilter(); break;
    case kTagSlot: if (slot_menu) slot = std::clamp((int)slot_menu->getCurrentIndex(), 0, 7); break;
    default: break;
    }
}

} // namespace Eps16Vst
