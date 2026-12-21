/* Harrow Point Light: a small text adventure.
 *
 * Rooms and objects are tables; everything that is special about a place or a
 * thing is in the function of its verb.  The game state is one structure, so
 * saving writes exactly that (as text, checked when it is read back). */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum room {
    JETTY, PATH, COTTAGE, CELLAR, GARDEN, BEACH, CAVE, DOOR, STORE, STAIRS, WATCH, LAMP, ROOMS,
    CARRIED = 100, NOWHERE
};
enum direction { NORTH, SOUTH, EAST, WEST, UP, DOWN, IN, OUT, DIRECTIONS };
static const char *const direction_names[DIRECTIONS] = {"north", "south", "east", "west", "up", "down",
                                                        "in", "out"};
#define NO (-1)

struct place {
    const char *name, *text;
    int exits[DIRECTIONS];
};
static const struct place places[ROOMS] = {
    [JETTY] = {"The jetty",
        "Your boat bumps against the old timbers and tugs at its line. The sea behind you is the colour "
        "of slate. A path climbs north to the houses; a strip of shingle runs east below the rocks.",
        {PATH, NO, BEACH, NO, PATH, NO, NO, NO}},
    [PATH] = {"The crossing of the paths",
        "Three paths meet in the wet grass. The keeper's cottage stands to the west, its garden lies "
        "north of here, and east, on the highest rock, the lighthouse: tall, white, and dark. The jetty "
        "is south.",
        {GARDEN, JETTY, DOOR, COTTAGE, NO, JETTY, NO, NO}},
    [COTTAGE] = {"The keeper's cottage",
        "One tidy room that smells of peat and tobacco. The stove is cold; they took old Merrin ashore "
        "at noon with his leg in splints. Steps lead down through a hatch into the cellar. The door is "
        "east.",
        {NO, NO, PATH, NO, NO, CELLAR, NO, PATH}},
    [CELLAR] = {"The cellar",
        "A low vault with shelves of preserves, every jar with a date in the same careful hand.",
        {NO, NO, NO, NO, COTTAGE, NO, NO, COTTAGE}},
    [GARDEN] = {"The garden",
        "Kale and leeks behind a wall that keeps the worst of the wind out. A scarecrow in oilskins "
        "holds its arms out to the storm. The path goes back south.",
        {NO, PATH, NO, NO, NO, NO, NO, PATH}},
    [BEACH] = {"The shingle beach",
        "Stones grind in the backwash. Between the rocks is a deep pool, left by the tide, and behind "
        "it the black mouth of a cave leads in under the island. The jetty is west.",
        {NO, NO, CAVE, JETTY, NO, NO, CAVE, NO}},
    [CAVE] = {"The sea cave",
        "The cave is long and narrow and booms with every wave. Old mooring rings are set in the wall; "
        "they were not put there by honest people. The way out is west.",
        {NO, NO, NO, BEACH, NO, NO, NO, BEACH}},
    [DOOR] = {"The foot of the tower",
        "From here the lighthouse seems to lean against the running clouds. Its iron door is in front "
        "of you, to the east. The path goes back west.",
        {NO, NO, STORE, PATH, NO, NO, STORE, NO}},
    [STORE] = {"The oil store",
        "A round room, cold as a well. An iron barrel with a brass tap stands on a cradle against the "
        "wall. An iron stair winds up into the tower; the door is west.",
        {NO, NO, NO, DOOR, STAIRS, NO, NO, DOOR}},
    [STAIRS] = {"The stairs",
        "A hundred and six steps, and the wind sings a different note at every window. You are halfway.",
        {NO, NO, NO, NO, WATCH, STORE, NO, NO}},
    [WATCH] = {"The watch room",
        "A chair, a clock, and a brass machine of weights and wheels as high as your chest: the "
        "clockwork that turns the great lens above. There is a square hole in its side. A ladder goes "
        "up, the stairs go down.",
        {NO, NO, NO, NO, LAMP, STAIRS, NO, NO}},
    [LAMP] = {"The lantern room",
        "Glass all around, and beyond it nothing but weather. In the middle stands the lens, taller "
        "than you, a beehive of prisms; inside it sits the lamp with its three wicks. The ladder goes "
        "down.",
        {NO, NO, NO, NO, NO, WATCH, NO, NO}},
};

enum thing {
    BOATHOOK, MATCHES, LANTERN, LOGBOOK, CAN, KEY, CRANK, CLOTH, COIN,
    /* things that stay where they are */
    BOAT, STOVE, JARS, SCARECROW, POOL, RINGS, IRONDOOR, BARREL, CLOCKWORK, LENS, BIGLAMP, SHIP, THINGS
};
struct object {
    const char *names;          /* space separated; the last one is printed */
    const char *there;          /* line in the description of its first place */
    const char *text;           /* "examine" */
    int start;
};
static const struct object objects[THINGS] = {
    [BOATHOOK] = {"hook pole boathook", "A boathook lies across the planks.",
        "Ten feet of ash with a bronze hook. It reaches where arms do not.", JETTY},
    [MATCHES] = {"match box matchbox matches", "A box of matches lies on the stove.",
        "\"Three Herrings, Damp Proof\". They rattle dryly.", COTTAGE},
    [LANTERN] = {"handlamp lantern", "A storm lantern hangs from a beam.",
        "A small lantern with a wire handle, and oil enough for the night.", COTTAGE},
    [LOGBOOK] = {"log book journal logbook", "The logbook lies open on the table.",
        "Merrin's logbook, bound in sailcloth. You could read it.", COTTAGE},
    [CAN] = {"oilcan can", "On the lowest shelf stands an oil can.",
        "", CELLAR},
    [KEY] = {"key", "", "A heavy key, green with salt, with a cork float on its ring.", NOWHERE},
    [CRANK] = {"handle crank", "A steel crank hangs on one of the rings, wrapped in greased paper.",
        "A steel crank with a square end. The smugglers' joke, or the keeper's hiding place.", CAVE},
    [CLOTH] = {"rag leather chamois cloth", "A clean chamois cloth is pegged to the scarecrow's sleeve.",
        "Soft leather, washed and dried many times.", GARDEN},
    [COIN] = {"sovereign gold coin", "", "A gold sovereign, 1846. It has been at sea for a while.", NOWHERE},
    [BOAT] = {"line boat", "", "She brought you here, and she will not bring you back before morning.", JETTY},
    [STOVE] = {"stove", "", "Swept and laid, ready for a match. It is not the fire that is needed tonight.", COTTAGE},
    [JARS] = {"preserves jar shelf shelves jars", "",
        "Gooseberry, gooseberry, plum, gooseberry. One jar is labelled \"NOT gooseberry\" and is empty.", CELLAR},
    [SCARECROW] = {"oilskins scarecrow", "", "It wears the keeper's old hat with some dignity.", GARDEN},
    [POOL] = {"water rockpool pool", "", "", BEACH},
    [RINGS] = {"ring wall rings", "", "Rust has eaten them to the thickness of a finger.", CAVE},
    [IRONDOOR] = {"door", "", "", DOOR},
    [BARREL] = {"tap oil barrel", "", "Colza oil, by the smell, and more than half full.", STORE},
    [CLOCKWORK] = {"machine weights clock hole wheels clockwork", "", "", WATCH},
    [LENS] = {"prisms glass lens", "", "", LAMP},
    [BIGLAMP] = {"wicks wick lamp", "", "", LAMP},
    [SHIP] = {"packet sea lights ship", "", "", LAMP},
};

static struct game {
    int room, turns, score;
    int where[THINGS];
    int visited[ROOMS];
    int unlocked, lit, filled, oiled, wound, clean, burning, poked, read;
} g;
static bool running = true, won;

/* --- Text -------------------------------------------------------------------- */
static void say(const char *text)
{
    int column = 0, width = 76;
    const char *columns = getenv("COLUMNS");
    if (columns && atoi(columns) >= 30 && atoi(columns) < 100) width = atoi(columns) - 2;
    while (*text) {
        size_t n = strcspn(text, " \n");
        if (column && column + 1 + (int)n > width) {
            putchar('\n');
            column = 0;
        }
        if (n) {
            if (column) putchar(' '), column++;
            fwrite(text, 1, n, stdout);
            column += (int)n;
        }
        text += n;
        if (*text == '\n') putchar('\n'), column = 0;
        if (*text) text++;
    }
    putchar('\n');
}
static const char *name_of(int thing)
{
    const char *space = strrchr(objects[thing].names, ' ');
    return space ? space + 1 : objects[thing].names;
}
static void say_about(const char *before, int thing, const char *after)
{
    char line[400];
    snprintf(line, sizeof(line), "%s%s%s", before, name_of(thing), after);
    say(line);
}
static void points(int *flag, int n)
{
    if (!*flag) g.score += n;
    *flag = 1;
}

static bool dark(void) { return g.room == CELLAR && !(g.lit && (g.where[LANTERN] == CARRIED || g.where[LANTERN] == g.room)); }
static bool here(int thing) { return g.where[thing] == g.room || g.where[thing] == CARRIED; }
static bool have(int thing) { return g.where[thing] == CARRIED; }

static void look(void)
{
    printf("\n%s\n", places[g.room].name);
    if (dark()) {
        say("It is too dark to see anything but the hatch above you.");
        return;
    }
    say(places[g.room].text);
    if (g.room == DOOR) say(g.unlocked ? "The iron door stands open." : "The iron door is shut.");
    for (int i = 0; i < BOAT; i++) {
        if (g.where[i] != g.room) continue;
        if (objects[i].start == g.room && *objects[i].there) say(objects[i].there);
        else say_about("There is a ", i, " here.");
    }
    if (g.room == LAMP && !g.burning)
        say("Far out, low between two squalls, you see a red light and a green one. The packet. She is "
            "holding straight for the rocks.");
}

/* --- Verbs ----------------------------------------------------------------------- */
static void go(int d)
{
    int to = places[g.room].exits[d];
    if (to == NO) {
        say(g.room == JETTY && d == SOUTH ? "In this sea? No." : "You cannot go that way.");
        return;
    }
    if (g.room == DOOR && to == STORE && !g.unlocked) {
        say("The iron door is locked.");
        return;
    }
    g.room = to;
    g.visited[to]++;
    if (g.visited[to] == 1 || dark()) look();
    else {
        printf("\n%s\n", places[to].name);
        for (int i = 0; i < BOAT; i++)
            if (g.where[i] == to) say_about("There is a ", i, " here.");
        if (to == DOOR && !g.unlocked) say("The iron door is shut.");
    }
}

static void examine(int t)
{
    switch (t) {
    case CAN: say(g.filled ? "A two-gallon can, full of lamp oil." : "A two-gallon can with a long spout. It is empty."); return;
    case IRONDOOR:
        say(g.unlocked ? "It stands open."
                       : "Riveted iron, painted green, locked. The keyhole is big enough for a thumb.");
        return;
    case POOL:
        if (g.where[KEY] == NOWHERE)
            say("Deep, and as cold as it looks. On the bottom something metal hangs from a cork float that "
                "has caught under a ledge, well beyond the reach of your arm.");
        else if (g.where[COIN] == NOWHERE)
            say("The water has cleared. Where the ledge was disturbed something small shines yellow.");
        else say("Water, weed, and one offended crab.");
        return;
    case CLOCKWORK:
        say(g.wound ? "The weights are up and the wheels are turning, slow and exact."
                    : "The weights have run all the way down. The square hole in the side takes a crank.");
        return;
    case LENS:
        say(g.clean ? "Not a speck on it. It bends the whole room upside down."
                    : "The storm has found a way in: the prisms are white with dried salt.");
        return;
    case BIGLAMP:
        say(g.burning ? "Three steady flames, too bright to look at."
            : g.oiled ? "The reservoir is full and the wicks are trimmed. All it needs is a flame."
                      : "Three broad wicks, trimmed. The oil reservoir below them is bone dry.");
        return;
    case SHIP: say(g.burning ? "Her lights swing round, both of them, and open sea lies in front of her."
                             : "A red light and a green one, coming closer. Nobody on her bridge can see these rocks."); return;
    default: say(objects[t].text);
    }
}

static void take(int t)
{
    if (have(t)) { say("You have it already."); return; }
    if (t == KEY || t == COIN) { say("You cannot see that here."); return; }
    if (t == BARREL && have(CAN)) { say("You could fill the can."); return; }
    if (t >= BOAT) { say(t == SHIP ? "Ambitious." : "That stays where it is."); return; }
    g.where[t] = CARRIED;
    say("Taken.");
}

/* The key and the coin lie in the pool. */
static void reach(void)
{
    if (!have(BOATHOOK)) {
        say("You lie down on the wet rock and stretch until your shoulder is under water. Not even close. "
            "You need something longer.");
    } else if (g.where[KEY] == NOWHERE) {
        g.where[KEY] = CARRIED;
        points(&g.poked, 15);
        say("You fish under the ledge with the boathook, feel it catch, and lift: a cork float, and on it "
            "a big iron key. Merrin must have dropped it when he fell.");
    } else if (g.where[COIN] == NOWHERE) {
        g.where[COIN] = CARRIED;
        g.score += 5;
        say("It takes patience and most of the feeling in your fingers. A gold sovereign! You owe the "
            "crab an apology.");
    } else {
        say("You stir up some sand.");
    }
}

static void unlock(void)
{
    if (g.room != DOOR) say("There is nothing to unlock here.");
    else if (g.unlocked) say("It is open.");
    else if (!have(KEY)) say("You rattle at it. Without the key you will not get in.");
    else {
        points(&g.unlocked, 10);
        say("The key turns with a groan and the door swings inwards.");
    }
}

static void light(int t)
{
    if (!have(MATCHES)) { say("With what? You have nothing that burns."); return; }
    if (t == LANTERN) {
        if (g.lit) say("It is burning.");
        else {
            points(&g.lit, 5);
            say("The wick catches at the second match. Warm yellow light.");
        }
    } else if (t == BIGLAMP) {
        if (g.burning) say("It is burning.");
        else if (!g.oiled) say("The wicks glow for a moment and go out. There is no oil in the lamp.");
        else if (!g.clean) say("Behind these white prisms the light would not reach the jetty. The lens has to be clean first.");
        else if (!g.wound) say("You stop with the match in your hand. A light that does not turn is just a light; "
                               "a captain knows Harrow Point by its flash. The clockwork has to run first.");
        else {
            points(&g.burning, 30);
            say("Three blue lines of flame run along the wicks, meet, and stand up white. The lens takes the "
                "light, folds it, and throws it out over the sea: one long beam, turning, once every ten "
                "seconds, exactly as it is written in every pilot book.\n\n"
                "Out in the dark a red light and a green light hesitate. Then the red one disappears. The "
                "packet has turned away from the rocks.\n\n"
                "Three short blasts of a ship's horn reach you on the wind.");
            won = true;
            running = false;
        }
    } else if (t == STOVE) say("It would be pleasant, but there is no time to sit by it.");
    else say("That would not help anybody.");
}

static void fill(int t)
{
    if (t == BIGLAMP || (t == CAN && g.room == LAMP && g.filled)) {
        if (g.room != LAMP) say("There is no such lamp here.");
        else if (g.oiled) say("It is full.");
        else if (!have(CAN) || !g.filled) say("You have no oil.");
        else {
            points(&g.oiled, 15);
            g.filled = 0;
            say("The oil runs down the long spout into the reservoir without a splash. Merrin would nod.");
        }
        return;
    }
    if (t != CAN) { say("That cannot be filled."); return; }
    if (!have(CAN)) say("You are not holding the can.");
    else if (g.filled) say("It is full.");
    else if (g.room == BEACH || g.room == JETTY) say("Salt water burns badly.");
    else if (g.room != STORE) say("There is nothing here to fill it with.");
    else {
        g.filled = 1;
        say("You open the brass tap. The can gets heavy quickly.");
    }
}

static void wind(void)
{
    if (g.room != WATCH) say("There is nothing to wind here.");
    else if (g.wound) say("The weights are up already.");
    else if (!have(CRANK)) say("The hole is square and as deep as a finger. You need the crank that belongs to it.");
    else {
        points(&g.wound, 10);
        say("You set the crank and turn. Two hundred clicks later the weights hang under the ceiling, the "
            "brake lets go, and above you something enormous begins to move.");
    }
}

static void clean(int t)
{
    if (t != LENS || g.room != LAMP) { say("It is clean enough."); return; }
    if (g.clean) say("It is spotless.");
    else if (!have(CLOTH)) say("With your wet sleeve? You would only move the salt around. You need a proper cloth.");
    else {
        points(&g.clean, 10);
        say("You work from the top down as he always did, prism by prism, until the glass disappears.");
    }
}

static void read_thing(int t)
{
    if (t == LOGBOOK) {
        g.read = 1;
        say("The last page: \"Glass falling since dawn. Light must be lit early. For whoever reads this in "
            "my place, in this order or in any other, but ALL of it:\n"
            "  Oil in the lamp. Barrel in the store, can in my cellar.\n"
            "  Salt off the lens. Use the chamois, not your sleeve.\n"
            "  Clock wound. Crank is where the free traders tied up, dry and safe.\n"
            "  Then, and only then, the match.\"\n"
            "Below, in shaky pencil: \"Dropped the key in the pool going down for limpets. Fool. - M.\"");
    } else say("There is nothing written on it.");
}

static void inventory(void)
{
    char line[400] = "You carry";
    int n = 0;
    for (int i = 0; i < BOAT; i++) n += have(i);
    if (!n) { say("Your hands are empty."); return; }
    for (int i = 0, k = 0; i < BOAT; i++) {
        if (!have(i)) continue;
        k++;
        const char *state = i == LANTERN && g.lit ? "burning " : i == CAN ? (g.filled ? "full " : "empty ") : "";
        size_t used = strlen(line);
        snprintf(line + used, sizeof(line) - used, "%s %s%s%s", k == 1 ? "" : k == n ? " and" : ",",
                 i == MATCHES ? "some " : i == LANTERN || i == CAN ? *state == 'e' ? "an " : "a " : "a ",
                 state, name_of(i));
    }
    strncat(line, ".", sizeof(line) - strlen(line) - 1);
    say(line);
}

static void score(void)
{
    static const char *const ranks[] = {"Passenger", "Deck hand", "Boatman", "Assistant keeper", "Keeper",
                                        "Principal keeper of Harrow Point"};
    char line[200];
    snprintf(line, sizeof(line), "%d of 100 points in %d turns. Rank: %s.", g.score, g.turns, ranks[g.score / 20]);
    say(line);
}

/* --- Saving ------------------------------------------------------------------------- */
static bool save_path(char *path, size_t size, bool create)
{
    const char *home = getenv("HOME");
    if (!home || !*home) return false;
    static const char *const steps[] = {"/Library", "/Library/Application Support",
                                        "/Library/Application Support/lighthouse"};
    for (size_t i = 0; create && i < 3; i++) {
        if ((size_t)snprintf(path, size, "%s%s", home, steps[i]) >= size) return false;
        if (mkdir(path, 0755) < 0 && errno != EEXIST) return false;
    }
    return (size_t)snprintf(path, size, "%s%s/save.txt", home, steps[2]) < size;
}
#define STATE_VALUES (sizeof(g) / sizeof(int))
static void save(void)
{
    char path[1024], fresh[1040];
    const int *values = (const int *)&g;
    if (!save_path(path, sizeof(path), true)) { say("There is no place to save to."); return; }
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    FILE *f = fopen(fresh, "w");
    bool ok = f != NULL;
    if (f) {
        ok = fprintf(f, "lighthouse 1\n") > 0;
        for (size_t i = 0; i < STATE_VALUES; i++) ok = fprintf(f, "%d\n", values[i]) > 0 && ok;
        ok = fclose(f) == 0 && ok;
    }
    say(ok && rename(fresh, path) == 0 ? "Saved." : "Saving failed.");
}
static bool restore(void)
{
    char path[1024], line[64];
    struct game loaded = g;
    int *values = (int *)&loaded;
    FILE *f = save_path(path, sizeof(path), false) ? fopen(path, "r") : NULL;
    if (!f) return false;
    bool ok = fgets(line, sizeof(line), f) && !strcmp(line, "lighthouse 1\n");
    for (size_t i = 0; ok && i < STATE_VALUES; i++) {
        char *end;
        ok = fgets(line, sizeof(line), f) != NULL;
        long v = ok ? strtol(line, &end, 10) : 0;
        ok = ok && *end == '\n' && v >= 0 && v < 1000000;
        values[i] = (int)v;
    }
    fclose(f);
    ok = ok && loaded.room < ROOMS && loaded.score <= 100;
    for (int i = 0; ok && i < THINGS; i++)
        ok = loaded.where[i] < ROOMS || loaded.where[i] == CARRIED || loaded.where[i] == NOWHERE;
    if (ok) g = loaded;
    return ok;
}

/* --- Parser ------------------------------------------------------------------------------ */
enum verb { V_GO = 1, V_LOOK, V_EXAMINE, V_TAKE, V_DROP, V_INVENTORY, V_READ, V_OPEN, V_USE, V_LIGHT, V_FILL,
            V_WIND, V_CLEAN, V_REACH, V_SCORE, V_SAVE, V_RESTORE, V_HELP, V_QUIT, V_WAIT, V_POUR, V_XYZZY };
static const struct { const char *words; enum verb verb; } verbs[] = {
    {"go walk run climb enter", V_GO}, {"look l", V_LOOK}, {"examine x inspect search", V_EXAMINE},
    {"take get grab pick", V_TAKE}, {"drop leave put", V_DROP}, {"inventory i inv", V_INVENTORY},
    {"read", V_READ}, {"open unlock", V_OPEN}, {"use", V_USE}, {"light ignite burn strike kindle", V_LIGHT},
    {"fill refill", V_FILL}, {"wind crank turn", V_WIND}, {"clean wipe polish rub", V_CLEAN},
    {"reach fish hook poke dive", V_REACH}, {"score", V_SCORE}, {"save", V_SAVE},
    {"restore load", V_RESTORE}, {"help h ?", V_HELP}, {"quit q exit bye", V_QUIT}, {"wait z", V_WAIT},
    {"pour empty", V_POUR}, {"xyzzy plugh", V_XYZZY}};

static bool in_list(const char *list, const char *word)
{
    size_t n = strlen(word);
    for (const char *p = list; n && (p = strstr(p, word)); p += n)
        if ((p == list || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
    return false;
}
static int find_direction(const char *w)
{
    static const char *const shorts[] = {"n", "s", "e", "w", "u", "d"};
    for (int i = 0; i < DIRECTIONS; i++)
        if (!strcmp(w, direction_names[i]) || (i < 6 && !strcmp(w, shorts[i]))) return i;
    return -1;
}

static void help(void)
{
    say("Write what you want to do: \"take boathook\", \"read the logbook\", \"unlock door\", \"go north\" or "
        "just \"n\". Useful words: look, examine, take, drop, inventory, use, light, fill, wind, clean, reach, "
        "wait, score, save, restore, quit.");
}

/* "use X" does the obvious thing with X. */
static void use(int t)
{
    if (t < BOAT && !have(t)) { say("You are not holding it."); return; }
    switch (t) {
    case BOATHOOK: if (g.room == BEACH) reach(); else say("There is nothing to reach here."); break;
    case KEY: case IRONDOOR: unlock(); break;
    case CRANK: case CLOCKWORK: wind(); break;
    case CLOTH: case LENS: if (g.room == LAMP) clean(LENS); else say("There is nothing to clean here."); break;
    case CAN: case BARREL: fill(CAN); break;
    case MATCHES: light(g.room == LAMP ? BIGLAMP : here(LANTERN) ? LANTERN : MATCHES); break;
    case LANTERN: light(LANTERN); break;
    case BIGLAMP: light(BIGLAMP); break;
    case LOGBOOK: read_thing(t); break;
    case COIN: say("Nobody here gives change."); break;
    default: say("You are not sure how.");
    }
}

static void command(char *line)
{
    char *words[8], *next = NULL;
    int count = 0, thing = -1, second = -1, direction;
    bool unknown = false;
    for (char *p = line; *p; p++) *p = isalnum((unsigned char)*p) || *p == '?' ? (char)tolower((unsigned char)*p) : ' ';
    for (char *w = strtok_r(line, " ", &next); w && count < 8; w = strtok_r(NULL, " ", &next))
        if (!in_list("the a an at to with on in from of up my some and", w) || (!count && strcmp(w, "the")) ||
            (count == 1 && (!next || !*next) && find_direction(w) >= 0))
            words[count++] = w;
    if (!count) return;
    g.turns++;
    if ((direction = find_direction(words[0])) >= 0) { go(direction); return; }
    enum verb verb = 0;
    for (size_t i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++)
        if (in_list(verbs[i].words, words[0])) verb = verbs[i].verb;
    if (!verb) {
        say("You do not know how to do that. (\"help\" lists some useful words.)");
        g.turns--;
        return;
    }
    for (int w = 1; w < count; w++) {
        int found = -1;
        for (int i = 0; i < THINGS; i++)
            if (in_list(objects[i].names, words[w]) && (found < 0 || (here(i) && !here(found)))) found = i;
        if (found < 0) unknown = true;
        else if (thing < 0) thing = found;
        else second = found;
    }

    switch (verb) {
    case V_GO:
        direction = count > 1 ? find_direction(words[1]) : -1;
        if (direction >= 0) go(direction);
        else if (count > 1 && in_list("cave tower lighthouse cottage", words[1]) &&
                 (g.room == BEACH || g.room == DOOR || g.room == PATH))
            go(g.room == PATH ? (!strcmp(words[1], "cottage") ? WEST : EAST) : IN);
        else if (count > 1 && in_list("stairs ladder stair", words[1])) go(UP);
        else say("Which way? The compass and up and down will do.");
        return;
    case V_LOOK: if (thing >= 0) break; look(); return;
    case V_INVENTORY: inventory(); return;
    case V_SCORE: g.turns--; score(); return;
    case V_SAVE: g.turns--; save(); return;
    case V_RESTORE:
        if (restore()) look();
        else say("There is nothing to restore.");
        return;
    case V_HELP: g.turns--; help(); return;
    case V_QUIT: running = false; return;
    case V_WAIT: say("A gust shakes the whole island. Waiting does not make it better."); return;
    case V_XYZZY: say("The wind drops for a moment, as if it was listening. Then it goes on."); return;
    case V_WIND: if (thing < 0 || thing == CRANK || thing == CLOCKWORK) { wind(); return; } break;
    case V_REACH: if (g.room == BEACH) { reach(); return; } say("There is nothing to reach here."); return;
    default: break;
    }
    if (thing < 0) {
        if (verb == V_TAKE && count > 1 && !strcmp(words[1], "all")) {
            bool any = false;
            for (int i = 0; i < BOAT && !dark(); i++)
                if (g.where[i] == g.room) {
                    g.where[i] = CARRIED;
                    any = true;
                    say_about("Taken: ", i, ".");
                }
            if (!any) say("There is nothing to take.");
        } else say(unknown ? "You see nothing like that." : "What exactly?");
        return;
    }
    if (dark() && !have(thing)) { say("It is too dark for that."); return; }
    /* The key and the coin can be named while they are still under water. */
    if (g.room == BEACH && (thing == KEY || thing == COIN) && g.where[thing] == NOWHERE &&
        (thing == KEY || g.where[KEY] != NOWHERE)) {
        if (verb == V_TAKE || verb == V_USE) reach();
        else examine(POOL);
        return;
    }
    if (thing == BARREL && have(CAN) && g.room != STORE) thing = CAN;   /* "pour oil into the lamp" */
    if (!here(thing)) { say("You cannot see that here."); return; }
    switch (verb) {
    case V_LOOK: case V_EXAMINE: examine(thing); break;
    case V_TAKE: take(thing); break;
    case V_DROP:
        if (thing == CAN && second == BIGLAMP) fill(BIGLAMP);
        else if (!have(thing)) say("You are not holding it.");
        else { g.where[thing] = g.room; say("Dropped."); }
        break;
    case V_READ: read_thing(thing); break;
    case V_OPEN:
        if (thing == IRONDOOR || thing == KEY) unlock();
        else say("It does not open.");
        break;
    case V_USE: use(thing); break;
    case V_LIGHT: light(thing == MATCHES && second >= 0 ? second : thing == MATCHES && g.room == LAMP ? BIGLAMP : thing); break;
    case V_FILL: fill(thing == BARREL ? CAN : thing); break;
    case V_POUR:
        if (g.room == LAMP && (thing == CAN || thing == BARREL)) fill(BIGLAMP);
        else say("Better not. Good oil is hard to come by out here.");
        break;
    case V_WIND: say("It does not turn."); break;
    case V_CLEAN: clean(thing); break;
    default: say("Nothing happens.");
    }
}

int main(int argc, char **argv)
{
    char line[200];
    if (argc > 1) {
        printf("usage: lighthouse\nA text adventure; \"help\" inside the game explains the rest.\n");
        return strcmp(argv[1], "--help") && strcmp(argv[1], "-h") ? 2 : 0;
    }
    for (int i = 0; i < THINGS; i++) g.where[i] = objects[i].start;
    g.room = JETTY;
    g.visited[JETTY] = 1;
    puts("\nHARROW POINT LIGHT");
    say("\nThe wind has gone round to the south-west and the last daylight with it. At noon the mail boat "
        "took the keeper ashore with a broken leg. At four somebody noticed that nobody had taken his "
        "place. At six you were the only one in the harbour fool enough to row out.\n\n"
        "The evening packet is due within the hour, with ninety people on board, and Harrow Point is dark.\n\n"
        "(\"help\" explains how to play.)");
    look();
    while (running) {
        fputs("\n> ", stdout);
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        if (!strchr(line, '\n'))
            for (int c; (c = getchar()) != EOF && c != '\n';) {}
        command(line);
    }
    putchar('\n');
    if (won) {
        say("You sit down in Merrin's chair and watch the beam go round. Somebody has to, until morning.");
        if (g.where[COIN] == CARRIED)
            say("You turn the sovereign over in your fingers. It will buy the old man a very good stick.");
        putchar('\n');
    }
    score();
    return 0;
}
