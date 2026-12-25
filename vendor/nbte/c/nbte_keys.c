/* nbte_keys.c - see nbte_keys.h. Key codes are those of the USB HID usage table, page 7. */
#include "nbte_keys.h"

enum { CODE_A = 4, CODE_1 = 30, CODE_ENTER = 40, CODE_SPACE = 44, CODE_MINUS = 45, CODE_SLASH = 56, CODE_CAPS = 57 };
enum { CODE_PAD_FIRST = 84, CODE_PAD_ENTER = 88, CODE_PAD_LAST = 99, CODE_ISO = 100 };
enum { CTRL = 0x11, SHIFT = 0x22, ALT = 0x44, WIN = 0x88 };

/* What the codes 4..56 type; a space stands for a key that is not text (Enter, Escape, Backspace, Tab, Space). */
static const char g_english[] = "abcdefghijklmnopqrstuvwxyz1234567890     -=[]\\\\;'`,./";
static const char g_english_shift[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()     _+{}||:\"~<>?";
static const char *const g_ukrainian[] = {
    "ф", "и", "с", "в", "у", "а", "п", "р", "ш", "о", "л", "д", "ь", "т", "щ", "з", "й", "к", "і", "е", "г", "м",
    "ц", "ч", "н", "я", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "", "", "", "", "", "-", "=", "х", "ї",
    "ґ", "ґ", "ж", "є", "'", "б", "ю", ".",
};
static const char *const g_ukrainian_shift[] = {
    "Ф", "И", "С", "В", "У", "А", "П", "Р", "Ш", "О", "Л", "Д", "Ь", "Т", "Щ", "З", "Й", "К", "І", "Е", "Г", "М",
    "Ц", "Ч", "Н", "Я", "!", "\"", "№", ";", "%", ":", "?", "*", "(", ")", "", "", "", "", "", "_", "+", "Х", "Ї",
    "Ґ", "Ґ", "Ж", "Є", "~", "Б", "Ю", ",",
};
static const char g_pad[] = "/*-+ 1234567890.";

static const struct { uint8_t code; const char *name; } g_names[] = {
    {CODE_ENTER, "enter"}, {41, "escape"}, {42, "backspace"}, {43, "tab"}, {CODE_SPACE, "space"}, {62, "f5"},
    {74, "home"}, {75, "pageup"}, {76, "delete"}, {77, "end"}, {78, "pagedown"}, {79, "right"}, {80, "left"},
    {81, "down"}, {82, "up"}, {CODE_PAD_ENTER, "enter"},
};

static int is_letter(const struct nbte_keys *keys, uint8_t code)
{
    if (code >= CODE_A && code < CODE_1)
        return 1;
    /* the Ukrainian letters on the bracket, backslash, semicolon, quote, comma and full stop keys */
    return keys->ukrainian && ((code >= 47 && code <= 52) || code == 54 || code == 55);
}

static void copy_text(char text[4], const char *from)
{
    int i;
    for (i = 0; i < 3 && from[i]; i++)
        text[i] = from[i];
    text[i] = 0;
}

/* The key's name or text; 0 when the code means nothing here. */
static int describe(const struct nbte_keys *keys, uint8_t code, struct nbte_key *key)
{
    unsigned i;
    int shift = (keys->modifiers & SHIFT) != 0;
    char one[2] = {0, 0};
    key->name = 0;
    key->text[0] = 0;
    key->ctrl = (keys->modifiers & CTRL) != 0;
    key->alt = (keys->modifiers & ALT) != 0;
    key->shift = shift;
    for (i = 0; i < sizeof g_names / sizeof g_names[0]; i++)
        if (g_names[i].code == code) {
            key->name = g_names[i].name;
            return 1;
        }
    if (code >= CODE_PAD_FIRST && code <= CODE_PAD_LAST) {
        one[0] = g_pad[code - CODE_PAD_FIRST];
        copy_text(key->text, one);
        return 1;
    }
    if (code == CODE_ISO)
        code = 49;                                  /* the key beside the left Shift of a European keyboard */
    if (code < CODE_A || code > CODE_SLASH)
        return 0;
    if (keys->caps && is_letter(keys, code))
        shift = !shift;
    if (keys->ukrainian && !key->ctrl) {            /* Ctrl+L is Ctrl+L in any layout */
        copy_text(key->text, (shift ? g_ukrainian_shift : g_ukrainian)[code - CODE_A]);
    } else {
        one[0] = (shift ? g_english_shift : g_english)[code - CODE_A];
        copy_text(key->text, one);
    }
    return 1;
}

static int contains(const uint8_t codes[6], uint8_t code)
{
    int i;
    for (i = 0; i < 6; i++)
        if (codes[i] == code)
            return 1;
    return 0;
}

/* Alt+Shift counts when the second of the two goes down. */
static void change_layout(struct nbte_keys *keys, uint8_t modifiers)
{
    int now = (modifiers & ALT) && (modifiers & SHIFT);
    int before = (keys->modifiers & ALT) && (keys->modifiers & SHIFT);
    if (now && !before)
        keys->ukrainian = !keys->ukrainian;
}

static void key_down(struct nbte_keys *keys, uint8_t code, nbte_key_handler handler, void *context)
{
    struct nbte_key key;
    if (code == CODE_CAPS) {
        keys->caps = !keys->caps;
        return;
    }
    if (code == CODE_SPACE && (keys->modifiers & (CTRL | WIN))) {
        keys->ukrainian = !keys->ukrainian;
        return;
    }
    if (!describe(keys, code, &key))
        return;
    keys->held = code;
    handler(context, &key);
}

void nbte_keys_report(struct nbte_keys *keys, const uint8_t report[NBTE_KEYS_REPORT], nbte_key_handler handler,
                      void *context)
{
    const uint8_t *codes = report + 2;
    int i;
    if (codes[0] >= 1 && codes[0] <= 3)
        return;                                     /* too many keys at once: the codes are not known */
    change_layout(keys, report[0]);
    keys->modifiers = report[0];
    if (keys->held && !contains(codes, keys->held))
        keys->held = 0;
    for (i = 0; i < 6; i++)
        if (codes[i] && !contains(keys->before, codes[i]))
            key_down(keys, codes[i], handler, context);
    for (i = 0; i < 6; i++)
        keys->before[i] = codes[i];
}

void nbte_keys_repeat(const struct nbte_keys *keys, nbte_key_handler handler, void *context)
{
    struct nbte_key key;
    if (keys->held && describe(keys, keys->held, &key))
        handler(context, &key);
}
