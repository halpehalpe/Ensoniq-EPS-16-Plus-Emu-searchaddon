#include "preset_library.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {
std::string lower(std::string s) { for (auto &c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
constexpr const char *CFG = "preset_browser.cfg";
}

bool PresetLibrary::read_name(const std::string &path, std::string &name) {
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) return false;
    unsigned char h[513] = {};
    f.read((char *)h, sizeof h);
    if (f.gcount() < (std::streamsize)sizeof h) return false;
    // Giebler header: "\r\nEps File: ..." with 0x1a at 0x31 and the file type at 0x32
    if (h[0] != 0x0d || h[1] != 0x0a || h[0x31] != 0x1a || h[0x32] == 0) return false;
    std::string n((const char *)h + 0x12, 12);
    for (auto &c : n) if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) c = ' ';
    name = trim(n);
    return true;
}

void PresetLibrary::scan(const std::string &root) {
    root_ = root;
    items.clear();
    std::error_code ec;
    const fs::path base = fs::u8path(root);
    if (root.empty() || !fs::is_directory(base, ec)) { apply_filter(""); return; }
    for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec)) continue;
        const fs::path p = it->path();
        const std::string ext = lower(p.extension().u8string());
        if (ext != ".efe" && ext != ".efa") continue;
        PresetEntry e;
        e.path = p.u8string();
        if (!read_name(e.path, e.name)) continue;
        e.file = p.stem().u8string();
        fs::path rel = p.parent_path().lexically_relative(base);
        e.folder = rel == "." ? "" : rel.generic_u8string();
        items.push_back(std::move(e));
    }
    std::sort(items.begin(), items.end(), [](const PresetEntry &a, const PresetEntry &b) {
        const std::string fa = lower(a.folder), fb = lower(b.folder);
        if (fa != fb) return fa < fb;
        return lower(a.file) < lower(b.file);
    });
    apply_filter("");
}

void PresetLibrary::apply_filter(const std::string &filter) {
    shown.clear();
    std::vector<std::string> words;
    std::istringstream in(lower(filter));
    for (std::string w; in >> w;) words.push_back(w);
    for (int i = 0; i < (int)items.size(); i++) {
        const std::string hay = lower(items[i].folder + " " + items[i].file + " " + items[i].name);
        bool ok = true;
        for (auto &w : words) if (hay.find(w) == std::string::npos) { ok = false; break; }
        if (ok) shown.push_back(i);
    }
}

PresetLibrary::Settings PresetLibrary::load_settings(const std::string &user_dir) {
    Settings st;
    std::ifstream f(fs::u8path(user_dir) / CFG);
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("folder=", 0) == 0) st.root = trim(line.substr(7));
        else if (line.rfind("shown=", 0) == 0) st.shown = trim(line.substr(6)) != "0";
    }
    return st;
}

void PresetLibrary::save_settings(const std::string &user_dir, const Settings &st) {
    std::ofstream f(fs::u8path(user_dir) / CFG, std::ios::trunc);
    if (f) f << "folder=" << st.root << "\nshown=" << (st.shown ? 1 : 0) << "\n";
}
