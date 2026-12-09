// Plug-in editor: the rack front panel (drawn off screen with SDL's software renderer and shown
// as a bitmap in a VSTGUI frame) and, under it, a preset browser: the instrument files (.efe) of a
// folder, loaded into an instrument location with one click (auto_loader.h drives the panel).
// Disks also go in by drag and drop, reset and eject are the panel's own buttons, and the
// settings are the stand-alone program's.
#pragma once
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"
#include "eps16_plugin.h"
#include "rack_offscreen.h"
#include "auto_loader.h"
#include "preset_library.h"
#include <memory>
#include <vector>

namespace Eps16Vst {

class RackView;
class PresetDelegate;

class Editor : public VSTGUIEditor, public VSTGUI::IControlListener {
public:
    explicit Editor(Plugin *p);
    ~Editor() override;
    bool PLUGIN_API open(void *parent, const VSTGUI::PlatformType &type) SMTG_OVERRIDE;
    void PLUGIN_API close() SMTG_OVERRIDE;
    void valueChanged(VSTGUI::CControl *control) override;
    Plugin *plugin() { return plug; }

    static constexpr int W = 1120;          // logical size of the panel (points)
    static constexpr int BROWSER_H = 250;   // the preset browser under the panel

    // preset browser (PresetDelegate calls these)
    PresetLibrary &presets() { return lib; }
    int loading_index() const { return loader.busy() ? loading : -1; }
    int loaded_index() const { return loaded; }
    void preset_selected(int visible_row);
    void use_folder(const std::string &path);      // a folder chosen or dropped on the browser

    // the browser's buttons are not plug-in parameters: keep them away from the host
    void beginEdit(VSTGUI_INT32 index) SMTG_OVERRIDE { if (index < kTagFolder) VSTGUIEditor::beginEdit(index); }
    void endEdit(VSTGUI_INT32 index) SMTG_OVERRIDE { if (index < kTagFolder) VSTGUIEditor::endEdit(index); }

private:
    void tick();
    void choose_folder();
    void rescan(const std::string &root);
    void refilter();
    void step_preset(int dir);
    void start_load(int item);
    void show_browser(bool on, bool resize_host);
    int editor_height() const;
    enum Tag { kTagFolder = 100, kTagSearch, kTagSlot, kTagPrev, kTagNext, kTagRescan, kTagToggle };
    Plugin *plug;
    RackView *rack = nullptr;
    VSTGUI::CTextLabel *status = nullptr;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    uint32_t last_status = ~0u, status_until = 0;
    int settings_ticks = 0;

    PresetLibrary lib;
    AutoLoader loader;
    std::unique_ptr<PresetDelegate> delegate;
    VSTGUI::CDataBrowser *browser = nullptr;
    VSTGUI::CTextLabel *folder_label = nullptr, *count_label = nullptr;
    VSTGUI::CTextEdit *search = nullptr;
    VSTGUI::COptionMenu *slot_menu = nullptr;
    int slot = 0;                           // instrument location 0-7 the presets go to
    int loading = -1, loaded = -1;          // index into presets().all()
    int pending = -1;                       // chosen while another one was loading
    bool selecting = false;                 // the selection is being set by code
    bool browser_on = true;                 // the browser is shown under the panel
    std::vector<VSTGUI::CView *> browser_views;   // hidden together
    VSTGUI::CTextButton *toggle = nullptr;
    std::string own_status; uint32_t own_until = 0;   // auto-load messages
};

} // namespace Eps16Vst
