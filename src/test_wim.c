/*
 *  test_wim.c  --  unit tests for wim.c
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include <stdio.h>
#include <string.h>

#include "wim.h"

#define E "\033"

/* the bytes of a string literal, which may hold a '\0' */
#define BYTES(s) s, sizeof(s) - 1

static int failures;

static void print_escaped(const char *s, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\033')
            printf("\\e");
        else if (c < 0x20 || c == 0x7f)
            printf("\\%03o", c);
        else
            printf("%c", c);
    }
}

static void report(const char *what, size_t cut, const char *got,
                   size_t len)
{
    printf("FAIL %s", what);
    if (cut != 0)
        printf(" (cut after %zu bytes)", cut);
    printf(": got \"");
    print_escaped(got, len);
    printf("\"\n");
    ++failures;
}

/*
 * decode the bytes 'in' at once, and in two reads cut at each place, and
 * check that they give 'expect' each time
 */
static void check(const char *what, const void *in, size_t inlen,
                  const void *expect, size_t explen)
{
    for (size_t cut = 0; cut < inlen; ++cut) {
        struct wim_decoder dec = { 0 };
        char buf[256 + WIM_PARTIAL_MAX];
        size_t len = 0;
        size_t first = cut == 0 ? inlen : cut;
        memcpy(buf, in, first);
        len += wim_decode(&dec, buf, first);
        if (cut != 0) {
            memcpy(buf + len, (const char *)in + cut, inlen - cut);
            len += wim_decode(&dec, buf + len, inlen - cut);
        }
        if (len != explen || memcmp(buf, expect, len) != 0) {
            report(what, cut, buf, len);
            return;
        }
    }
}

/* the press and release of a key, as Windows Terminal sends them */
#define KEY(vk_sc_uc, cs) E "[" vk_sc_uc ";1;" cs ";1_" \
                          E "[" vk_sc_uc ";0;" cs ";1_"

int main(void)
{
    check("KP1", BYTES(KEY("97;79;49", "32")), BYTES(E "Oq"));
    check("KP3", BYTES(KEY("99;81;51", "32")), BYTES(E "Os"));
    check("KP0 and KP9", BYTES(KEY("96;82;48", "32") KEY("105;73;57", "32")),
          BYTES(E "Op" E "Oy"));
    check("KP point", BYTES(KEY("110;83;46", "32")), BYTES(E "On"));
    check("the 3 of the top row", BYTES(KEY("51;4;51", "32")), BYTES("3"));
    check("KP3 with NumLock off", BYTES(KEY("34;81;0", "0")), BYTES(E "[6~"));
    check("KP1 with NumLock off", BYTES(KEY("35;79;0", "0")), BYTES(E "OF"));
    check("KP5 with NumLock off", BYTES(KEY("12;76;0", "0")), BYTES(""));
    check("KP point with NumLock off", BYTES(KEY("46;83;0", "0")),
          BYTES(E "[3~"));
    check("gray Page Down", BYTES(KEY("34;81;0", "256")), BYTES(E "[6~"));
    check("KP Enter", BYTES(KEY("13;28;13", "288")), BYTES(E "OM"));
    check("Enter", BYTES(KEY("13;28;13", "32")), BYTES("\r"));
    check("KP*", BYTES(KEY("106;55;42", "32")), BYTES(E "Oj"));
    check("KP+", BYTES(KEY("107;78;43", "32")), BYTES(E "Ok"));
    check("KP-", BYTES(KEY("109;74;45", "32")), BYTES(E "Om"));
    check("KP/", BYTES(KEY("111;53;47", "288")), BYTES(E "Oo"));
    check("KP+ with NumLock off", BYTES(KEY("107;78;43", "0")),
          BYTES(E "Ok"));
    check("the - of the top row", BYTES(KEY("189;12;45", "32")),
          BYTES("-"));
    check("NumLock", BYTES(KEY("144;69;0", "288")), BYTES(""));
    check("Shift", BYTES(E "[16;42;0;1;16;1_" E "[16;42;0;0;0;1_"),
          BYTES(""));
    check("a release alone", BYTES(E "[86;47;22;0;24;1_"), BYTES(""));

    check("Alt+x", BYTES(KEY("88;45;120", "2")), BYTES(E "x"));
    check("right Alt+2 without AltGr", BYTES(KEY("50;3;50", "1")),
          BYTES(E "2"));
    check("AltGr+2", BYTES(KEY("50;3;64", "9")), BYTES("@"));
    check("AltGr+3", BYTES(KEY("51;4;163", "9")), BYTES(u8"£"));
    check("Ctrl+a", BYTES(KEY("65;30;1", "8")), BYTES("\001"));
    check("Ctrl+Alt+a", BYTES(KEY("65;30;1", "10")), BYTES(E "\001"));
    check("Ctrl+Space", BYTES(KEY("32;57;32", "8")), BYTES("\0"));
    check("Ctrl+2", BYTES(KEY("50;3;0", "8")), BYTES("\0"));
    check("Esc", BYTES(KEY("27;1;27", "0")), BYTES(E));
    check("Backspace", BYTES(KEY("8;14;8", "0")), BYTES("\177"));
    check("Ctrl+Backspace", BYTES(KEY("8;14;127", "8")), BYTES("\b"));
    check("Alt+Backspace", BYTES(KEY("8;14;8", "2")), BYTES(E "\177"));
    check("Shift+Tab", BYTES(KEY("9;15;9", "16")), BYTES(E "[Z"));

    check("Up", BYTES(KEY("38;72;0", "256")), BYTES(E "OA"));
    check("Ctrl+Up", BYTES(KEY("38;72;0", "264")), BYTES(E "[1;5A"));
    check("Shift+Home", BYTES(KEY("36;71;0", "272")), BYTES(E "[1;2H"));
    check("Delete", BYTES(KEY("46;83;0", "256")), BYTES(E "[3~"));
    check("F3", BYTES(KEY("114;61;0", "0")), BYTES(E "OR"));
    check("Shift+F5", BYTES(KEY("116;63;0", "16")), BYTES(E "[15;2~"));
    check("Ctrl+Alt+Shift+F12", BYTES(KEY("123;88;0", "26")),
          BYTES(E "[24;8~"));

    check("surrogates", BYTES(E "[0;0;55357;1;32;1_" E "[0;0;56832;1;32;1_"),
          BYTES(u8"😀"));
    check("a low surrogate alone", BYTES(E "[0;0;56832;1;32;1_"), BYTES(""));
    check("a character typed with Alt and the number pad",
          BYTES(E "[18;56;0;1;2;1_" KEY("102;77;0", "2")
                KEY("99;81;0", "2") E "[18;56;8364;0;0;1_"),
          BYTES(u8"€"));
    check("a character typed with Alt and the number pad, NumLock off",
          BYTES(E "[18;56;0;1;2;1_" KEY("39;77;0", "2")
                KEY("34;81;0", "2") E "[18;56;8364;0;0;1_"),
          BYTES(u8"€"));
    check("Alt+Right", BYTES(KEY("39;77;0", "258")), BYTES(E "[1;3C"));
    check("a character conhost sends without a key",
          BYTES(KEY("0;0;233", "0")), BYTES(u8"é"));
    check("a repeat", BYTES(E "[88;45;120;1;0;3_"), BYTES("xxx"));
    check("numbers left out", BYTES(E "[;;97;1_" E "[;;98;1;;_"),
          BYTES("ab"));

    check("text", BYTES(u8"a|é€😀"), BYTES(u8"a|é€😀"));
    check("text and keys", BYTES("ab" KEY("99;81;51", "32") "c"),
          BYTES("ab" E "Osc"));
    check("other sequences", BYTES("a" E "[6~" E "x" E "[?1;2c" E "O"),
          BYTES("a" E "[6~" E "x" E "[?1;2c" E "O"));
    check("too many numbers", BYTES(E "[1;2;3;4;5;6;7_"),
          BYTES(E "[1;2;3;4;5;6;7_"));
    check("too many digits", BYTES(E "[123456;1_"), BYTES(E "[123456;1_"));
    check("bracketed paste markers as text", BYTES(E "[200~ab" E "[201~"),
          BYTES(E "[200~ab" E "[201~"));

    /* the start of an event waits for the rest */
    struct wim_decoder dec = { 0 };
    char buf[64 + WIM_PARTIAL_MAX];
    memcpy(buf, "a" E "[99;81", 7);
    size_t len = wim_decode(&dec, buf, 7);
    if (len != 1 || buf[0] != 'a')
        report("the start of an event", 0, buf, len);
    memcpy(buf, ";51;1;32;1_", 11);
    len = wim_decode(&dec, buf, 11);
    if (len != 3 || memcmp(buf, E "Os", 3) != 0)
        report("the rest of an event", 0, buf, len);

    if (failures != 0) {
        printf("%d failure%s\n", failures, failures == 1 ? "" : "s");
        return 1;
    }
    return 0;
}
