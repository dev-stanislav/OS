#include "app.h"

namespace winexe
{
namespace
{
class Installer final : public View
{
public:
    Installer(Window* host, wincompat::Package contents, string error)
        : host(host), package(std::move(contents)), problem(std::move(error))
    {
        secondary = add<Button>(tr("Cancel"), [this] {
            if (!directory.empty()) showInstalled();
            this->host->destroy();
        });
        primary = add<Button>(tr("Install"), [this] { proceed(); }, ButtonStyle::Primary);
        std::map<string, unsigned> names;
        for (auto& path : package.programs()) ++names[base::lower(base::pathName(path))];
        vector<string> choices;
        for (auto& path : package.programs()) {
            auto name = base::pathName(path);
            if (names[base::lower(name)] > 1) name += "  ·  " + base::pathParent(path);
            choices.push_back(name);
        }
        options = add<ComboBox>(std::move(choices));
        explanation = add<Label>();
        explanation->wrap = true;
        explanation->maxLines = 3;
        host->setDefaultButton(primary);
        host->setCancelButton(secondary);
        refresh();
    }

    void refresh()
    {
        auto done = !directory.empty();
        options->setVisible(done && package.programs().size() > 1);
        secondary->setTitle(done ? tr("Library") : tr("Cancel"));
        secondary->setVisible(problem.empty());
        primary->setTitle(!problem.empty() ? tr("Close") : done ? tr("Open") : tr("Install"));
        explanation->setText(!problem.empty() ? problem : done ?
            tr("Find these programs in Windows Programs under Installed.") :
            tr("Files will be copied into your MiniOS account. Existing programs will be kept."));
        host->setCancelButton(problem.empty() ? secondary : primary);
        relayout();
        invalidate();
    }

    void proceed()
    {
        if (!problem.empty()) { host->destroy(); return; }
        if (!directory.empty()) {
            unsigned i = unsigned(options->selected());
            if (i >= package.programs().size()) i = 0;
            launch(base::pathJoin(directory, package.programs()[i]));
            host->destroy();
            return;
        }
        package.install(directory, problem);
        refresh();
    }

    void arrange() override
    {
        Rect r = bounds();
        primary->setFrame({r.w - 148, r.h - 54, 126, 34});
        secondary->setFrame({r.w - 286, r.h - 54, 126, 34});
        explanation->setFrame({24, 100, r.w - 48, 64});
        options->setFrame({24, 178, r.w - 48, 36});
    }

    void paint(Painter& p) override
    {
        auto r = bounds();
        auto& t = theme();
        p.fill(r, t.window);
        bool done = !directory.empty();
        Color accent = !problem.empty() ? t.danger : done ? 0xff119175 : 0xff4168df;
        p.fill({23, 20, 60, 60}, 17, accent);
        p.icon(!problem.empty() ? "symbols/info" : done ? "symbols/list-check" : "symbols/package",
               {36, 33, 34, 34}, 0xffffffff);
        auto heading = !problem.empty() ? tr("Could not install") : done ? tr("Installed") : tr("Install package");
        p.text(heading, {100, 18, r.w - 120, 30}, {21, Weight::Bold}, t.text);
        if (problem.empty()) {
            string details = package.name() + "   ·   " + std::to_string((package.size() + 1023) / 1024) +
                             " KiB   ·   " + std::to_string(package.count()) + " " + tr("items");
            p.text(details, {100, 52, r.w - 122, 20}, {13}, t.textSecondary);
            if (!options->visible()) {
                p.fill({23, 169, r.w - 46, 54}, 12, t.card);
                p.icon("apps/winexe", {33, 178, 36, 36});
                string label;
                if (package.programs().size() > 3)
                    label = std::to_string(package.programs().size()) + " EXE";
                for (auto& path : package.programs()) {
                    if (label.size() >= 100) break;
                    if (!label.empty()) label += "   ·   ";
                    label += base::pathName(path);
                }
                p.text(label, {80, 176, r.w - 116, 40}, {14, Weight::SemiBold}, t.text);
            }
        }
        p.hline(0, r.h - 72, r.w, t.separator);
    }

private:
    Window* host;
    wincompat::Package package;
    string problem, directory;
    Button *primary, *secondary;
    ComboBox* options;
    Label* explanation;
};
}

void review(wincompat::Package package, string error)
{
    auto* host = Window::create({.title = tr("Windows setup"), .size = {532, 352}, .minSize = {430, 352}});
    host->setContent<Installer>(host, std::move(package), std::move(error));
    host->show();
    host->activate();
}
}
