#include "guestbook.h"

#include <errno.h>
#include <cstring>

using namespace mk;

// --- The document -----------------------------------------------------------------
bool GuestBook::load(const std::string& from, std::string* error)
{
    std::string text;
    if (!base::readFile(from, &text, 1 << 20)) {
        *error = strerror(errno);
        return false;
    }
    if (!base::utf8Valid(text)) {
        *error = tr("This is not a text file.");
        return false;
    }
    guests.clear();
    for (const std::string& line : base::split(text, '\n', false))
        if (std::string name = base::trim(line); !name.empty()) guests.push_back(name);
    path = from;
    modified = false;
    return true;
}
bool GuestBook::save(const std::string& to, std::string* error)
{
    if (!base::writeFile(to, base::join(guests, "\n") + "\n")) {
        *error = strerror(errno);
        return false;
    }
    path = to;
    modified = false;
    return true;
}

// --- The window ----------------------------------------------------------------------
GuestBookWindow* GuestBookWindow::open(const std::string& path)
{
    auto* self = new GuestBookWindow;
    self->window->show();
    if (!path.empty()) {
        std::string error;
        if (!self->book.load(path, &error)) showError(self->window, tr("The guest book cannot be opened"), error);
    }
    self->changed();
    self->name_->focus();
    return self;
}

// Menu items act on the active window.
static std::vector<GuestBookWindow*>& allBooks()
{
    static auto* list = new std::vector<GuestBookWindow*>;
    return *list;
}
GuestBookWindow* GuestBookWindow::active()
{
    for (GuestBookWindow* b : allBooks())
        if (b->window == Application::get().activeWindow()) return b;
    return nullptr;
}

GuestBookWindow::GuestBookWindow()
{
    window = Window::create({.size = {420, 440}, .minSize = {320, 280}, .autosave = "guests"});
    window->setContentView(content());
    window->onClose = [this] { return mayClose(); };
    window->onClosed = [this] {
        std::erase(allBooks(), this);
        delete this;
    };
    allBooks().push_back(this);
}

std::unique_ptr<View> GuestBookWindow::content()
{
    auto all = std::make_unique<VStack>(0);

    auto* row = all->add<HStack>(8, Insets(16, 12, 16, 12));
    name_ = row->add<TextField>("", tr("Your name"));
    name_->layout.grow = 1;
    name_->maxLength = 80;
    name_->name = "name";
    name_->onSubmit = [this](const std::string&) { addGuest(); };
    auto* sign = row->add<Button>(tr("Sign"), [this] { addGuest(); }, ButtonStyle::Primary);
    sign->name = "sign";

    all->add<Separator>();
    auto* middle = all->add<ZStack>();
    middle->layout.grow = 1;
    list_ = middle->add<ListView>();
    list_->name = "guests";
    list_->itemMenu = [this](int row) {
        MenuItem remove(tr("Remove"), [this] { removeSelected(); }, "Delete", "symbols/trash");
        remove.enabled = row >= 0;
        return Menu({remove});
    };
    list_->onKey = [this](const KeyEvent& e) {
        if (e.code != KEY_DELETE) return false;
        removeSelected();
        return true;
    };
    empty_ = middle->add<Label>(tr("Nobody has signed yet"));
    empty_->secondary = true;
    empty_->layout.align = Align::Center;
    empty_->layout.alignSet = true;

    all->add<Separator>();
    status_ = all->add<Label>("", theme().caption);
    status_->layout.margin = Insets(16, 6, 16, 6);
    status_->secondary = true;
    status_->name = "status";
    return all;
}

void GuestBookWindow::changed()
{
    std::vector<ListItem> items;
    for (const std::string& guest : book.guests) items.push_back({.title = guest, .icon = "symbols/user"});
    list_->setItems(std::move(items));
    empty_->setVisible(book.guests.empty());
    status_->setText(base::trn(tr("%d guest|%d guests"), static_cast<int64_t>(book.guests.size())));
    window->setTitle(book.path.empty() ? tr("Guest book") : base::pathName(book.path));
    window->setModified(book.modified);
}

void GuestBookWindow::addGuest()
{
    std::string name = base::trim(name_->text());
    if (name.empty()) return;
    book.guests.push_back(name);
    book.modified = true;
    name_->setText("");
    changed();
    list_->scrollToItem(static_cast<int>(book.guests.size()) - 1);
}
void GuestBookWindow::removeSelected()
{
    int row = list_->current();
    if (row < 0 || row >= static_cast<int>(book.guests.size())) return;
    book.guests.erase(book.guests.begin() + row);
    book.modified = true;
    changed();
}

// --- Files --------------------------------------------------------------------------------
void GuestBookWindow::openFile()
{
    showFileDialog(window, {.extensions = {"guests", "txt"}}, [this](const std::vector<std::string>& paths) {
        if (paths.empty()) return;
        // An untouched window is used again.
        if (!book.path.empty() || book.modified) {
            open(paths[0]);
            return;
        }
        std::string error;
        if (!book.load(paths[0], &error)) showError(window, tr("The guest book cannot be opened"), error);
        changed();
    });
}
void GuestBookWindow::write(const std::string& path, const std::function<void()>& then)
{
    std::string error;
    if (!book.save(path, &error)) return showError(window, tr("The guest book was not saved"), error);
    changed();
    if (then) then();
}
void GuestBookWindow::save(std::function<void()> then)
{
    if (book.path.empty()) saveAs(std::move(then));
    else write(book.path, then);
}
void GuestBookWindow::saveAs(std::function<void()> then)
{
    showFileDialog(window, {.name = tr("Guests") + std::string(".guests"), .extensions = {"guests"}, .save = true},
                   [this, then = std::move(then)](const std::vector<std::string>& paths) {
                       if (!paths.empty()) write(paths[0], then);
                   });
}
bool GuestBookWindow::mayClose()
{
    if (!book.modified) return true;
    AlertOptions o;
    o.title = tr("Save the changes?");
    o.message = tr("Without saving, the new names are lost.");
    o.kind = AlertOptions::Question;
    o.buttons = {tr("Do not save"), tr("Cancel"), tr("Save")};
    o.cancel = 1;
    showAlert(window, o, [this](int button, bool) {
        if (button == 0) window->destroy();
        if (button == 2) save([this] { window->destroy(); });
    });
    return false;                       // the answer comes later
}
