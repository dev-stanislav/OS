// Dusk Run. Deliver blue crystals through the air traffic over the port.
#include "arcade.h"

enum { Ready, Flying, Paused, Crashed };
typedef struct { int x, y, gem, taken; } Traffic;
static Layer frame, city, atlas;
static Traffic objects[5];
static Dword previous, seed;
static unsigned score, record, elapsed, streak;
static int phase, altitude, target, dragging, saved = 1;

static unsigned randomNumber(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 16;
}

static void begin(void)
{
    phase = Flying;
    score = elapsed = streak = 0;
    previous = timeGetTime();
    seed = previous + 7;
    target = altitude = 198;
    for (int i = 0; i < 5; ++i) objects[i] = (Traffic){306 + i * 160, 198, !(i & 1), 0};
    objects[1].y = 270;
    objects[2].y = 128;
    objects[3].y = 184;
    objects[4].y = 260;
}

static void checkpoint(void)
{
    if (record < score) {
        record = score;
        saved = storeData(L"Flight.sav", &record, sizeof(record), 0);
    }
}

static void toggle(void)
{
    if (phase == Ready || phase == Crashed) begin();
    else if (phase == Flying) { phase = Paused; checkpoint(); }
    else { phase = Flying; previous = timeGetTime(); }
}

static int held(int key) { return GetAsyncKeyState(key) < 0; }

static void tick(void)
{
    Dword now = timeGetTime();
    unsigned period = now - previous;
    previous = now;
    if (period > 100) period = 100;
    elapsed += period;
    int direction = (held(40) || held('S')) - (held(38) || held('W'));
    int step = (int)(period * 280 / 1000);
    if (step < 1) step = 1;
    if (dragging) {
        if (target > altitude) altitude += target - altitude > step ? step : target - altitude;
        if (target < altitude) altitude -= altitude - target > step ? step : altitude - target;
    } else altitude += direction * step;
    if (altitude < 68) altitude = 68;
    if (altitude > 338) altitude = 338;
    unsigned speed = 155 + (elapsed < 60000 ? elapsed / 300 : 200);
    for (int i = 0; i < 5; ++i) {
        Traffic* obj = &objects[i];
        int old = obj->x;
        obj->x -= (int)((period * speed + 500) / 1000);
        if (obj->x < -26) {
            obj->x += 800;
            obj->y = 78 + (int)(randomNumber() % 247);
            obj->gem = randomNumber() % 5 < 2;
            obj->taken = 0;
        }
        if (obj->taken) continue;
        if (old >= 76 && obj->x < 76) {
            if (obj->gem) streak = 0;
            else ++score;
        }
        if (obj->x < 78 || obj->x > 146 || altitude < obj->y - 23 || altitude > obj->y + 23) continue;
        if (obj->gem) {
            obj->taken = 1;
            if (streak < 5) ++streak;
            score += 5 * streak;
            checkpoint();
        } else {
            phase = Crashed;
            checkpoint();
            return;
        }
    }
}

static void draw(Handle screen)
{
    Handle dc = frame.dc;
    char line[96];
    BitBlt(dc, 0, 0, WIDTH, HEIGHT, city.dc, 0, 0, COPY);
    int anim = (elapsed / 108) & 1;
    for (int i = 0; i < 5; ++i) {
        Traffic* obj = &objects[i];
        if (obj->taken || obj->x > WIDTH + 24) continue;
        if (obj->gem) sprite(dc, obj->x - 16, obj->y - 16, 32, 32, atlas.dc, 224 + 32 * ((elapsed / 116) % 3), 0);
        else sprite(dc, obj->x - 24, obj->y - 20, 48, 40, atlas.dc, 128 + 48 * anim, 0);
    }
    sprite(dc, 74, altitude - 16, 64, 32, atlas.dc, 64 * anim, 0);
    sprintf(line, "SCORE  %u", score);
    label(dc, 266, 12, RGB(255, 239, 191), line);
    sprintf(line, "BEST  %u", record);
    label(dc, 414, 12, RGB(108, 248, 230), line);
    sprintf(line, "x%u", streak ? streak : 1);
    label(dc, 574, 12, RGB(253, 159, 129), line);
    if (phase != Flying) {
        int row = phase == Ready ? 48 : phase == Paused ? 128 : 208;
        sprite(dc, 168, 158, 304, 76, atlas.dc, 0, row);
        const char* text = phase == Ready ? "Press Space or click to fly" :
                           phase == Paused ? "Press Space to resume" : "Press Space to retry";
        label(dc, phase == Ready ? 232 : 244, 201, RGB(244, 235, 252), text);
    }
    if (!saved) label(dc, 20, 371, RGB(255, 163, 124), "Could not save the best score");
    else label(dc, 20, 371, RGB(172, 212, 236), "W / S   or   Up / Down   or   drag");
    label(dc, 335, 371, RGB(110, 247, 225), "Collect crystals");
    label(dc, 493, 371, RGB(247, 219, 200), "Space   Pause");
    BitBlt(screen, 0, 0, WIDTH, HEIGHT, dc, 0, 0, COPY);
}

static Result __stdcall game(Handle w, unsigned message, Word key, Result value)
{
    switch (message) {
    case WM_CREATE: {
        Handle dc = GetDC(w);
        int ok = layer(&frame, dc, 0) && layer(&city, dc, L"Art\\Dusk.bmp") && layer(&atlas, dc, L"Art\\Flight.bmp");
        ReleaseDC(w, dc);
        if (!ok || !SetTimer(w, 1, 32, 0)) {
            MessageBoxW(w, L"Install the game with both bitmaps from the Art folder.", L"Dusk Run", 0x10);
            ExitProcess(1);
        }
        if (!loadData(L"Flight.sav", &record, sizeof(record)) || record > 99999999) record = 0;
        begin();
        phase = Ready;
        return 0;
    }
    case WM_TIMER:
        if (phase == Flying) { tick(); InvalidateRect(w, 0, 0); }
        return 0;
    case WM_ACTIVATEAPP:
        if (!key) {
            dragging = 0;
            if (phase == Flying) { toggle(); InvalidateRect(w, 0, 0); }
        }
        return 0;
    case WM_KEYDOWN:
        if (value & 0x40000000) return 0;
        if (key == 32 || key == 13 || key == 'P') toggle();
        if (key == 27 && phase == Flying) toggle();
        InvalidateRect(w, 0, 0);
        return 0;
    case WM_LBUTTONDOWN:
        if (phase != Flying) toggle();
        SetCapture(w);
        dragging = 1;
        target = (short)(value >> 16);
        InvalidateRect(w, 0, 0);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) target = (short)(value >> 16);
        return 0;
    case WM_LBUTTONUP:
        dragging = 0;
        ReleaseCapture();
        return 0;
    case WM_PAINT: {
        Paint paint;
        Handle dc = BeginPaint(w, &paint);
        draw(dc);
        EndPaint(w, &paint);
        return 0;
    }
    case WM_DESTROY:
        checkpoint();
        KillTimer(w, 1);
        drop(&frame); drop(&city); drop(&atlas);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, message, key, value);
}

void start(void) { application(game, "Dusk Run", WIDTH, HEIGHT); }
