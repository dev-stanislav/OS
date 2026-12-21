// Alerts, questions, the password dialog, "About".
#include "dialogs.h"

namespace mk {

Icon applicationIcon()
{
    Application::Private* a = appPrivate();
    return a && !a->info.icon.empty() ? Icon(a->info.icon) : Icon("apps/generic-app");
}

void DialogIcon::paint(Painter& p)
{
    p.icon(applicationIcon(), bounds());
    if (!mark_) return;
    const float size = 22;
    Rect r = {bounds().w - size + 3, bounds().h - size + 3, size, size};
    p.circle(r.center(), size / 2, theme().window);
    p.icon(mark_, r.inset(2), color_);
}

DialogParts makeDialog(const std::string& title, const std::string& message, Icon mark, Color color)
{
    WindowOptions o;
    o.title = title;
    o.size = {};
    o.minSize = {300, 80};
    o.style = WindowStyle::Borderless;
    o.resizable = false;
    Window* w = Window::create(std::move(o));
    w->d->kind = LUMA_KIND_DIALOG;
    auto* all = w->setContent<VStack>(16.0f, Insets(18));
    all->layout.maxWidth = 420;
    auto* row = all->add<HStack>(14.0f);
    row->align = Align::Start;
    row->add<DialogIcon>(std::move(mark), color)->layout.margin.bottom = 3;
    auto* column = row->add<VStack>(3.0f);
    column->layout.grow = 1;
    if (!title.empty()) {
        auto* label = column->add<Label>(title, theme().bodyStrong);
        label->wrap = true;
        label->name = "title";
    }
    if (!message.empty()) {
        auto* label = column->add<Label>(message);
        label->secondary = true;
        label->wrap = true;
        label->selectable = true;
        label->name = "message";
    }
    auto* buttons = all->add<HStack>(8.0f);
    buttons->justify = Align::End;
    return {w, column, buttons};
}

void openDialog(Window* parent, Window* dialog)
{
    if (parent && !parent->d->closing && parent->d->shown) parent->presentSheet(dialog);
    else dialog->show();
}

// --- Alerts ------------------------------------------------------------------------------
void showAlert(Window* parent, AlertOptions options, std::function<void(int button, bool checked)> done)
{
    const Theme& t = theme();
    Icon mark;
    Color color = 0;
    if (options.kind == AlertOptions::Warning) mark = "symbols/warning", color = t.warning;
    else if (options.kind == AlertOptions::Error) mark = "symbols/error", color = t.danger;
    else if (options.kind == AlertOptions::Question) mark = "symbols/help", color = t.accentText;
    DialogParts parts = makeDialog(options.title, options.message, mark, color);
    Window* w = parts.window;
    if (options.buttons.empty()) options.buttons.push_back(tr("OK"));
    int count = static_cast<int>(options.buttons.size());
    int cancel = options.cancel >= 0 && options.cancel < count ? options.cancel : count == 1 ? 0 : -1;

    Checkbox* checkbox = nullptr;
    if (!options.checkbox.empty()) {
        checkbox = parts.column->add<Checkbox>(options.checkbox);
        checkbox->layout.margin.top = 10;
        checkbox->name = "checkbox";
    }
    // The answer is delivered once, when the dialog is gone.
    struct Result { int button; bool checked = false; };
    auto result = std::make_shared<Result>(Result{cancel});
    for (int i = 0; i < count; i++) {
        bool last = i == count - 1;
        auto* b = parts.buttons->add<Button>(options.buttons[static_cast<size_t>(i)], [=] {
            result->button = i;
            result->checked = checkbox && checkbox->checked();
            w->destroy();
        }, !last ? ButtonStyle::Normal : options.destructive ? ButtonStyle::Danger : ButtonStyle::Primary);
        b->layout.minWidth = 64;
        b->name = "button" + std::to_string(i);
        // Enter never destroys anything: it presses "Cancel" then.
        if (last && !options.destructive) w->setDefaultButton(b), w->setFocus(b);
        if (i == cancel) {
            w->setCancelButton(b);
            if (options.destructive && !last) w->setDefaultButton(b), w->setFocus(b);
        }
    }
    w->onClosed = [done = std::move(done), result] {
        if (done && result->button >= 0) done(result->button, result->checked);
    };
    openDialog(parent, w);
}

void showError(Window* parent, std::string title, std::string message)
{
    AlertOptions o;
    o.title = std::move(title);
    o.message = std::move(message);
    o.kind = AlertOptions::Error;
    showAlert(parent, std::move(o));
}

void askText(Window* parent, std::string title, std::string message, std::string initial,
             std::function<void(bool ok, const std::string& text)> done, bool secure)
{
    DialogParts parts = makeDialog(title, message, {}, 0);
    Window* w = parts.window;
    parts.column->layout.minWidth = 290;
    auto* field = parts.column->add<TextField>(std::move(initial));
    field->secure = secure;
    field->layout.margin.top = 10;
    field->name = "field";
    auto result = std::make_shared<std::pair<bool, std::string>>(false, "");
    auto accept = [=] {
        *result = {true, field->text()};
        w->destroy();
    };
    auto* cancel = parts.buttons->add<Button>(tr("Cancel"), [w] { w->destroy(); });
    auto* ok = parts.buttons->add<Button>(tr("OK"), accept, ButtonStyle::Primary);
    ok->layout.minWidth = 64;
    ok->name = "ok";
    cancel->name = "cancel";
    field->onSubmit = [accept](const std::string&) { accept(); };
    w->setDefaultButton(ok);
    w->setCancelButton(cancel);
    w->setFocus(field);
    field->selectAll();
    w->onClosed = [done = std::move(done), result] {
        if (done) done(result->first, result->second);
    };
    openDialog(parent, w);
}

// --- Administrator password --------------------------------------------------------------------
void authorize(Window* parent, std::string reason, std::shared_ptr<base::AdminConnection> connection,
               std::function<void(bool ok)> done)
{
    if (!connection || !connection->connected()) {
        AlertOptions o;
        o.title = tr("Administrator tasks are not available");
        o.message = tr("The authorisation service does not answer.");
        o.kind = AlertOptions::Error;
        showAlert(parent, std::move(o), [done = std::move(done)](int, bool) { if (done) done(false); });
        return;
    }
    DialogParts parts = makeDialog(tr("Administrator password"), reason, "symbols/shield", theme().accentText);
    Window* w = parts.window;
    parts.column->layout.minWidth = 290;
    auto* field = parts.column->add<TextField>("", tr("Password"));
    field->secure = true;
    field->layout.margin.top = 10;
    field->name = "password";
    auto* problem = parts.column->add<Label>("", theme().caption, theme().danger);
    problem->wrap = true;
    problem->layout.margin.top = 4;
    problem->setVisible(false);
    problem->name = "problem";
    auto* cancel = parts.buttons->add<Button>(tr("Cancel"), [w] { w->destroy(); });
    auto* ok = parts.buttons->add<Button>(tr("Continue"), nullptr, ButtonStyle::Primary);
    auto granted = std::make_shared<bool>(false);
    ok->onClick = [=, id = w->d->id] {
        if (!ok->enabled()) return;
        ok->setEnabled(false);
        field->setEnabled(false);
        auto answer = std::make_shared<base::Json>();
        std::string password = field->text();
        runAsync([=] {
            *answer = connection->request(base::Json::object({{"op", "authorize"}, {"password", password}}));
        }, [=] {
            if (!findWindow(id) || w->d->closing) return;       // cancelled meanwhile
            if ((*answer)["ok"].asBool()) {
                *granted = true;
                w->destroy();
                return;
            }
            std::string text = (*answer)["error"].asString();
            problem->setText(text.empty() ? tr("The password is not correct.") : text);
            problem->setVisible(true);
            ok->setEnabled(true);
            field->setEnabled(true);
            field->setText("");
            field->focus();
            w->resize(w->d->naturalSize());
        });
    };
    field->onSubmit = [ok](const std::string&) { ok->click(); };
    w->setDefaultButton(ok);
    w->setCancelButton(cancel);
    w->setFocus(field);
    w->onClosed = [done = std::move(done), granted] {
        if (done) done(*granted);
    };
    openDialog(parent, w);
}

// --- About ---------------------------------------------------------------------------------------
void showAbout(Window*)
{
    Application::Private* a = appPrivate();
    static uint32_t open;
    if (Window::Private* p = findWindow(open)) {
        p->window->activate();
        return;
    }
    base::AppInfo info = a ? a->info : base::AppInfo{};
    std::string name = info.name.empty() ? (a ? a->id : "MiniKit") : info.name;
    WindowOptions o;
    o.title = base::format(tr("About %s"), name.c_str());
    o.size = {320, 0};
    o.style = WindowStyle::Dialog;
    o.resizable = false;
    Window* w = Window::create(std::move(o));
    open = w->d->id;
    auto* column = w->setContent<VStack>(4.0f, Insets(24, 16, 24, 24));
    column->align = Align::Center;
    column->add<ImageView>(applicationIcon(), 96.0f)->layout.margin.bottom = 8;
    column->add<Label>(name, theme().title);
    auto line = [&](const std::string& text, bool small) {
        if (text.empty()) return;
        auto* label = column->add<Label>(text, small ? theme().caption : theme().body);
        label->secondary = true;
        label->align = TextAlign::Center;
        label->wrap = true;
        label->selectable = true;
    };
    if (!info.version.empty()) line(base::format(tr("Version %s"), info.version.c_str()), true);
    if (!info.description.empty()) column->add<Spacer>(8.0f);
    line(info.description, false);
    if (!info.developer.empty()) column->add<Spacer>(4.0f);
    line(info.developer, true);
    w->show();
}

}  // namespace mk
