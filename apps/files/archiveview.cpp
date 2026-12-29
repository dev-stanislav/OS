#include "archiveview.h"
#include <archive/archive.h>
#include <minikit/minikit.h>

namespace files
{
using namespace mk;
using std::string;
namespace
{
struct Index {
    string error;
    std::unique_ptr<archive::Reader> reader;
};
class ArchiveView final : public View
{
    Window* host;
    string path, status;
    FileActions& actions;
    TableView* table;
    Button *all, *some, *close;
    std::shared_ptr<int> life = std::make_shared<int>(1);
    std::shared_ptr<Index> index;
    std::vector<int> rows;
    const archive::Entry& item(int i) const { return index->reader->entries()[rows[i]]; }
    void sort(int col, bool ascending)
    {
        table->clearSelection();
        std::sort(rows.begin(), rows.end(), [&](int a, int b) {
            auto& entries = index->reader->entries();
            auto& left = entries[ascending ? a : b];
            auto& right = entries[ascending ? b : a];
            if (col == 1 && left.size != right.size) return left.size < right.size;
            if (col == 2 && left.packed != right.packed) return left.packed < right.packed;
            return left.name < right.name;
        });
        table->reload();
    }
    void extract(bool selected)
    {
        if (actions.busy() || rows.empty()) return;
        FileActions::Paths names;
        if (selected) {
            for (int i : table->selected()) names.push_back(item(i).name);
            if (names.empty()) return;
        }
        actions.unpack(path, base::pathParent(path), std::move(names));
        host->close();
    }

public:
    ArchiveView(Window* w, string source, FileActions& a)
        : host(w), path(std::move(source)), status("Відкриття архіву…"), actions(a)
    {
        table = add<TableView>();
        table->selectionMode = Selection::Multiple;
        table->setColumns({{"Назва", 312, 170, TextAlign::Left, true, true},
                           {"Розмір", 108, 72, TextAlign::Right},
                           {"Стиснуто", 108, 72, TextAlign::Right}});
        table->count = [this] { return int(rows.size()); };
        table->text = [this](int i, int col) {
            auto& e = item(i);
            if (!col) return e.name;
            if (e.type == archive::Entry::Directory) return string("—");
            return base::humanSize(col == 1 ? e.size : e.packed);
        };
        table->icon = [this](int i, int col) {
            if (col != 0) return Icon();
            auto& e = item(i);
            if (e.encrypted) return Icon("symbols/lock");
            return Icon::forFile(e.name, e.type == archive::Entry::Directory);
        };
        table->searchText = [this](int i) { return item(i).name; };
        table->onSort = [this](int col, bool asc) { sort(col, asc); };
        table->onSelect = [this] { some->setEnabled(!table->selected().empty()); };
        table->onActivate = [this](int) { extract(true); };
        close = add<Button>("Закрити", [w] { w->close(); });
        some = add<Button>("Лише вибране", [this] { extract(true); });
        all = add<Button>("Розпакувати все", [this] { extract(false); }, ButtonStyle::Primary);
        some->setEnabled(false);
        all->setEnabled(false);
        host->setCancelButton(close);
        host->setDefaultButton(all);
        std::weak_ptr<int> guard = life;
        auto result = std::make_shared<Index>();
        runAsync([result, source = path] {
            result->reader = archive::Reader::open(source, &result->error);
        }, [this, result, guard] {
            if (guard.expired()) return;
            index = result;
            auto& reader = index->reader;
            if (!reader) {
                status = "Не вдалося відкрити архів";
                showError(host, status, index->error);
            } else {
                for (int i = 0; i < int(reader->entries().size()); i++) rows.push_back(i);
                status = string(archive::formatName(reader->format())) + "    ·    Об’єктів " + std::to_string(rows.size());
                status += "    ·    " + base::humanSize(reader->totalSize());
                table->reload();
                all->setEnabled(!rows.empty());
                base::addRecent(path);
            }
            invalidate();
        });
    }
    void arrange() override
    {
        float w = bounds().w, h = bounds().h;
        table->setFrame({14, 68, w - 28, h - 132});
        close->setFrame({16, h - 48, 100, 32});
        some->setFrame({w - 338, h - 48, 148, 32});
        all->setFrame({w - 180, h - 48, 164, 32});
    }
    void paint(Painter& p) override
    {
        p.icon("files/archive", {16, 9, 46, 46});
        p.text(base::pathName(path), {72, 7, bounds().w - 90, 26}, theme().headline, theme().text);
        p.text(status, {72, 33, bounds().w - 90, 24}, theme().body, theme().textSecondary);
    }
};
}
void inspectArchive(Window* parent, const string& file, FileActions& actions)
{
    auto* w = Window::create({.title = "Вміст архіву", .size = {610, 436}, .style = WindowStyle::Dialog,
                              .resizable = false});
    w->setContent<ArchiveView>(w, file, actions);
    parent->presentSheet(w);
}
}
