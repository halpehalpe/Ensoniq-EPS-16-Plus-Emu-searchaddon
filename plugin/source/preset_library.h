// The preset browser's list: every Ensoniq instrument file (.efe / .efa) under a folder the user
// chooses (subfolders included), with the instrument name stored in each file.
#pragma once
#include <string>
#include <vector>

struct PresetEntry {
    std::string path;          // full path
    std::string folder;        // subfolder relative to the root ("" = the root itself)
    std::string file;          // file name without the extension
    std::string name;          // instrument name inside the file (12 characters, trimmed)
};

class PresetLibrary {
public:
    void scan(const std::string &root);                // reads the folder again
    const std::string &root() const { return root_; }
    const std::vector<PresetEntry> &all() const { return items; }

    // the entries whose folder, file or instrument name contains every word of `filter`
    void apply_filter(const std::string &filter);
    const std::vector<int> &visible() const { return shown; }   // indexes into all()

    // the browser's folder is remembered between sessions (a small file in the user folder)
    struct Settings { std::string root; bool shown = true; };
    static Settings load_settings(const std::string &user_dir);
    static void save_settings(const std::string &user_dir, const Settings &s);

    static bool read_name(const std::string &path, std::string &name);   // false = not an Ensoniq file

private:
    std::string root_;
    std::vector<PresetEntry> items;
    std::vector<int> shown;
};
