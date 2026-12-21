// Persistent settings: ~/Library/Preferences/<domain>.conf, with defaults from
// /Library/Preferences/<domain>.conf.  The files are readable text, one
// "key = value" per line; '#' starts a comment.
//
// Several processes may use a domain at once: set() merges the changed key into
// the newest file under a lock and replaces the file atomically, and every
// other process is told through watchFd().  Escapes: docs/BASE.md.
//
// Domains consist of A-Z a-z 0-9 . _ -, keys also of / and +.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace base {

class Prefs {
public:
    explicit Prefs(std::string domain);                 // "appearance", "editor"
    Prefs(std::string domain, std::string home);        // another user's settings
    // The machine-wide settings alone: Prefs(domain, rootPath("/")).
    ~Prefs();
    Prefs(const Prefs&) = delete;
    Prefs& operator=(const Prefs&) = delete;

    bool has(const char* key) const;
    std::string get(const char* key, const char* def = "") const;
    int getInt(const char* key, int def) const;
    double getDouble(const char* key, double def) const;
    bool getBool(const char* key, bool def) const;
    std::vector<std::string> getList(const char* key) const;    // comma separated

    bool set(const char* key, const std::string& value);
    bool set(const char* key, const char* value) { return set(key, std::string(value)); }
    bool set(const char* key, int value);
    bool set(const char* key, double value);
    bool set(const char* key, bool value);
    bool setList(const char* key, const std::vector<std::string>& values);
    bool remove(const char* key);               // back to the machine-wide default
    // Several keys in one step: readers see all of the changes or none.
    bool apply(const std::map<std::string, std::string>& changed,
               const std::vector<std::string>& removed = {});
    // Reads, changes and writes a value while other processes wait, for lists
    // that several programs extend.  false = leave it.
    bool update(const char* key, const std::function<bool(std::string* value)>& change);

    // A descriptor that becomes readable when the files changed (poll it), and
    // the function to call then: returns true when values really changed.
    int watchFd();
    bool reload();
    const std::map<std::string, std::string>& values() const { return values_; }

    // The text form of lists, for update().
    static std::vector<std::string> parseList(const std::string& text);
    static std::string formatList(const std::vector<std::string>& values);

private:
    std::map<std::string, std::string> load() const;
    std::string domain_, userPath_, systemPath_;    // "" = invalid domain
    std::map<std::string, std::string> values_;
    int watch_ = -1;            // read end of a pipe written by the watcher thread
};

// --- System-wide keys ------------------------------------------------------------
// appearance:    mode = light | dark | auto        accent = <name in DESIGN.md>
//                effects = performance | balanced | high
//                reduce_transparency, reduce_motion, high_contrast = true | false
//                text_scale = 1.0 (0.85 .. 1.5)
// desktop:       wallpaper = /path, wallpaper_dark = /path (empty: same)
//                wallpaper_mode = fill | fit | center | tile
//                show_icons = true, icon_size = 64
//                dock_items = files,editor,... (pinned, in order)
//                dock_size = 52, dock_magnify = true, dock_autohide = false
//                dock_position = bottom | left | right, dock_recent = true
//                workspaces = 3, snap = true, minimize_animation = true
//                show_hidden_files = false
// input:         layouts = us,ua      switch = alt_shift | ctrl_shift | super_space
//                repeat_delay = 400, repeat_rate = 30, pointer_speed = 1.0
//                scroll_speed = 3, natural_scroll = false, double_click_ms = 400
//                left_handed = false, cursor_theme = Luma
// display:       width, height (0 = default), scale = 1.0, blank_minutes = 10
// sound:         volume = 70, muted = false, effects = true
// locale:        language = en | uk, clock_24h = true, clock_seconds = false
//                clock_date = true, first_weekday = 1 (Monday)
// notifications: do_not_disturb = false, sounds = true, muted = app,app
// documents:     default application by type, written by setDefaultApp()
// recent:        files, written by addRecent()
// security:      lock_minutes = 0 (never), lock_on_blank = true, autologin = <user>
//                (autologin only from /Library/Preferences)

}  // namespace base
