#include "engine.h"

namespace wincompat
{
Runtime::Runtime() : p(new Process) {}
Runtime::~Runtime() { delete p; }

bool Runtime::load(string_view file, const vector<string>& args)
{
    delete p;
    p = new Process;
    return p->load(file, args);
}

State Runtime::step(uint64_t now, unsigned budget)
{
    p->pump(now, std::min(budget, 200000u));
    return p->state;
}

State Runtime::state() const { return p->state; }
int Runtime::nextDelay() const
{
    if (p->state == State::Running) return 1;
    uint64_t next = 0;
    if (p->state == State::Sleeping) next = p->wake;
    else if (p->state == State::Messages && !p->timers.empty()) {
        next = p->timers.front().next;
        for (auto& t : p->timers) next = std::min(next, t.next);
    } else return -1;
    return next <= p->ticks ? 1 : int(std::min(uint64_t(60000), next - p->ticks));
}

const Program& Runtime::program() const { return p->info; }
const string& Runtime::output() const { return p->output; }
const string& Runtime::error() const { return p->error; }
uint32_t Runtime::exitCode() const { return p->status; }
uint64_t Runtime::instructions() const { return p->total; }
const Dialog& Runtime::dialog() const { return p->dialog; }
const Window& Runtime::window() const { return p->window; }

void Runtime::submit(const string& line)
{
    if (p->state != State::Input || p->eof) return;
    if (line.size() > MaxString || p->input.size() + line.size() + 2 > MaxString) {
        p->fail("Input line too long");
        return;
    }
    p->input += line + "\r\n";
    p->print(line + "\n");
    if (p->state != State::Error) p->state = State::Running;
}

void Runtime::endInput()
{
    p->eof = true;
    if (p->state == State::Input) p->state = State::Running;
}

void Runtime::answer(int result)
{
    if (p->state != State::Dialog || !result) return;
    p->answer = result;
    p->state = State::Running;
}

void Runtime::click(unsigned i)
{
    if (!p->window.visible || i >= p->window.controls.size()) return;
    auto& control = p->window.controls[i];
    if (!control.enabled || !control.visible) return;
    if (control.kind != ControlKind::Check && control.kind != ControlKind::Button) return;
    if (control.kind == ControlKind::Check && (control.style & 15) == 3) {
        control.checked = !control.checked;
        p->changed();
    }
    p->focus = Process::First + i;
    p->post({Process::Main, 0x111, control.id & 65535, Process::First + i});
}

void Runtime::choose(unsigned i, int option)
{
    if (!p->window.visible || i >= p->window.controls.size()) return;
    auto& c = p->window.controls[i];
    if (!c.visible || !c.enabled || c.kind != ControlKind::Combo || option < 0 ||
        size_t(option) >= c.options.size() || option == c.selected) return;
    c.selected = option;
    c.text = c.options[option];
    p->focus = Process::First + i;
    p->post({Process::Main, 0x111, (c.id & 65535) | 0x10000, Process::First + i});
    p->changed();
}

void Runtime::edit(unsigned i, const string& value)
{
    if (i >= p->window.controls.size() || value.size() > MaxString) return;
    auto& control = p->window.controls[i];
    if (!control.visible || !control.enabled || control.kind != ControlKind::Edit ||
        (control.style & 0x800) || value == control.text) return;
    control.text = value;
    p->focus = Process::First + i;
    p->post({Process::Main, 0x111, (control.id & 65535) | 0x03000000, Process::First + i});
    p->changed();
}

void Runtime::requestClose()
{
    if (p->window.exists) p->post({Process::Main, 0x10});
    else stop();
}

void Runtime::stop()
{
    if (p->state != State::Error && p->state != State::Exited && p->state != State::Empty) p->quit(130);
}

void Process::quit(uint32_t code)
{
    if (state == State::Error) return;
    status = code;
    state = State::Exited;
    window.exists = window.visible = false;
    changed();
}

void Process::post(Message m)
{
    if (state == State::Exited || state == State::Error || state == State::Empty) return;
    if (m.id == 0x200 && !queue.empty() && queue.back().id == m.id) {
        queue.back() = m;
        return;
    }
    if (m.id == 15 || m.id == 275) {
        for (const auto& item : queue)
            if (item.id == m.id && m.target == item.target && m.w == item.w) return;
    }
    if (queue.size() >= MaxMessages) { fail("Too many pending window messages"); return; }
    queue.push_back(m);
    if (state == State::Messages) state = State::Running;
}

void Process::tickTimers()
{
    for (auto& t : timers) {
        if (ticks < t.next) continue;
        t.next = ticks + t.period;
        post({Main, 275, t.id, t.procedure});
    }
}

void Process::callback(Word address, Message m, bool result)
{
    if (!address || callbacks.size() >= 24 || callbackPending) {
        fail("Invalid or deeply nested Windows callback");
        return;
    }
    callbackAddress = address;
    callbackPending = true;
    invoke = m;
    secondParam = m.id;
    useResult = result;
}

void Process::nextInChain()
{
    if (pending.entries.empty()) {
        if (pending.finish) quit(pending.exitStatus);
        pending = {};
        return;
    }
    Word addr = pending.entries.back();
    pending.entries.pop_back();
    callback(addr, {}, false);
}

void Process::enterCallback()
{
    callbackPending = false;
    callbacks.push_back({cpu, useResult, std::move(pending)});
    pending = {};
    cpu.r[SP] &= ~Word(15);
    if (info.x64) {
        cpu.r[SP] -= 32;
        cpu.r[CX] = invoke.target;
        cpu.r[DX] = secondParam;
        cpu.r[R8] = invoke.w;
        cpu.r[R9] = invoke.l;
    } else {
        push(invoke.l);
        push(invoke.w);
        push(secondParam);
        push(invoke.target);
    }
    push(returned);
    cpu.ip = callbackAddress;
}

void Process::leaveCallback()
{
    if (callbacks.empty()) { quit(uint32_t(cpu.r[AX])); return; }
    Word result = cpu.r[AX];
    if (destroying == callbacks.size()) {
        destroying = 0;
        window.exists = false;
        userData = 0;
    }
    auto& callback = callbacks.back();
    cpu = callback.saved;
    bool stop = callback.chain.stopOnError && uint32_t(result);
    if (callback.keepResult || stop) cpu.r[AX] = result;
    if (!stop) pending = std::move(callback.chain);
    callbacks.pop_back();
    nextInChain();
    if (callbackPending && state == State::Running) enterCallback();
}

Word Process::arg(unsigned n)
{
    if (info.x64 && n < 4) {
        constexpr unsigned regs[] = {CX, DX, R8, R9};
        return cpu.r[regs[n]];
    }
    return pointer(trim(cpu.r[SP] + Word(n + 1) * ptr()));
}

bool Process::api()
{
    Word slot = (cpu.ip - gate) / 16;
    bool method = slot >= MaxImports && slot < MaxImports + DisplayMethods;
    if ((!method && slot >= imports.size()) || (cpu.ip - gate) % 16) return fail("Invalid application function");
    const Import virtualMethod;
    const auto& fn = method ? virtualMethod : imports[size_t(slot)];
    const string& name = fn.name;
    const string& lib = fn.library;
    Word result = 0;
    unsigned count = 0;
    bool ok = false;
    if (method) ok = displayMethod(unsigned(slot - MaxImports), result, count);
    else if (fn.crt) ok = crtCall(name, result);
    else if (lib == "kernel32.dll" || lib == "kernelbase.dll" || lib.find("api-ms-win-core-") == 0)
        ok = systemCall(name, result, count);
    else if (lib == "user32.dll") ok = userCall(name, result, count);
    else if (lib == "ddraw.dll") ok = displayCall(name, result, count);
    else if (lib == "comctl32.dll") {
        if (name == "InitCommonControls" || name == "#17") {
            commonClasses |= 255;
            ok = true;
        } else if (name == "InitCommonControlsEx") {
            if (arg(0) && read(arg(0), 4) == 8) {
                commonClasses |= unsigned(read(arg(0) + 4, 4));
                result = 1;
            }
            count = 1;
            ok = true;
        }
    }
    else if (lib == "shell32.dll" || lib == "shfolder.dll") ok = shellCall(name, result, count);
    else if (lib == "gdi32.dll" || lib == "msimg32.dll") ok = drawCall(name, result, count);
    else if (lib == "winmm.dll") {
        if (name == "timeGetTime") { result = uint32_t(ticks); ok = true; }
        else if (name == "timeBeginPeriod" || name == "timeEndPeriod") {
            result = arg(0) >= 1 && arg(0) <= 1000 ? 0 : 97;
            count = 1;
            ok = true;
        } else if (name == "waveOutGetNumDevs" || name == "midiOutGetNumDevs" || name == "joyGetNumDevs") {
            ok = true;
        } else if (name == "PlaySoundA" || name == "PlaySoundW" || name == "sndPlaySoundA" || name == "sndPlaySoundW") {
            count = name[0] == 'P' ? 3 : 2;
            ok = true; // No audio device. The caller gets FALSE.
        }
    }
    if (!ok) return fail("Unsupported Windows call: " + lib + "!" + name);
    if (state != State::Running && state != State::Sleeping) return state != State::Error;
    // A modal dialog keeps its caller suspended. Restore the same import
    // frame after each dialog procedure, until EndDialog supplies the result.
    bool comparing = !sorts.empty() && sorts.back().gate == cpu.ip && sorts.back().depth == callbacks.size();
    if (callbackPending && (comparing || (modal.gate == cpu.ip && modal.depth == callbacks.size()))) {
        enterCallback();
        return true;
    }
    cpu.ip = pop();
    if (!info.x64) cpu.r[SP] = trim(cpu.r[SP] + count * 4);
    cpu.r[AX] = trim(result);
    if (callbackPending && state == State::Running) enterCallback();
    return true;
}

void Process::pump(uint64_t now, unsigned budget)
{
    if (state == State::Error || state == State::Exited || state == State::Empty) return;
    if (!started) { started = true; start = now; }
    ticks = std::max(now, ticks);
    tickTimers();
    if (state == State::Sleeping && ticks >= wake) state = State::Running;
    if (state != State::Running) return;
    unsigned cost = 0;
    while (state == State::Running && cost < budget) {
        if (work >= (info.graphical ? 6 * MaxWork : MaxWork)) {
            fail("Instruction limit reached without waiting for user input");
            return;
        }
        ++total;
        ++work;
        ++cost;
        if (cpu.ip == returned) leaveCallback();
        else if (cpu.ip >= gate && cpu.ip < returned) {
            apiCost = 64;
            api();
            work += apiCost;
            cost += apiCost;
        } else instruction();
    }
    if (state == State::Messages || state == State::Input || state == State::Dialog || state == State::Sleeping) work = 0;
}
}
