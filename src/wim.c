/*
 *  wim.c  --  the keys that Windows Terminal sends in win32-input-mode,
 *             turned into what a terminal sends for them otherwise
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

/*
 * In win32-input-mode, turned on with ESC [ ? 9001 h, Windows Terminal
 * sends each press and release of a key as
 *
 *     ESC [ Vk ; Sc ; Uc ; Kd ; Cs ; Rc _
 *
 * with the virtual key code, the scan code, the character as a UTF-16
 * code unit, 1 for a press, the state of the modifiers and the repeat
 * count; each may be left out, as 0, but the repeat count as 1. A paste
 * and a character from the emoji panel come as text.
 *
 * The number pad keys then come apart from the others: with NumLock on
 * the digits and the point, and Enter and the operators always, are
 * turned into what xterm sends in application keypad mode, ESC O p to
 * ESC O y for the digits, as powwow binds them to walk around; with
 * NumLock off, and the other keys, into what xterm sends for them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "charset.h"
#include "wim.h"

/* the virtual key codes */
enum {
    VK_BACK     = 8,
    VK_TAB      = 9,
    VK_CLEAR    = 12,
    VK_RETURN   = 13,
    VK_SHIFT    = 16,
    VK_CONTROL  = 17,
    VK_MENU     = 18,           /* Alt */
    VK_CAPITAL  = 20,
    VK_SPACE    = 32,
    VK_PRIOR    = 33,
    VK_NEXT     = 34,
    VK_END      = 35,
    VK_HOME     = 36,
    VK_LEFT     = 37,
    VK_UP       = 38,
    VK_RIGHT    = 39,
    VK_DOWN     = 40,
    VK_INSERT   = 45,
    VK_DELETE   = 46,
    VK_2        = '2',
    VK_LWIN     = 91,
    VK_RWIN     = 92,
    VK_NUMPAD0  = 96,
    VK_NUMPAD9  = 105,
    VK_MULTIPLY = 106,
    VK_ADD      = 107,
    VK_SUBTRACT = 109,
    VK_DECIMAL  = 110,
    VK_DIVIDE   = 111,
    VK_F1       = 112,
    VK_F2       = 113,
    VK_F3       = 114,
    VK_F4       = 115,
    VK_F5       = 116,
    VK_F6       = 117,
    VK_F7       = 118,
    VK_F8       = 119,
    VK_F9       = 120,
    VK_F10      = 121,
    VK_F11      = 122,
    VK_F12      = 123,
    VK_NUMLOCK  = 144,
    VK_SCROLL   = 145,
    VK_LSHIFT   = 160,          /* to VK_RMENU, 165 */
    VK_RMENU    = 165,
};

/* the bits of the state of the modifiers; others are ignored */
enum {
    RIGHT_ALT_PRESSED  = 0x1,
    LEFT_ALT_PRESSED   = 0x2,
    RIGHT_CTRL_PRESSED = 0x4,
    LEFT_CTRL_PRESSED  = 0x8,
    SHIFT_PRESSED      = 0x10,
    ENHANCED_KEY       = 0x100,
};

/* the numbers of an event */
struct event {
    unsigned vk, sc, uc, kd, cs, rc;
};

/*
 * the length of the event at the start of the 'len' bytes at 's', which
 * start with ESC, stored in *ev; 0 if they may be the start of one, or -1
 * if they are not one
 */
static int parse_event(const char *s, size_t len, struct event *ev)
{
    unsigned v[6] = { 0 };
    int n = 0, digits = 0;

    if (len < 2)
        return 0;
    if (s[1] != '[')
        return -1;
    for (size_t i = 2; i < len; ++i) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            if (++digits > 5)
                return -1;
            v[n] = v[n] * 10 + (unsigned)(c - '0');
        } else if (c == ';') {
            if (++n == 6)
                return -1;
            digits = 0;
        } else if (c == '_') {
            *ev = (struct event){
                .vk = v[0], .sc = v[1], .uc = v[2], .kd = v[3], .cs = v[4],
                .rc = v[5] == 0 ? 1 : v[5],
            };
            return (int)i + 1;
        } else {
            return -1;
        }
    }
    return 0;
}

static bool is_modifier(unsigned vk)
{
    return (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU
            || vk == VK_CAPITAL || vk == VK_LWIN || vk == VK_RWIN
            || vk == VK_NUMLOCK || vk == VK_SCROLL
            || (vk >= VK_LSHIFT && vk <= VK_RMENU));
}

/*
 * the last character of the sequence of a number pad key that does not
 * depend on NumLock or does with it on, ESC O p to ESC O y for 0 to 9,
 * ESC O n for the point, ESC O j, k, m and o for *, +, - and /, and
 * ESC O M for Enter, which has ENHANCED_KEY in 'cs', or '\0' for another
 * key
 */
static char keypad_final(unsigned vk, unsigned cs)
{
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return "pqrstuvwxy"[vk - VK_NUMPAD0];
    switch (vk) {
    case VK_DECIMAL:
        return 'n';
    case VK_MULTIPLY:
        return 'j';
    case VK_ADD:
        return 'k';
    case VK_SUBTRACT:
        return 'm';
    case VK_DIVIDE:
        return 'o';
    case VK_RETURN:
        return (cs & ENHANCED_KEY) ? 'M' : '\0';
    default:
        return '\0';
    }
}

/* is 'vk' a number pad key with NumLock off? Insert, End and so on, but
 * without ENHANCED_KEY, which the gray keys have */
static bool is_keypad_off(unsigned vk, unsigned cs)
{
    if (cs & ENHANCED_KEY)
        return false;
    return (vk == VK_CLEAR || (vk >= VK_PRIOR && vk <= VK_DOWN)
            || vk == VK_INSERT || vk == VK_DELETE);
}

/*
 * the keys without a character, with the sequences of xterm: ESC O final
 * without modifiers, as with the cursor keys in application mode, which
 * the termcap ks of xterm turns on, else ESC [ 1 ; m final; or
 * ESC [ number ~ and ESC [ number ; m ~
 */
static const struct {
    unsigned char vk;
    char          final;
    unsigned char number;
} special_keys[] = {
    { VK_UP,     'A', 0  },
    { VK_DOWN,   'B', 0  },
    { VK_RIGHT,  'C', 0  },
    { VK_LEFT,   'D', 0  },
    { VK_END,    'F', 0  },
    { VK_HOME,   'H', 0  },
    { VK_F1,     'P', 0  },
    { VK_F2,     'Q', 0  },
    { VK_F3,     'R', 0  },
    { VK_F4,     'S', 0  },
    { VK_INSERT, '~', 2  },
    { VK_DELETE, '~', 3  },
    { VK_PRIOR,  '~', 5  },
    { VK_NEXT,   '~', 6  },
    { VK_F5,     '~', 15 },
    { VK_F6,     '~', 17 },
    { VK_F7,     '~', 18 },
    { VK_F8,     '~', 19 },
    { VK_F9,     '~', 20 },
    { VK_F10,    '~', 21 },
    { VK_F11,    '~', 23 },
    { VK_F12,    '~', 24 },
};

/* write the sequence of the key 'vk' at 't' and return its length, or 0
 * if it is not in special_keys */
static size_t put_special(unsigned vk, bool shift, bool alt, bool ctrl,
                          char *t)
{
    int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    for (size_t i = 0; i < sizeof special_keys / sizeof *special_keys;
         ++i) {
        if (special_keys[i].vk != vk)
            continue;
        char final = special_keys[i].final;
        int number = special_keys[i].number;
        int n;
        if (number == 0 && mod == 1)
            n = sprintf(t, "\033O%c", final);
        else if (number == 0)
            n = sprintf(t, "\033[1;%d%c", mod, final);
        else if (mod == 1)
            n = sprintf(t, "\033[%d~", number);
        else
            n = sprintf(t, "\033[%d;%d~", number, mod);
        return (size_t)n;
    }
    return 0;
}

/* write the character 'uc', a UTF-16 code unit, at 't' as UTF-8, after ESC
 * if 'esc', and return its length: 0 for a high surrogate, kept until the
 * low one */
static size_t put_char(struct wim_decoder *dec, unsigned uc, bool esc,
                       char *t)
{
    uint32_t cp = uc;
    if (unicode_is_high_surrogate(cp)) {
        dec->high = cp;
        return 0;
    }
    if (unicode_is_low_surrogate(cp)) {
        if (dec->high == 0)
            return 0;
        cp = utf16_join(dec->high, cp);
    }
    dec->high = 0;
    size_t n = 0;
    if (esc)
        t[n++] = '\033';
    return n + (size_t)utf8_put(cp, t + n);
}

/* write what a terminal sends for the event 'ev' at 't', at most 7 bytes
 * and a '\0', and return its length */
static size_t translate(struct wim_decoder *dec, const struct event *ev,
                        char *t)
{
    bool shift = ev->cs & SHIFT_PRESSED;
    bool alt = ev->cs & (RIGHT_ALT_PRESSED | LEFT_ALT_PRESSED);
    bool ctrl = ev->cs & (RIGHT_CTRL_PRESSED | LEFT_CTRL_PRESSED);

    /* releasing Alt after typing a character's number on the number pad,
     * which is also how conhost sends some text that it gets as text */
    if (ev->kd == 0) {
        if (ev->vk == VK_MENU && ev->uc != 0)
            return put_char(dec, ev->uc, false, t);
        return 0;
    }
    if (is_modifier(ev->vk))
        return 0;

    char kp = keypad_final(ev->vk, ev->cs);
    /* typing a character's number with Alt held, also with NumLock off */
    if ((kp != '\0' || is_keypad_off(ev->vk, ev->cs)) && alt && ev->uc == 0)
        return 0;
    if (kp != '\0')
        return (size_t)sprintf(t, "\033O%c", kp);

    size_t n = 0;
    /* Backspace as DEL, Ctrl+Backspace as C-h, as Windows Terminal sends
     * them; Windows has them the other way round */
    if (ev->vk == VK_BACK) {
        if (alt)
            t[n++] = '\033';
        t[n++] = ev->uc == 0x7f ? '\b' : '\177';
        return n;
    }
    if (ev->vk == VK_TAB && shift)
        return (size_t)sprintf(t, "\033[Z");
    /* Ctrl+Space comes with a space; AltGr is Ctrl and Alt, and AltGr+2
     * may be @ */
    if (ctrl && !alt
        && (ev->vk == VK_SPACE || (ev->vk == VK_2 && ev->uc == 0))) {
        t[n++] = '\0';
        return n;
    }
    n = put_special(ev->vk, shift, alt, ctrl, t);
    if (n > 0)
        return n;
    if (ev->uc != 0) {
        /* Ctrl and Alt with a printable character is AltGr */
        bool esc = (alt
                    && (!ctrl || ev->uc < 0x20 || ev->uc == 0x7f));
        return put_char(dec, ev->uc, esc, t);
    }
    return 0;
}

size_t wim_decode(struct wim_decoder *dec, char *buf, size_t len)
{
    if (dec->npartial > 0) {
        memmove(buf + dec->npartial, buf, len);
        memcpy(buf, dec->partial, dec->npartial);
        len += dec->npartial;
        dec->npartial = 0;
    }

    /* what an event gives is never longer than the event, so the bytes
     * written never pass those read */
    size_t in = 0, out = 0;
    while (in < len) {
        if (buf[in] != '\033') {
            buf[out++] = buf[in++];
            continue;
        }
        struct event ev;
        int n = parse_event(buf + in, len - in, &ev);
        if (n == 0) {
            dec->npartial = len - in;
            memcpy(dec->partial, buf + in, dec->npartial);
            break;
        }
        if (n < 0) {
            buf[out++] = buf[in++];
            continue;
        }
        in += (size_t)n;
        char t[16];
        size_t tn = translate(dec, &ev, t);
        /* the repeats that fit in the bytes of the event */
        for (unsigned r = 0; r < ev.rc && tn > 0 && out + tn <= in; ++r) {
            memcpy(buf + out, t, tn);
            out += tn;
        }
    }
    return out;
}
