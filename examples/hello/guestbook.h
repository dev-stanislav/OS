// The window of the example application: a guest book.
#pragma once

#include <minikit/minikit.h>

// The document: one name per line.
struct GuestBook {
    std::vector<std::string> guests;
    std::string path;                   // "" = never saved
    bool modified = false;

    bool load(const std::string& from, std::string* error);
    bool save(const std::string& to, std::string* error);
};

class GuestBookWindow {
public:
    // The object belongs to its window and is deleted with it.
    static GuestBookWindow* open(const std::string& path = "");
    static GuestBookWindow* active();   // null = none

    mk::Window* window;
    GuestBook book;

    void addGuest();
    void removeSelected();
    void openFile();
    void save(std::function<void()> then = {});
    void saveAs(std::function<void()> then = {});

private:
    GuestBookWindow();
    std::unique_ptr<mk::View> content();
    void changed();
    bool mayClose();
    void write(const std::string& path, const std::function<void()>& then);

    mk::TextField* name_ = nullptr;
    mk::ListView* list_ = nullptr;
    mk::Label *status_ = nullptr, *empty_ = nullptr;
};
