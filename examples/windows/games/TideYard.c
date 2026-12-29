// Tide Yard. Move cargo onto all of the turquoise pads.
#include "arcade.h"

enum { Columns = 12, Rows = 8, Cells = Columns * Rows, Levels = 8, Tile = 36, Left = 20, Top = 76 };
typedef struct {
    unsigned version, level, unlocked, moves, player;
    unsigned char cargo[Cells];
} Save;
typedef struct { unsigned char player; signed char push; } Undo;
static char maps[Levels][Cells];
static Layer frame, port, tiles;
static Undo history[512];
static Save game;
static int count, flipped, saved = 1;

static int openTile(int at)
{
    if ((unsigned)at >= Cells) return 0;
    char c = maps[game.level][at];
    return c == '.' || c == '@' || c == '+' || c == '$' || c == '*';
}

static int pad(int at)
{
    char c = maps[game.level][at];
    return c == '+' || c == '*';
}

static int remaining(void)
{
    int n = 0;
    for (int i = 0; i < Cells; ++i) if (pad(i) && !game.cargo[i]) ++n;
    return n;
}

static int valid(void)
{
    if (game.version != 1 || game.level >= Levels || game.unlocked > Levels || game.unlocked < game.level ||
        game.moves > 1000000 || game.player >= Cells || !openTile((int)game.player) || game.cargo[game.player]) return 0;
    int crates = 0, pads = 0;
    for (int i = 0; i < Cells; ++i) {
        if (game.cargo[i] && (!openTile(i) || game.cargo[i] != 1)) return 0;
        crates += game.cargo[i];
        pads += pad(i);
    }
    return pads && crates == pads;
}

static void loadDock(unsigned level)
{
    game.version = 1;
    game.level = level;
    game.moves = 0;
    count = flipped = 0;
    for (int i = 0; i < Cells; ++i) {
        char c = maps[level][i];
        game.cargo[i] = c == '$' || c == '*';
        if (c == '@') game.player = (unsigned)i;
    }
}

static void save(void)
{
    if (!remaining() && game.unlocked <= game.level) game.unlocked = game.level + 1;
    saved = storeData(L"Dock.sav", &game, sizeof(game), 0);
}

static int adjacent(int a, int b)
{
    if (!openTile(b)) return 0;
    if (a - b == Columns || b - a == Columns) return 1;
    return a / Columns == b / Columns && (a - b == 1 || b - a == 1);
}

static int move(int delta)
{
    int old = (int)game.player, next = old + delta;
    if (!adjacent(old, next) || !remaining()) return 0;
    int push = 0;
    if (game.cargo[next]) {
        int end = next + delta;
        if (!adjacent(next, end) || game.cargo[end]) return 0;
        game.cargo[next] = 0;
        game.cargo[end] = 1;
        push = delta;
    }
    if (count == 512) {
        for (int i = 0; i < 256; ++i) history[i] = history[256 + i];
        count = 256;
    }
    history[count++] = (Undo){(unsigned char)old, (signed char)push};
    game.player = (unsigned)next;
    if (delta == -1 || delta == 1) flipped = delta < 0;
    ++game.moves;
    return 1;
}

static int undo(void)
{
    if (!count) return 0;
    Undo last = history[--count];
    if (last.push) {
        game.cargo[(int)game.player + last.push] = 0;
        game.cargo[game.player] = 1;
    }
    game.player = last.player;
    --game.moves;
    return 1;
}

static int press(unsigned key)
{
    if (key == 'U' || key == 8 || key == 'Z') return undo();
    if (key == 'R') loadDock(game.level);
    else if (key == 'B' && game.level > 0) loadDock(game.level - 1);
    else if (key == 'N' || key == 13 || key == 32) {
        if (game.unlocked <= game.level) return 0;
        loadDock((game.level + 1) % Levels);
    } else {
        if (key == 37 || key == 'A') return move(-1);
        if (key == 39 || key == 'D') return move(1);
        if (key == 38 || key == 'W') return move(-Columns);
        if (key == 40 || key == 'S') return move(Columns);
        return 0;
    }
    return 1;
}

static void draw(Handle screen)
{
    Handle dc = frame.dc;
    char text[80];
    BitBlt(dc, 0, 0, WIDTH, HEIGHT, port.dc, 0, 0, COPY);
    for (int i = 0; i < Cells; ++i) {
        char c = maps[game.level][i];
        if (c == '-') continue;
        int x = Left + (i % Columns) * Tile, y = Top + (i / Columns) * Tile;
        int tile = c == '#' ? 1 : pad(i) ? 2 : 0;
        BitBlt(dc, x, y, Tile, Tile, tiles.dc, Tile * tile, 0, COPY);
        if (game.cargo[i]) sprite(dc, x, y, Tile, Tile, tiles.dc, Tile * (pad(i) ? 4 : 3), 0);
        if ((unsigned)i == game.player) sprite(dc, x, y, Tile, Tile, tiles.dc, Tile * (5 + flipped), 0);
    }
    Dword pale = RGB(207, 233, 239), gold = RGB(255, 211, 128), green = RGB(112, 249, 220);
    sprintf(text, "DOCK  %u / %u", game.level + 1, Levels);
    label(dc, 298, 16, gold, text);
    sprintf(text, "MOVES  %u", game.moves);
    label(dc, 482, 16, pale, text);
    int left = remaining();
    if (left) {
        sprintf(text, "Open pads   %d", left);
        label(dc, 484, 115, pale, text);
    } else label(dc, 484, 115, green, "Dock clear!");
    label(dc, 484, 192, pale, "Arrows / WASD");
    label(dc, 484, 214, pale, "U    Undo");
    label(dc, 484, 236, pale, "R    Restart");
    label(dc, 484, 258, pale, "B    Previous");
    if (!saved) label(dc, 484, 306, gold, "Save failed");
    else if (!left) {
        label(dc, 484, 304, gold, game.level + 1 == Levels ? "All docks clear!" : "Cargo secured");
        label(dc, 484, 332, green, game.level + 1 == Levels ? "Enter   Replay" : "Enter   Next");
    } else {
        label(dc, 484, 304, pale, "Push crates");
        label(dc, 484, 326, pale, "onto the rings.");
    }
    BitBlt(screen, 0, 0, WIDTH, HEIGHT, dc, 0, 0, COPY);
}

static Result __stdcall puzzle(Handle w, unsigned message, Word key, Result value)
{
    switch (message) {
    case WM_CREATE: {
        Handle dc = GetDC(w);
        int ok = layer(&frame, dc, 0) && layer(&port, dc, L"Art\\Port.bmp") && layer(&tiles, dc, L"Art\\Tiles.bmp");
        ReleaseDC(w, dc);
        if (!ok || !loadData(L"Maps\\Docks.dat", maps, sizeof(maps))) {
            MessageBoxW(w, L"Install the game with its Art and Maps folders.", L"Tide Yard", 0x10);
            ExitProcess(1);
        }
        if (!loadData(L"Dock.sav", &game, sizeof(game)) || !valid()) {
            game.unlocked = 0;
            loadDock(0);
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (press((unsigned)key)) { save(); InvalidateRect(w, 0, 0); }
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: {
        int x = (short)value - Left, y = (short)(value >> 16) - Top;
        int changed = 0;
        if (message == WM_RBUTTONDOWN) changed = undo();
        else if (!remaining()) changed = press(13);
        else if (x >= 0 && x < Columns * Tile && y >= 0 && y < Rows * Tile)
            changed = move(y / Tile * Columns + x / Tile - (int)game.player);
        if (changed) { save(); InvalidateRect(w, 0, 0); }
        return 0;
    }
    case WM_PAINT: {
        Paint paint;
        Handle dc = BeginPaint(w, &paint);
        draw(dc);
        EndPaint(w, &paint);
        return 0;
    }
    case WM_DESTROY:
        drop(&frame); drop(&port); drop(&tiles);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, message, key, value);
}

void start(void) { application(puzzle, "Tide Yard", WIDTH, HEIGHT); }
