#include "surface.h"
#include "commandbar.h"
#include <wincompat/storage.h>

namespace winexe
{
namespace
{
using wincompat::State;

class Session final : public View
{
public:
    Session(Window* w, string file) : host(w), path(std::move(file))
    {
        scroll = add<ScrollView>();
        scroll->horizontal = true;
        surface = scroll->setContent<Surface>(run, [this] { schedule(1); });
        bar = add<CommandBar>(run, [this] { schedule(1); });
        host->onActivate = [this] { run.activate(true); schedule(1); };
        host->onDeactivate = [this] { run.activate(false); schedule(1); };
        console = add<TextView>();
        console->readOnly = true;
        console->font = {14, Weight::Regular, true};
        console->padding = Insets(20, 18);
        input = add<TextField>("", tr("Type a line and press Enter"));
        input->maxLength = 4096;
        input->onSubmit = [this](const string&) { sendLine(); };
        send = add<Button>(tr("Send"), [this] { sendLine(); }, ButtonStyle::Primary);
        action = add<Button>("", [this] {
            if (finished()) restart();
            else { run.stop(); update(); }
        });
        more = add<Button>(Icon("symbols/info"), tr("Program information"), [this] { details(); });
        message = add<Label>("");
        message->wrap = message->selectable = true;
        message->setVisible(false);
        for (unsigned i = 0; i < 3; ++i) {
            auto* b = add<Button>("", [this, i] { answer(i); });
            b->setVisible(false);
            choices.push_back(b);
        }
        host->onClose = [this] {
            if (compact) { answer(0); return false; }
            if (run.window().exists && !closing) {
                closing = true;
                run.requestClose();
                schedule(1);
                return false;
            }
            return true;
        };
        host->addShortcut("Ctrl+R", [this] { if (!dialog) restart(); });
        host->addShortcut("Ctrl+D", [this] { if (run.state() == State::Input) { run.endInput(); schedule(1); } });
        host->addShortcut("Ctrl+O", [this] { if (!dialog) browse(host); });
        host->addShortcut("Ctrl+I", [this] { if (!dialog) details(); });
    }

    ~Session() override
    {
        *alive = false;
        if (timer) stopTimer(timer);
    }

    void restart()
    {
        if (timer) stopTimer(timer);
        timer = 0;
        run.stop();
        surface->reset();
        problem.clear();
        closing = opened = false;
        generation = 0;
        console->setText("");
        input->setText("");
        previousBytes = 0;
        string bytes;
        if (wincompat::readProgram(path, bytes, problem) && run.load(bytes, {base::pathName(path)}))
            storage.attach(run, bytes, problem, path);
        host->setTitle(base::pathName(path));
        host->resize({560, 308});
        update();
    }

    void arrange() override
    {
        auto r = bounds();
        if (compact) {
            message->setFrame({93, 14, r.w - 116, r.h - 78});
            for (unsigned i = 0; i < answers.size(); ++i)
                choices[i]->setFrame({r.w - 15 - 119.f * (answers.size() - i), r.h - 49, 111, 32});
            return;
        }
        bool enter = input->visible();
        float top = bar->visible() ? 32 : 0;
        if (top) bar->setFrame({0, 0, r.w, top});
        scroll->setFrame({0, top, r.w, r.h - 46 - top});
        console->setFrame({0, 0, r.w, r.h - (enter ? 100 : 46)});
        input->setFrame({14, r.h - 91, r.w - 146, 33});
        send->setFrame({r.w - 122, r.h - 91, 108, 33});
        action->setFrame({r.w - 158, r.h - 38, 144, 30});
        more->setFrame({r.w - 197, r.h - 39, 32, 32});
    }

    void paint(Painter& p) override
    {
        auto r = bounds();
        const auto& t = theme();
        p.fill(r, t.window);
        if (compact) {
            p.icon("apps/winexe", {17, 16, 61, 61});
            return;
        }
        p.hline(0, r.h - 46, r.w, t.separator);
        Color color = failed() ? t.danger : run.state() == State::Exited ? t.textSecondary : t.success;
        p.circle({19, r.h - 23}, 4, color);
        string label = failed() ? tr("Unavailable") : run.state() == State::Input ? tr("Waiting for input") :
                       run.state() == State::Exited ? string(tr("Exit code")) + " " + std::to_string(run.exitCode()) :
                       run.state() == State::Dialog ? tr("Dialog") : tr("Running");
        if (!failed()) label += run.program().x64 ? "   ·   x64" : "   ·   x86";
        p.text(label, {31, r.h - 39, r.w - 229, 32}, {12, Weight::Medium}, t.textSecondary);
    }

private:
    Window* host;
    string path, problem;
    wincompat::Runtime run;
    wincompat::Storage storage;
    ScrollView* scroll;
    Surface* surface;
    CommandBar* bar;
    TextView* console;
    TextField* input;
    Button *send, *action, *more;
    Label* message;
    vector<Button*> choices;
    vector<int> answers;
    bool compact = false;
    int timer = 0;
    bool opened = false, dialog = false, closing = false;
    size_t previousBytes = 0;
    uint32_t generation = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    bool failed() const { return !problem.empty() || run.state() == State::Error; }
    bool finished() const { return failed() || run.state() == State::Exited; }

    void schedule(int delay)
    {
        if (timer) stopTimer(timer);
        timer = 0;
        if (delay < 0 || dialog || finished()) return;
        timer = startTimer(std::max(1, delay), false, [this, guard = alive] {
            if (!*guard) return;
            timer = 0;
            update();
        });
    }

    void sendLine()
    {
        if (run.state() != State::Input) return;
        string s = input->text();
        input->setText("");
        run.submit(s);
        schedule(1);
    }

    void details()
    {
        const auto& info = run.program();
        string body = path + "\n\n";
        if (info.imageBytes) {
            body += info.x64 ? "PE32+  ·  x64" : "PE32  ·  x86";
            body += "  ·  " + string(info.graphical ? tr("Desktop") : tr("Console"));
            body += "\n" + std::to_string(info.imports) + " " + tr("imports");
            body += "  ·  " + std::to_string(run.instructions()) + " " + tr("steps");
            if (!info.libraries.empty()) body += "\n" + base::join(info.libraries, ", ").substr(0, 400);
        }
        if (failed()) body += "\n" + (problem.empty() ? run.error() : problem);
        showAlert(host, {tr("Program information"), body, {tr("OK")}});
    }

    void answer(unsigned i)
    {
        if (!compact || i >= answers.size()) return;
        run.answer(answers[i]);
        host->setDefaultButton(nullptr);
        host->setCancelButton(nullptr);
        for (auto* choice : choices) choice->setVisible(false);
        message->setVisible(false);
        dialog = compact = false;
        schedule(1);
    }

    void ask()
    {
        if (dialog) return;
        dialog = true;
        const auto& box = run.dialog();
        AlertOptions options;
        options.title = box.title.empty() ? base::pathName(path) : box.title.substr(0, 160);
        options.message = box.message.substr(0, 2400);
        unsigned icon = box.style & 0xf0;
        options.kind = icon == 16 ? AlertOptions::Error : icon == 32 ? AlertOptions::Question :
                       icon == 48 ? AlertOptions::Warning : AlertOptions::Info;
        vector<int> responses;
        auto add = [&](int id, const char* label) {
            responses.push_back(id);
            options.buttons.push_back(tr(label));
        };
        switch (box.style & 15) {
        case 1: add(2, "Cancel"); add(1, "OK"); break;
        case 2: add(3, "Abort"); add(5, "Ignore"); add(4, "Retry"); break;
        case 3: add(2, "Cancel"); add(7, "No"); add(6, "Yes"); break;
        case 4: add(7, "No"); add(6, "Yes"); break;
        case 5: add(2, "Cancel"); add(4, "Retry"); break;
        case 6: add(2, "Cancel"); add(11, "Continue"); add(10, "Try again"); break;
        default: add(1, "OK"); break;
        }
        options.cancel = 0;
        if (run.program().graphical && !run.window().exists) {
            compact = true;
            answers = std::move(responses);
            host->setTitle(options.title);
            float height = textSize(options.message, theme().body, 324).h;
            auto area = Application::get().workArea();
            host->resize({440, std::min(area.h - 24, std::max(204.f, height + 134))});
            for (View* view : vector<View*>{console, scroll, action, more, send, input}) view->setVisible(false);
            message->setText(options.message);
            message->setVisible(true);
            for (unsigned i = 0; i < answers.size(); ++i) {
                auto* b = choices[i];
                b->setTitle(options.buttons[i]);
                b->style = i + 1 == answers.size() ? ButtonStyle::Primary : ButtonStyle::Normal;
                b->setVisible(true);
            }
            host->setCancelButton(choices[0]);
            host->setDefaultButton(choices[answers.size() - 1]);
            host->setFocus(choices[answers.size() - 1]);
            relayout();
            invalidate();
            return;
        }
        showAlert(host, std::move(options), [this, guard = alive, responses](int choice, bool) {
            if (!*guard) return;
            dialog = false;
            closing = false;
            run.answer(responses[choice < 0 || size_t(choice) >= responses.size() ? 0 : size_t(choice)]);
            schedule(1);
        });
    }

    void update()
    {
        if (problem.empty()) {
            run.step(base::nowMs(), 100000);
            storage.commit(run, problem);
        }
        auto state = run.state();
        if (state == State::Exited && !failed() && !run.exitCode() && run.hasPrograms()) {
            if (!host->isVisible()) {
                timer = startTimer(1, false, [this, guard = alive] { if (*guard) { timer = 0; update(); } });
                return;
            }
            wincompat::Package package;
            string error;
            package.installer(path, run, error);
            review(std::move(package), std::move(error));
            host->destroy();
            return;
        }
        if (state == State::Messages && run.window().exists) closing = false;
        bool visible = !failed() && run.window().visible;
        if (state == State::Exited && !failed() && (closing || (opened && !run.exitCode()))) {
            host->destroy();
            return;
        }
        bool menu = visible && run.window().menu && state != State::Input;
        bool resized = bar->visible() != menu;
        bar->setVisible(menu);
        if (visible) {
            auto& w = run.window();
            if (generation != w.generation || resized) {
                auto a = Application::get().workArea();
                host->resize({std::min(a.w - 30, std::max(396.f, w.width + 12.f)),
                              std::min(a.h - 20, std::max(224.f, w.height + (menu ? 130.f : 98.f)))});
            }
            opened = true;
            if (host->title() != w.title && !w.title.empty()) host->setTitle(w.title);
            surface->sync();
        }
        bool enter = !failed() && state == State::Input;
        bool focusInput = enter && !input->visible();
        scroll->setVisible(visible && !enter);
        console->setVisible(!visible || enter);
        send->setVisible(enter);
        input->setVisible(enter);
        action->setVisible(true);
        more->setVisible(true);
        action->setTitle(finished() ? tr("Restart") : tr("Stop"));
        action->setEnabled(state != State::Dialog);
        if (failed()) {
            string message = tr("Unable to run this EXE");
            message += "\n\n" + (problem.empty() ? run.error() : problem) + "\n\n";
            message += tr("Try a native x86 or x64 Windows application.");
            if (!run.output().empty()) message += "\n\n" + run.output();
            console->setText(message);
            if (opened) host->resize({560, 308});
        } else if (previousBytes != run.output().size()) {
            previousBytes = run.output().size();
            console->setText(run.output());
            console->select(previousBytes, previousBytes);
        } else if (!previousBytes && !visible) {
            if (state == State::Dialog) console->setText(tr("Waiting for a dialog response…"));
            else if (state == State::Exited) console->setText(tr("Program finished."));
        }
        if (focusInput || (enter && !host->focusedView())) host->setFocus(input);
        if (visible && !enter && (generation != run.window().generation || !host->focusedView())) {
            generation = run.window().generation;
            host->setFocus(surface->initialFocus());
        }
        relayout();
        invalidate();
        if (state == State::Dialog && !failed()) {
            if (!run.window().exists) opened = run.program().graphical;
            if (host->isVisible() || (run.program().graphical && !run.window().exists)) ask();
            else schedule(1);
        } else schedule(run.nextDelay());
    }
};
}

void launch(const string& path)
{
    wincompat::Package package;
    string error;
    if (package.archive(path, error) || !error.empty()) {
        review(std::move(package), std::move(error));
        return;
    }
    auto* host = Window::create({.title = base::pathName(path), .size = {560, 308}, .minSize = {360, 208}});
    auto* view = host->setContent<Session>(host, path);
    view->restart();
    host->show();
    host->activate();
}
}
