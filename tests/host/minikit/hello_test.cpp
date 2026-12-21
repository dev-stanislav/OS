// The example application, driven like a user would.
#include "../../../examples/hello/guestbook.h"
#include "kit.h"

static void settle()
{
    for (int i = 0; i < 30; i++) EventLoop::get().iterate(5), ui::advance(10);
}

TEST(hello)
{
    ui::begin();
    std::string file = testRoot() + "/Users/test/Documents/party.guests";
    unlink(file.c_str());
    auto* book = GuestBookWindow::open();
    Window* w = book->window;
    ui::advance(0);
    picture(w, "hello-empty");
    ui::type("Ada");
    ui::key("Enter");
    ui::type("Grace");
    ui::click(find<Button>(w->content(), "sign"));
    ui::type("  ");
    ui::key("Enter");                           // only spaces: ignored
    EQUAL(book->book.guests.size(), 2u);
    CHECK(book->book.modified);
    auto* list = find<ListView>(w->content(), "guests");
    ui::click(w, {40, list->frameInWindow().y + list->itemRect(1).center().y});
    ui::key("Delete");
    EQUAL(book->book.guests.size(), 1u);
    // Closing asks; "Save" leads through the save panel and then closes.
    w->close();
    ui::advance(0);
    CHECK(ui::keyWindow() != w);
    ui::key("Escape");
    ui::advance(300);
    EQUAL(allWindows().size(), 1u);
    w->close();
    ui::key("Enter");
    settle();
    ui::type("party");
    ui::key("Enter");
    ui::advance(300);
    EQUAL(allWindows().size(), 0u);
    std::string text;
    CHECK(base::readFile(file, &text));
    EQUAL(text, std::string("Ada\n"));
    book = GuestBookWindow::open(file);
    EQUAL(book->book.guests.size(), 1u);
    EQUAL(book->window->title(), std::string("party.guests"));
    book->window->close();                      // nothing changed: no question
    ui::advance(300);
    EQUAL(allWindows().size(), 0u);
}

TEST(hello_pictures)
{
    for (bool dark : {false, true})
        for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            ui::begin({.dark = dark, .scale = scale});
            auto* book = GuestBookWindow::open();
            for (const char* name : {"Ada Lovelace", "Grace Hopper", "Barbara Liskov", "Радія Перлман"}) {
                ui::type(name);
                ui::key("Enter");
            }
            ui::advance(300);
            picture(book->window, base::format("hello-%s-%d", dark ? "dark" : "light", static_cast<int>(scale * 100)));
        }
    ui::begin();
}
