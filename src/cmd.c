/*
 *  cmd.c  --  functions for powwow's built-in #commands
 *
 *  (created: Finn Arne Gangstad (Ilie), Dec 25th, 1993)
 *
 *  Copyright (C) 1998 by Massimiliano Ghilardi
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 */

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <ctype.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#include "defines.h"

#ifdef HAVE_LIBDL
#include <dlfcn.h>
#endif

#include "main.h"
#include "utils.h"
#include "beam.h"
#include "cmd.h"
#include "cmd2.h"
#include "charname.h"
#include "edit.h"
#include "list.h"
#include "map.h"
#include "tcp.h"
#include "tls.h"
#include "tty.h"
#include "eval.h"
#include "log.h"
#include "charset.h"
#include "secret.h"
#include "osc.h"

/*           local function declarations            */
#define F(name) cmd_ ## name(char *arg)

static void F(help), F(action), F(add),
  F(addstatic), F(alias), F(at), F(beep), F(bind),
  F(cancel), F(capture), F(clear), F(connect), F(cpu),
  F(do), F(delim), F(edit), F(editsuffix), F(emulate), F(exe),
  F(file), F(for), F(hilite), F(history), F(host),
  F(identify), F(if), F(in), F(init), F(isprompt),
  F(key), F(keyedit),
  F(load), F(map), F(mark), F(movie),
  F(net), F(nice), F(option),
  F(prefix), F(print), F(prompt), F(put),
  F(qui), F(quit), F(quote),
  F(rawsend), F(rawprint), F(rebind), F(rebindall),
  F(record), F(request), F(reset), F(retrace),
  F(save), F(secret), F(send), F(setvar), F(snoop), F(spawn), F(stop),
  F(substitute), F(time), F(var), F(ver), F(while), F(write),
  F(eval), F(zap), F(group), F(speedwalk), F(groupdelim);
#ifdef USE_SHELL
static void F(shell);
#endif
#ifdef HAVE_LIBDL
static void F(module);
#endif

#undef F

/* This must be init'd now at runtime */
cmdstruct *commands = NULL;

#define C(cname, cfunct, chelp) \
    { .name = (cname), .help = (chelp), .funct = (cfunct) }

/* The builtin commands */
static cmdstruct default_commands[] =
{
    C("help",       cmd_help,
      "[-P|--no-pager] [keys|math|comment|<command>|&<function>]\tthis text,"
      " or help on specified topic"),
    C("17", (function_str)0,
      "<command>\trepeat <command> 17 times"),
#ifdef USE_SHELL
    C("!",          cmd_shell,
      "<shell-command>\texecute a shell command using /bin/sh, or"
      " #option shell"),
#endif
    C("action",     cmd_action,
      "[[<|=|>|%][+|-]<label>] [{<pattern>|(<expr>)}=[<command>]]\t"
      "delete/list/define actions"),
    C("add",        cmd_add,
      "{<text>|(<expr>)}\tadd the string to word completion list"),
    C("addstatic",  cmd_addstatic,
      "{<text>|(<expr>)}\tadd the string to the static completion list"),
    C("alias",      cmd_alias,
      "[<name>[=[<command>]]]\tdelete/list/define aliases"),
    C("at",         cmd_at,
      "[<label> [(<time>) [<command>]]]\tset time of delayed label"),
    C("beep",       cmd_beep,
      "\tmake your terminal beep (like #print (*7))"),
    C("bind",       cmd_bind,
      "[edit|functions|<key> [<sequence>][=[<command>]]]\tdelete/list/define"
      " key bindings"),
    C("cancel",     cmd_cancel,
      "[<number>]\tcancel editing session"),
    C("capture",    cmd_capture,
      "[[--telnet|--pcap|--pcap-raw] [>]<filename>]\tbegin/end of capture to"
      " file"),
    C("clear",      cmd_clear,
      "\tclear input line (use from spawned programs)"),
    C("connect",    cmd_connect,
      "[<session-id> [<initstr>]] [<host> <port>]\topen a new"
      " connection"),
    C("cpu",        cmd_cpu,
      "\tshow CPU time used by powwow"),
    C("delim",      cmd_delim,
      "[normal|program|{custom <chars>}]\tset word completion delimeters"),
    C("do",         cmd_do,
      "(<expr>) <command>\trepeat <command> <expr> times"),
    C("edit",       cmd_edit,
      "\tlist editing sessions"),
    C("editsuffix", cmd_editsuffix,
      "[<regexp>[=[<suffix>]]]\tdelete/list/define the suffixes of the"
      " files to edit"),
    C("emulate",    cmd_emulate,
      "[<|!]{<text>|(<expr>)}\tprocess result as if received from host"),
    C("exe",        cmd_exe,
      "[<|!]{<text>|(<expr>)}\texecute result as if typed from keyboard"),
    C("file",       cmd_file,
      "[=[<filename>]]\tset/show powwow definition file"),
    C("for",        cmd_for,
      "([<init>];<check>;[<loop>]) <command>\t"
      "while <check> is true execute <command>"),
    C("group",      cmd_group,
      "[<name>] [on|off|list]\tgroup alias/action manipulation"),
    C("groupdelim", cmd_groupdelim,
      "[<delimiter>]\tchange delimiter for action/alias groups"),
    C("hilite",     cmd_hilite,
      "[input|messages] [<attribute>|off|default]\thighlight your input line"
      " or powwow's messages"),
    C("history",    cmd_history,
      "[{<number>|(<expr>)}]\tlist/execute commands in history"),
    C("host",       cmd_host,
      "[<host> <port> [--tls[=<options>]|--no-tls] [--utf8|--latin1]]\t"
      "set/show address of default host"),
    C("identify",   cmd_identify,
      "[<startedit> [<endedit>]]\tsend MUME client identification"),
    C("if",         cmd_if,
      "(<expr>) <command1> [; #else <command2>]\t"
      "if <expr> is true execute <command1>,"
      " otherwise execute <command2>"),
    C("in",         cmd_in,
      "[<label> [(<delay>) [<command>]]]\tdelete/list/define delayed labels"),
    C("init",       cmd_init,
      "[=[<command>]]\tdefine command to execute on connect to host"),
    C("isprompt",   cmd_isprompt,
      "[{<number>|(<expr>)}]\trecognize a prompt as such"),
    C("key",        cmd_key,
      "<name>\texecute the <name> key binding"),
    C("keyedit",    cmd_keyedit,
      "<function>\trun a line-editing function"),
    C("load",       cmd_load,
      "[<filename>]\tload powwow settings from file"),
    C("map",        cmd_map,
      "[-[<number>]|<walk-sequence>]\tshow/clear/edit (auto)map"),
    C("mark",       cmd_mark,
      "[<pattern>[=[<attribute>]]]\tdelete/list/define markers"),
#ifdef HAVE_LIBDL
    C("module",     cmd_module,
      "[<module-name>]\tload shared library extension"),
#endif
    C("movie",      cmd_movie,
      "[<filename>]\tbegin/end of movie record to file"),
    C("net",        cmd_net,
      "\tprint amount of data received from/sent to host"),
    C("nice",       cmd_nice,
      "[{<number>|(<expr>)} [<command>]]\tset/show priority of new"
      " actions/marks"),
    C("option",     cmd_option,
      "[[+|-|=]<option>|list]...\tlist or view various options, or set"
      " <option>=<command>"),
    C("prefix",     cmd_prefix,
      "[<string>]\tprefix all lines with string"),
    C("",           cmd_eval,
      "(<expr>)\tevaluate expression, trashing result"),
    C("print",      cmd_print,
      "[<|!][<text>|(<expr>)]\t"
      "print text/result on screen, appending a \\n"
      "\n"
      "if no argument, prints value of variable $0"),
    C("prompt",     cmd_prompt,
      "[[<|=|>|%][+|-]<label>] [{<pattern>|(<expr>)}=[<command>]]\t"
      "delete/list/define actions on prompts"),
    C("put",        cmd_put,
      "{<text>|(<expr>)}\tput text/result of expression in history"),
    C("qui",        cmd_qui,
      "\tdo nothing"),
    C("quit",       cmd_quit,
      "\tquit powwow"),
    C("quote",      cmd_quote,
      "[on|off]\ttoggle verbatim-flag on/off"),
    C("rawsend",    cmd_rawsend,
      "{<text>|(<expr>)}\tsend raw data to the MUD"),
    C("rawprint",   cmd_rawprint,
      "{<text>|(<expr>)}\tsend raw data to the screen"),
    C("rebind",     cmd_rebind,
      "<key> [<sequence>]\tchange sequence of a key binding"),
    C("rebindall",  cmd_rebindall,
      "[--every]\trebind most key bindings, or every one"),
    C("record",     cmd_record,
      "[<filename>]\tbegin/end of record to file"),
    C("request",    cmd_request,
      "[editor][all]\tsend various identification strings"),
    C("reset",      cmd_reset,
      "{all|<list-name>|bind [<key>|--missing]}\tclear the whole defined"
      " list and reload default, reset one key, or add the default keys"
      " missing"),
    C("retrace",    cmd_retrace,
      "[<number>]\tretrace the last number steps"),
    C("save",       cmd_save,
      "[<filename>]\tsave powwow settings to file"),
    C("secret",     cmd_secret,
      "[add|delete [<number>]|=<hash>]\tlist, add or delete secrets kept"
      " out of history"),
    C("send",       cmd_send,
      "[<|!]{<text>|(<expr>)}\teval expression, sending result to the MUD"),
    C("setvar",     cmd_setvar,
      "<name>[={<number>|(<expr>)|default}]\tset/show internal limits"
      " and variables"),
    C("snoop",      cmd_snoop,
      "<session-id>\ttoggle output display for connections"),
    C("spawn",      cmd_spawn,
      "<session-id> <command>\ttalk with a shell command"),
    C("speedwalk",  cmd_speedwalk,
      "[<walk-sequence>]\texecute a speedwalk sequence explicitly"),
    C("stop",       cmd_stop,
      "\tremove all delayed commands from active list"),
    C("substitute", cmd_substitute,
      "[<pattern>[=[<text>]]]\tdelete/list/define substitutions"),
    C("time",       cmd_time,
      "\tprint current time and date"),
    C("var",        cmd_var,
      "<variable>[=[[<|!]{<text>|(<expr>)}]]\twrite result into the variable"),
    C("ver",        cmd_ver,
      "[-v]\tshow the version, or also credits and options"),
    C("while",      cmd_while,
      "(<expr>) <command>\twhile <expr> is true execute <command>"),
    C("write",      cmd_write,
      "[>|!](<expr>;<filename>)\twrite the result of <expr> to <filename>"),
    C("zap",        cmd_zap,
      "<session-id>\tclose a connection"),
    { 0 }
};

static const char *cmd_sort_name(cmdstruct *cmd)
{
    return cmd->sortname == NULL ? cmd->name : cmd->sortname;
}

/* Adds a cmd to commands (inserts the ptr in the list, DO NOT FREE IT) */
void cmd_add_command(cmdstruct *cmd)
{
    /*
     * make sure it doesn't override another commmand
     * this is important not just because it'd be irritating,
     * but if a module defined the command in the global static
     * space, it would create an infinite loop because the -> next
     * ptr would point at itself
     *
     * doing it up front because based on the sortname, we may never see
     * the dup item if we do it at sort time
     */
    for (cmdstruct *c = commands; c != NULL; c = c->next) {
        if (strcmp(cmd->name, c->name) == 0) {
            message_printf("#error: %s is already defined\n", c->name);
            return;
        }
    }


    /* catch insertion to head of list */
    if (commands == NULL) {
        commands = cmd;
        cmd->next = NULL;
        return;
    }

    if (strcmp(cmd_sort_name(commands), cmd_sort_name(cmd)) > 0) {
        /* this is lower in sort than every item, so
         * make it the head of the list */
        cmd->next = commands;
        commands = cmd;
        return;
    }

    for (cmdstruct *c = commands; c != NULL; c = c->next) {
        if (strcmp(cmd_sort_name(cmd), cmd_sort_name(c)) >= 0) {
            /* Need second check to handle empty string case */
            if (c->next == NULL
                || strcmp(cmd_sort_name(cmd), cmd_sort_name(c->next)) <= 0) {
                /* insert after this one, it is greater than this
                 * entry but less than the next */
                cmd->next = c->next;
                c->next = cmd;
                return;
            }
        }
    }

    message_printf("#cannot insert the command\n");
}

/* Init the command listing, called from main */
void initialize_cmd(void)
{
    for (int i = 0; default_commands[i].name != NULL; ++i)
        cmd_add_command(&default_commands[i]);
}

#ifdef HAVE_LIBDL
static void cmd_module(char *arg)
{
    arg = skipspace(arg);

    static const char *const prefixes[] = {
        PLUGIN_DIR,
        ".",
        "/lib/powwow",
        "/usr/lib/powwow",
        "/usr/local/lib/powwow",
    };
    char libname[1024];

    /*
     * use the first of the directories that has <arg>.so; if none has it,
     * dlopen() below reports why the one in the last directory cannot be
     * loaded
     */
    for (size_t pindex = 0; pindex < sizeof(prefixes) / sizeof(*prefixes);
         ++pindex) {
        /* only <arg>.so: a file named <arg>, such as in the current
         * directory, is probably not a library */
        struct stat junk;
        snprintf(libname, 1024, "%s/%s.so", prefixes[pindex], arg);
        if (stat(libname, &junk) == 0) {
            break;
        }
    }

    void *lib = dlopen(libname, RTLD_GLOBAL | RTLD_LAZY);
    if (lib == NULL) {
        wrap_printf("#module error: %s", dlerror());
        return;
    } else {
        wrap_printf("#module loaded %s", libname);
    }

    void (*func)(void) = dlsym(lib, "powwow_init");
    if (func != NULL) {
        (*func)();
    } else {
        wrap_printf("#module error: %s", dlerror());
    }
}
#endif

static void cmd_group(char *arg)
{
    arg = skipspace(arg);

    if (*arg != '\0') {
        char *group = arg;
        arg = first_regular(group, ' ');
        *arg = '\0';
        arg = strip_end(skipspace(arg + 1));

        bool active;
        if (strcmp(arg, "on") == 0) {
            active = true;
        } else if (strcmp(arg, "off") == 0) {
            active = false;
        } else if (strcmp(arg, "list") == 0) {
            show_group(group);
            return;
        } else {
            message_printf("#unknown group command, use off/on/list\n");
            return;
        }

        for (aliasnode *p = sortedaliases; p != NULL; p = p->snext) {
            if (p->group != NULL && strcmp(p->group, group) == 0) {
                p->active = active;
            }
        }

        for (actionnode *a = actions; a != NULL; a = a->next) {
            if (a->group != NULL && strcmp(a->group, group) == 0) {
                a->active = active;
            }
        }
    } else {
        message_printf("#group name required\n");
    }
}

static void cmd_groupdelim(char *arg)
{
    if (*arg != 0) {
        free(group_delim);
        group_delim = xstrdup(arg);
    }
}

/* how the name of a help entry matches the words given to #help */
enum help_match {
    HELP_EXACT,                 /* the same words */
    HELP_WORDS,                 /* as many words, each an abbreviation */
    HELP_MORE_WORDS             /* those words, and maybe more after them */
};

/*
 * does the name 'name' of a help entry, which ends at a newline or '\0',
 * match the words of 'arg', separated by single spaces, as 'match' says?
 */
static bool help_name_matches(const char *name, const char *arg,
                              enum help_match match)
{
    for (;;) {
        size_t name_len = strcspn(name, " \n");
        size_t arg_len = strcspn(arg, " ");
        if (arg_len > name_len || strncmp(name, arg, arg_len) != 0
            || (match == HELP_EXACT && arg_len != name_len))
            return false;
        name += name_len;
        arg += arg_len;
        bool name_ends = *name != ' ';
        if (*arg == '\0')
            return name_ends || match == HELP_MORE_WORDS;
        if (name_ends)
            return false;
        ++name;
        ++arg;
    }
}

/*
 * find the help entry for 'arg', words separated by single spaces, leaving
 * its first line in 'line': one with the same name, or else the first that
 * 'arg' abbreviates, preferring those with as many words
 */
static bool find_help_entry(FILE *f, char *line, int size, const char *arg)
{
    for (enum help_match match = HELP_EXACT; match <= HELP_MORE_WORDS;
         ++match) {
        rewind(f);
        while (utf8_fgets(line, size, f) != NULL) {
            if (line[0] == '@' && help_name_matches(line + 1, arg, match))
                return true;
        }
    }
    return false;
}

/* column where the descriptions in the list of commands start */
enum { HELP_COLUMN = 32 };

/*
 * write the line(s) for 'c' in the list of commands to 'dst', and
 * return the end of what was written. A tab in the help text separates
 * the arguments from the description, which starts at HELP_COLUMN and is
 * wrapped there to wrap_width(); a newline in it starts a new line.
 */
static char *format_command_help(char *dst, const cmdstruct *c)
{
    const char *tab = strchr(c->help, '\t');

    if (tab == NULL) {
        sprintf(dst, "#%s %s\n", c->name, c->help);
        return dst + strlen(dst);
    }

    /* a command named by punctuation, as #!, needs no space: #!ls */
    int args_len = (int)(tab - c->help);
    unsigned char first = c->name[0];
    bool punct = (first <= ASCII_MAX && ispunct(first) && c->name[1] == '\0');
    bool space = args_len > 0 && !punct;
    sprintf(dst, "#%s%s%.*s", c->name, space ? " " : "", args_len,
            c->help);
    size_t col = strlen(dst);
    dst += col;
    if (col >= HELP_COLUMN) {
        *dst++ = '\n';
        col = 0;
    }
    size_t width = wrap_width();
    for (const char *p = tab + 1; *p != '\0'; ) {
        if (*p == '\n') {
            *dst++ = *p++;
            col = 0;
            continue;
        }
        /* the spaces before a word, then the word */
        size_t spaces = strspn(p, " ");
        const char *word = p + spaces;
        size_t len = strcspn(word, " \n");
        if (col > HELP_COLUMN && col + spaces + len > width) {
            *dst++ = '\n';
            col = 0;
        } else if (col >= HELP_COLUMN) {
            memcpy(dst, p, spaces);
            dst += spaces;
            col += spaces;
        }
        for (; col < HELP_COLUMN; ++col)
            *dst++ = ' ';
        memcpy(dst, word, len);
        dst += len;
        col += len;
        p = word + len;
    }
    *dst++ = '\n';
    *dst = '\0';
    return dst;
}

/*
 * write the typographic quotes of the UTF-8 'text', U+2018 to U+201F, as '
 * and ", in place, as the screen shows them where the locale is not UTF-8
 */
static void plain_quotes(char *text)
{
    char *out = text;
    const unsigned char *in = (const unsigned char *)text;
    while (*in != '\0') {
        if (in[0] == 0xe2 && in[1] == 0x80 && in[2] >= 0x98 && in[2] <= 0x9f) {
            *out++ = in[2] <= 0x9b ? '\'' : '"';
            in += 3;
        } else {
            *out++ = (char)*in++;
        }
    }
    *out = '\0';
}

/*
 * show 'text', whose first line is its title, with the pager, or on
 * the screen if 'use_pager' is false; this frees 'text'
 */
static void show_help_text(char *text, bool use_pager)
{
    if (use_pager) {
        /* the pager gets the text as UTF-8, which only some locales are */
        if (!tty_locale_utf8())
            plain_quotes(text);
        message_edit(NULL, text, strlen(text), true, true);
        return;
    }
    const char *body = strchr(text, '\n');
    message_printf("%s", body != NULL ? body + 1 : text);
    free(text);
}

/* the width of the line of dashes in COPYING */
#define RULE_WIDTH 79

/*
 * append the file 'path' to the 'len' bytes of '*text', if 'sep' after a
 * line of RULE_WIDTH dashes between empty lines, ending it with '\0';
 * return false, and leave '*text' as it was, if it cannot be read
 */
static bool append_file(char **text, size_t *len, const char *path,
                        bool sep)
{
    FILE *f = fopen(path, "r");
    struct stat st;
    if (f == NULL || fstat(fileno(f), &st) < 0) {
        if (f != NULL)
            fclose(f);
        return false;
    }
    char rule[RULE_WIDTH + 4] = "\n";
    memset(rule + 1, '-', RULE_WIDTH);
    strcpy(rule + 1 + RULE_WIDTH, "\n\n");
    size_t gap = sep ? strlen(rule) : 0;
    char *new_text = xrealloc(*text, *len + gap + st.st_size + 1);
    *text = new_text;
    memcpy(new_text + *len, rule, gap);
    size_t got = fread(new_text + *len + gap, 1, st.st_size, f);
    bool ok = ferror(f) == 0;
    fclose(f);
    if (ok)
        *len += gap + got;
    new_text[*len] = '\0';
    return ok;
}

/*
 * the file 'name' in the directory of the file 'path', in 'buf' of
 * BUFSIZE bytes
 */
static const char *file_beside(char *buf, const char *path,
                               const char *name)
{
    const char *slash = strrchr(path, '/');
    int dir_len = slash != NULL ? (int)(slash - path) + 1 : 0;
    snprintf(buf, BUFSIZE, "%.*s%s", dir_len, path, name);
    return buf;
}

/*
 * show the license of powwow, with a title as the help texts have, and
 * then the licenses of what comes with it: those that LICENSES.txt
 * beside COPYING lists, if there is one, and that of the Unicode data of
 * the names, with a line of dashes between them
 */
static void show_copyright(bool use_pager)
{
    static const char title[] = "Help on 'copyright'\n";
    size_t len = sizeof title - 1;
    char *text = xstrdup(title);
    if (!append_file(&text, &len, copyfile, false)) {
        wrap_printf("#cannot read "
                    LQUOTE "%s" RQUOTE ": %s", copyfile, strerror(errno));
        free(text);
        return;
    }
    char path[BUFSIZE];
    append_file(&text, &len, file_beside(path, copyfile, "LICENSES.txt"),
                true);
    append_file(&text, &len,
                file_beside(path, namesfile, "unicode-license.txt"), true);
    show_help_text(text, use_pager);
}

/*
 * in Windows mode, write each ‘$NAME’ of an environment variable in the
 * line 'line' of the help file, of BUFSIZE bytes, as ‘%NAME%’, as cmd
 * writes it; the line stays as it is if that would not fit
 */
static void windows_help_line(char *line)
{
    static const char start[] = LQUOTE "$";
    if (!windows_mode || strstr(line, start) == NULL)
        return;
    char buf[BUFSIZE];
    size_t n = 0;
    for (const char *p = line; *p != '\0';) {
        const char *name = p + sizeof start - 1;
        size_t len = 0;
        if (strncmp(p, start, sizeof start - 1) == 0) {
            while (isupper((unsigned char)name[len]) || name[len] == '_'
                   || (len > 0 && isdigit((unsigned char)name[len])))
                ++len;
            if (strncmp(name + len, RQUOTE, strlen(RQUOTE)) != 0)
                len = 0;
        }
        if (len > 0) {
            if (n + strlen(LQUOTE) + len + 2 >= sizeof buf)
                return;
            n += sprintf(buf + n, LQUOTE "%%%.*s%%", (int)len, name);
            p = name + len;
        } else {
            if (n + 1 >= sizeof buf)
                return;
            buf[n++] = *p++;
        }
    }
    buf[n] = '\0';
    strcpy(line, buf);
}

static void cmd_help(char *arg)
{
    arg = skipspace(arg);
    bool use_pager = true;
    size_t flag_len = strcspn(arg, " \t");
    if ((flag_len == 2 && strncmp(arg, "-P", 2) == 0)
        || (flag_len == 10 && strncmp(arg, "--no-pager", 10) == 0)) {
        use_pager = false;
        arg = skipspace(arg + flag_len);
    }
    squeeze_spaces(arg);
    strip_end(arg);
    if (*arg == '#') ++arg;
    if (*arg == '&') {
        char *param;
        int function = lookup_edit_name(arg, &param);
        if (function != 0 && param == NULL)
            show_edit_function(function);
        else
            wrap_printf("#no such editing function: \"%s\"", arg);
        return;
    }
    if (*arg == '\0') {
        int size = 25;
        for (cmdstruct *c = commands; c != NULL; c = c->next) {
            size += strlen(c->name) + strlen(c->help) + 5;
            /* a line can start at each space or newline */
            for (const char *p = c->help; *p != '\0'; ++p) {
                if (*p == ' ' || *p == '\n')
                    size += HELP_COLUMN + 1;
            }
            size += HELP_COLUMN + 1;
        }

        char *text = xmalloc(size);
        char *tmp = text;

        /* do not use the return value of sprintf(), almost every OS returns
         * a different thing */
        sprintf(tmp, "#help\n#commands available:\n");
        tmp += strlen(tmp);

        for (cmdstruct *c = commands; c != NULL; c = c->next)
            tmp = format_command_help(tmp, c);

        show_help_text(text, use_pager);
        return;
    }

    if (strncmp(arg, "copyright", strlen(arg)) == 0) {
        show_copyright(use_pager);
        return;
    }

    /* !copyright */

    FILE *f = fopen(helpfile, "r");
    if (f == NULL) {
        wrap_printf("#cannot open help file "
                    LQUOTE "%s" RQUOTE ": %s", helpfile,
                    strerror(errno));
        return;
    }

    char line[BUFSIZE];
    if (!find_help_entry(f, line, BUFSIZE, arg)) {
        wrap_printf("#no entry for \"%s\" in the help file", arg);
        fclose(f);
        return;
    }

    int size = BUFSIZE + 32;
    char *text = xmalloc(size);

    /* the first line becomes $TITLE */
    char *tmp = strchr(line, '\n');
    if (tmp != NULL) *tmp = '\0';
    int i = sprintf(text, "Help on '%s'\n", line + 1);

    /* allow multiple commands to share the same help */
    while (utf8_fgets(line, BUFSIZE, f) != NULL && line[0] == '@') ;

    do {
        windows_help_line(line);
        int len = strlen(line);
        if (len >= size - i) {
            /* Not enough space in current buffer */

            size += BUFSIZE;
            text = xrealloc(text, size);
        }
        memcpy(text + i, line, len);
        i += len;
    } while (utf8_fgets(line, BUFSIZE, f) != NULL && line[0] != '@');

    fclose(f);
    text[i] = '\0'; /* safe, there is space */
    show_help_text(text, use_pager);
}

static void cmd_clear(char *arg)
{
    if (line_status == 0) {
        clear_input_line(opt_compact);
        if (!opt_compact)
            prompt_newline();
        status(1);
    }
}

/*
 * the shell of #!, as for editor_command(): #option shell, or
 * POWWOWSHELL, with 'from' set to NULL or "POWWOWSHELL"; else in Windows
 * mode powwow-cmd, which the installer for Windows has to run the
 * commands with cmd, if it is found, with 'from' set to ""; NULL for
 * none, as /bin/sh runs the commands then
 */
static const char *shell_choice(const char **from)
{
    *from = NULL;
    if (opt_shell != NULL)
        return opt_shell;
    *from = "POWWOWSHELL";
    const char *shell = getenv("POWWOWSHELL");
    if (shell == NULL && windows_mode && in_path("powwow-cmd")) {
        *from = "";
        shell = "powwow-cmd";
    }
    return shell;
}

/*
 * the command for /bin/sh that #!, the ! of #var and others, and in
 * Windows mode the editor and the pager, run 'arg' with, followed by
 * 'file' in double quotes unless it is NULL: that line itself, or, if
 * POWWOWSHELL is set, such as to "zsh -c", that shell with the line as its
 * last argument, to be freed.  In Windows mode, where that shell is cmd,
 * a \\ in double quotes in 'arg' is a \, as it is for sh, so that a
 * Windows path in double quotes is written as a powwow string
 */
char *shell_command(const char *arg, const char *file)
{
    config_refresh(true);
    const char *from;
    const char *shell = shell_choice(&from);
    bool has_shell = shell != NULL && *shell != '\0';

    char *line = xmalloc(strlen(arg) + (file != NULL ? strlen(file) + 3 : 0)
                         + 1);
    char *l = line;
    bool quoted = false;
    for (const char *p = arg; *p != '\0'; ++p) {
        if (*p == '"')
            quoted = !quoted;
        else if (windows_mode && has_shell && quoted && p[0] == '\\'
                 && p[1] == '\\')
            ++p;
        *l++ = *p;
    }
    if (file != NULL)
        l += sprintf(l, " \"%s\"", file);
    *l = '\0';
    if (!has_shell)
        return line;

    /* exec $POWWOWSHELL 'line', with each ' of 'line' as '\'' */
    static const char quote[] = "'\\''";
    size_t len = strlen("exec  ''") + strlen(shell);
    for (const char *p = line; *p != '\0'; ++p)
        len += *p == '\'' ? sizeof quote - 1 : 1;
    char *command = xmalloc(len + 1);
    char *q = command + sprintf(command, "exec %s '", shell);
    for (const char *p = line; *p != '\0'; ++p) {
        if (*p == '\'') {
            memcpy(q, quote, sizeof quote - 1);
            q += sizeof quote - 1;
        } else {
            *q++ = *p;
        }
    }
    strcpy(q, "'");
    free(line);
    return command;
}

/*
 * popen() the command 'command', as #! runs it: with #option shell or
 * POWWOWSHELL if set; NULL on errors
 */
static FILE *shell_popen(const char *command, const char *mode)
{
    char *line = shell_command(command, NULL);
    FILE *fp = popen(line, mode);
    free(line);
    return fp;
}

#ifdef USE_SHELL
static void cmd_shell(char *arg)
{
    if (*arg == '\0') {
        if (opt_info) {
            message_printf("#that's easy\n");
        }
    } else {
        char *command = shell_command(arg, NULL);
        tty_quit();
        int wstatus = system(command);
        free(command);
        tty_start();
        col0 = 0;
        line0 = lines - 1;
        tty_gotoxy(col0, line0);
        tty_puts(tty_clreoln);

        if (wstatus == -1) {
            errmsg("cannot run the shell");
        } else if (WIFSIGNALED(wstatus) && WTERMSIG(wstatus) == SIGINT) {
            /* stop a loop, as shells do */
            message_printf("#interrupted\n");
            error = USER_BREAK;
        }
    }
}
#endif

static void cmd_alias(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0')
        show_aliases();
    else
        parse_alias(arg);
}

static void cmd_action(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0')
        show_actions();
    else
        parse_action(arg, false);
}

static void cmd_prompt(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0')
        show_prompts();
    else
        parse_action(arg, true);
}

static void cmd_beep(char *arg)
{
    tty_putc(ASCII_BEL);
}

/*
 * create/list/edit/delete bindings
 */
static void cmd_bind(char *arg)
{
    arg = skipspace(arg);
    if (strchr(arg, '=') == NULL)
        strip_end(arg);         /* not in the command bound */
    if (*arg == '\0')
        show_binds(false);
    else if (strcmp(arg, "edit") == 0)
        show_binds(true);
    else if (strcmp(arg, "functions") == 0)
        show_edit_functions();
    else
        parse_bind(arg);
}

static void cmd_delim(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0') {
        wrap_printf("#delim: \"%s\" (%s)", delim_name[delim_mode], DELIM);
        return;
    }

    char buf[BUFSIZE];
    arg = split_first_word(buf, BUFSIZE, arg);
    int n = 0;
    while (n < DELIM_MODES && strncmp(delim_name[n], buf, strlen(buf)) != 0)
        ++n;

    if (n >= DELIM_MODES) {
        message_printf("#delim [normal|program|{custom <chars>}\n");
        return;
    }

    if (n == DELIM_CUSTOM) {
        if (strchr(arg, ' ') == NULL) {
            my_strncpy(buf + 1, arg, BUFSIZE - 2);
            *buf = ' ';                         /* force ' ' in the delims */
            arg = buf;
        }
        unescape(arg);
        set_custom_delimeters(arg);
    } else
        delim_mode = n;
}

static void cmd_do(char *arg)
{
    arg = skipspace(arg);
    if (*arg != '(') {
        message_printf("#do: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    ++arg;

    long result;
    enum eval_type type = evall(&result, &arg);
    if (real_error()) return;

    if (type != EVAL_TYPE_NUM) {
        message_printf("#do: ");
        error = NO_NUM_VALUE_ERROR;
        print_error(error);
        return;
    }

    if (*arg == ')') {          /* skip the ')' */
        if (*++arg == ' ')
            ++arg;
    } else {
        message_printf("#do: ");
        error = MISSING_PAREN_ERROR;
        print_error(error);
        return;
    }

    if (result >= 0)
        while (error == NO_ERROR && result-- != 0)
            parse_instruction(arg, true, false, true);
    else {
        message_printf("#do: bogus repeat count \"%ld\"\n", result);
    }
}

/* print #hilite input or messages as it is now, as #hilite takes it */
static void show_hilite(bool messages)
{
    const struct hilite *h = messages ? &message_hilite : &input_hilite;
    char buf[BUFSIZE];
    attr_format(hilite_attr(h), buf, sizeof buf);
    message_printf("#hilite %s %s%s\n", messages ? "messages" : "input",
                   buf, h->own ? "" : " (user-wide default)");
}

static void cmd_hilite(char *arg)
{
    arg = skipspace(arg);
    size_t len = strcspn(arg, " ");
    bool messages = false;
    bool kind = true;
    if (len == 8 && strncmp(arg, "messages", 8) == 0) {
        messages = true;
        arg = skipspace(arg + len);
    } else if (len == 5 && strncmp(arg, "input", 5) == 0) {
        arg = skipspace(arg + len);
    } else {
        kind = false;
    }

    len = strlen(arg);
    while (len > 0 && arg[len - 1] == ' ')
        --len;
    /* without an attribute, only show it, or both */
    if (len == 0) {
        if (kind) {
            show_hilite(messages);
        } else {
            show_hilite(false);
            show_hilite(true);
        }
        return;
    }
    /* without input or messages, off, none and default are for both */
    if (!kind && ((len == 3 && strncmp(arg, "off", 3) == 0)
                  || (len == 4 && strncmp(arg, "none", 4) == 0)
                  || (len == 7 && strncmp(arg, "default", 7) == 0))) {
        char both[sizeof "messages default"];
        snprintf(both, sizeof both, "input %.*s", (int)len, arg);
        cmd_hilite(both);
        snprintf(both, sizeof both, "messages %.*s", (int)len, arg);
        cmd_hilite(both);
        return;
    }

    /* the user-wide one in the user-wide settings file, else the MUD's
     * own, which "default" drops */
    struct hilite *h = messages ? &message_hilite : &input_hilite;
    struct attr attr;
    char why[BUFSIZE];
    /* off is none */
    const char *text = len == 3 && strncmp(arg, "off", 3) == 0 ? "none" : arg;
    if (len == 7 && strncmp(arg, "default", 7) == 0) {
        if (reading_config)
            h->user = h->def;
        else
            h->own = false;
    } else if (attr_parse_why(text, &attr, why, sizeof(why))) {
        if (reading_config) {
            h->user = attr;
        } else {
            h->mud = attr;
            h->own = true;
        }
    } else {
        wrap_printf("#hilite: %s", why);
        if (opt_info) {
            message_printf("#syntax: #hilite [input|messages]"
                           " [<attribute>|off|default]\n");
            show_attr_syntax();
        }
        return;
    }
    hilite_update();

    if (!opt_info)
        return;
    const char *user = h->own ? "" : " (user-wide default)";
    if (messages) {
        message_printf("#message highlighting is now %s%s\n",
                       attr_is_none(hilite_attr(h)) ? "off" : "on", user);
    } else {
        /* "on" in the input attribute, and then the message one again */
        wrap_printf("#input highlighting is now %s%so%s%s%s%s", msgattrend,
                    edattrbeg, attr_is_none(hilite_attr(h)) ? "ff" : "n",
                    edattrend, msgattrbeg, user);
    }
}

/* the escape sequences of the attributes of #hilite, as they are now */
void hilite_update(void)
{
    attr_string(hilite_attr(&message_hilite), msgattrbeg, msgattrend);
    const struct attr *attr = hilite_attr(&input_hilite);
    attr_string(attr, edattrbeg, edattrend);
    edattrbg = ((attr->flags & (ATTR_INVERSE | ATTR_BLINK)) != 0
                || attr->bg.kind != COLOR_NONE);
}

static void cmd_history(char *arg)
{
    arg = skipspace(arg);

    if (history_done >= MAX_HIST) {
        error = HISTORY_RECURSION_ERROR;
        print_error(error);
        return;
    }
    ++history_done;

    int num = 0;
    if (*arg == '(') {
        ++arg;
        long buf;
        num = evall(&buf, &arg);
        if (!real_error() && num != EVAL_TYPE_NUM)
            error = NO_NUM_VALUE_ERROR;
        if (real_error()) {
            message_printf("#history: ");
            error = NO_NUM_VALUE_ERROR;
            print_error(error);
            return;
        }
        num = (int)buf;
    } else
        num = atoi(arg);

    if (num > 0)
        exe_history(num);
    else
        show_history(-num);
}

/*
 * if 'arg' is --utf8 or --latin1, store the charset it selects in *utf8
 * and return true
 */
static bool parse_charset_flag(const char *arg, bool *utf8)
{
    if (strcmp(arg, UTF8_FLAG) == 0)
        *utf8 = true;
    else if (strcmp(arg, LATIN1_FLAG) == 0)
        *utf8 = false;
    else
        return false;
    return true;
}

static void cmd_host(char *arg)
{
    arg = skipspace(arg);
    if (*arg != '\0') {
        char hostname[BUFSIZE];
        arg = split_first_word(hostname, BUFSIZE, arg);
        if (*arg != '\0') {
            char buf[BUFSIZE];
            arg = split_first_word(buf, BUFSIZE, arg);
            int port = atoi(buf);
            struct tls_options tlsopt = { .use_tls = default_tls };
            bool utf8 = default_utf8;
            while (*(arg = skipspace(arg)) != '\0') {
                arg = split_first_word(buf, BUFSIZE, arg);
                if (parse_charset_flag(buf, &utf8))
                    continue;
                if (strcmp(buf, NO_TLS_FLAG) == 0) {
                    tlsopt = (struct tls_options){ .use_tls = false };
                    continue;
                }
                struct tls_options t = { .use_tls = false };
                const char *targ = buf;
                if (!parse_tls_flag(&t, &targ, true) || !t.use_tls)
                    goto fail;
                tlsopt = t;
            }

            my_strncpy(hostinfo.name, hostname, BUFSIZE - 1);
            hostinfo.port = port;
            hostinfo.tlsopt = tlsopt;
            hostinfo.utf8 = utf8;

            if (opt_info)
                wrap_printf("#host set to: %s %d%s%s", hostinfo.name,
                            hostinfo.port, tlsopt_str(&hostinfo.tlsopt),
                            charset_flag_str(utf8));
            return;
        }
    } else if (*hostinfo.name != '\0') {
        fmt_next_edit("#host %s %d%s%s",
                      hostinfo.name, hostinfo.port,
                      tlsopt_str(&hostinfo.tlsopt),
                      charset_flag_str(hostinfo.utf8));
        return;
    }

 fail:
    error = NOT_SUPPORTED_ERROR;
    message_printf("#syntax: #host <host> <port> [--tls[=<options>]|"
                   NO_TLS_FLAG "] [" UTF8_FLAG "|" LATIN1_FLAG "]\n");
}

static void cmd_request(char *arg)
{
    if (current_connection == NULL) {
        message_printf("#not connected to a MUD\n");
        return;
    }
    while (*(arg = skipspace(arg)) != '\0') {
        char buf[256];
        arg = split_first_word(buf, 256, arg);
        if (*buf != '\0') {
            bool all = (strcmp(buf, "all") == 0);
            int len = strlen(buf);
            if (all || strncmp(buf, "editor", len) == 0) {
                mpi_identify(current_connection);
                if (opt_info) {
                    message_printf("#request editor\n");
                }
            }
        }
    }

}

static void cmd_identify(char *arg)
{
    edit_start[0] = '\0';
    edit_end[0] = '\0';
    if (*arg != '\0') {
        char *p = strchr(arg, ' ');
        if (p != NULL) {
            *(p++) = '\0';
            my_strncpy(edit_end, p, BUFSIZE - 1);
        }
        my_strncpy(edit_start, arg, BUFSIZE - 1);
    }
    char request[] = "editor";
    cmd_request(request);
}

static void cmd_in(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0') {
        show_delays();
        return;
    }

    char *name = arg;
    arg = first_regular(name, ' ');
    if (*arg != '\0')
        *arg++ = 0;

    unescape(name);

    delaynode **p = lookup_delay(name, false);
    if (*p == NULL)  p = lookup_delay(name, true);

    if (*arg == '\0' && *p == NULL) {
        wrap_printf("#unknown delay label, cannot show: \"%s\"", name);
        return;
    }
    if (*arg == '\0') {
        show_delaynode(*p, 1);
        return;
    }
    if (*arg != '(') {
        message_printf("#in: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    ++arg;    /* skip the '(' */

    long buf;
    enum eval_type type = evall(&buf, &arg);
    if (!real_error()) {
        if (type != EVAL_TYPE_NUM)
            error = NO_NUM_VALUE_ERROR;
        else if (*arg != ')')
            error = MISSING_PAREN_ERROR;
    }
    if (real_error()) {
        message_printf("#in: ");
        print_error(error);
        return;
    }

    arg = skipspace(arg + 1);
    long millisec = buf;
    if (*p != NULL && millisec != 0)
        change_delaynode(p, arg, millisec);
    else if (*p == NULL && millisec != 0) {
        if (*arg != '\0')
            new_delaynode(name, arg, millisec);
        else {
            wrap_printf("#cannot create delay label without a command");
        }
    } else if (*p != NULL && millisec == 0) {
        if (opt_info) {
            message_printf("#deleting delay label: %s %s\n", name,
                           (*p)->command);
        }
        delete_delaynode(p);
    } else {
        wrap_printf("#unknown delay label, cannot delete: \"%s\"", name);
    }
}

static void cmd_at(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0') {
        show_delays();
        return;
    }

    char *name = arg;
    arg = first_regular(name, ' ');
    if (*arg != '\0')
        *arg++ = 0;

    unescape(name);

    delaynode **p = lookup_delay(name, false);
    if (*p == NULL)  p = lookup_delay(name, true);

    if (*arg == '\0' && *p == NULL) {
        wrap_printf("#unknown delay label, cannot show: \"%s\"", name);
        return;
    }
    if (*arg == '\0') {
        show_delaynode(*p, 2);
        return;
    }
    if (*arg != '(') {
        message_printf("#in: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    ++arg;    /* skip the '(' */

    ptr *pbuf = NULL;
    evalp(&pbuf, &arg);
    if (real_error()) {
        print_error(error);
        ptrdel(&pbuf);
        return;
    }
    char *buf = NULL;
    int hour = -1, minute = -1, second = -1;
    if (pbuf != NULL) {
        /* convert time-string into hour, minute, second */
        buf = skipspace(ptrdata(pbuf));
        if (*buf == '\0' || !isdigit((unsigned char)*buf)) {
            message_printf("#at: ");
            error = NO_NUM_VALUE_ERROR;
            print_error(error);
            ptrdel(&pbuf);
            return;
        }
        int num = atoi(buf);
        second = num % 100;
        num /= 100;
        minute = num % 100;
        hour = num / 100;
    }
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59
        || second < 0 || second > 59) {

        wrap_printf("#at: #error: invalid time \"%s\"",
                    pbuf != NULL && buf != NULL ? buf : "");
        error = OUT_RANGE_ERROR;
        ptrdel(&pbuf);
        return;
    }
    ptrdel(&pbuf);

    if (*arg == ')') {        /* skip the ')' */
        if (*++arg == ' ')
            ++arg;
    } else {
        message_printf("#at: ");
        error = MISSING_PAREN_ERROR;
        print_error(error);
        return;
    }

    arg = skipspace(arg);
    update_now();
    struct tm *twhen = localtime(&now.tv_sec);
    /* put current year, month, day in calendar struct */

    /* it is NOT possible to define an #at refering to the past: if you
     * use a time smaller than the current, it refers to tomorrow */
    bool tomorrow = (hour < twhen->tm_hour
                     || (hour == twhen->tm_hour
                         && (minute < twhen->tm_min
                             || (minute == twhen->tm_min
                                 && second <= twhen->tm_sec))));

    long millisec = ((hour - twhen->tm_hour) * 3600
                     + (minute - twhen->tm_min) * 60
                     + second - twhen->tm_sec + (tomorrow ? 24 * 60 * 60 : 0));
    millisec *= mSEC_PER_SEC; /* Comparing time with current calendar,
                               we finally got the delay */
    millisec -= now.tv_usec / uSEC_PER_mSEC;

    if (*p != NULL)
        change_delaynode(p, arg, millisec);
    else if (*arg != '\0')
        new_delaynode(name, arg, millisec);
    else {
        wrap_printf("#cannot create delay label without a command");
    }
}

static void cmd_init(char *arg)
{
    arg = skipspace(arg);

    if (*arg == '=') {
        if (*++arg != '\0') {
            my_strncpy(initstr, arg, BUFSIZE - 1);
            if (opt_info) {
                wrap_printf("#init: %s", initstr);
            }
        } else {
            *initstr = '\0';
            if (opt_info) {
                message_printf("#init cleared\n");
            }
        }
    } else
        fmt_next_edit("#init =%s", initstr);
}

static void cmd_isprompt(char *arg)
{
    if (current_connection == main_connection) {
        arg = skipspace(arg);
        int i;
        if (*arg == '(') {
            ++arg;
            long l;
            i = evall(&l, &arg);
            if (!real_error()) {
                if (i != EVAL_TYPE_NUM)
                  error = NO_NUM_VALUE_ERROR;
                else if (*arg != ')')
                  error = MISSING_PAREN_ERROR;
            }
            if (real_error()) {
                message_printf("#isprompt: ");
                print_error(error);
                return;
            }
            i = (int)l;
        } else
            i = atoi(arg);

        if (i == 0)
            isprompt_len = -1;
        else if (i < 0) {
            if (i > -PARAM_COUNT && *text_var(-i) != NULL) {
                isprompt_len = ptrlen(*text_var(-i));
                ptrtrunc(prompt->str, isprompt_len);
            }
        } else {
            isprompt_len = i;
            ptrtrunc(prompt->str, isprompt_len);
        }
    }
}

static void cmd_key(char *arg)
{
    arg = strip_end(skipspace(arg));
    if (*arg == '\0') {
        message_printf("#syntax: #key <name>\n");
        return;
    }

    keynode *q = *lookup_key(arg);
    if (q != NULL)
        q->funct(q->call_data);
    else {
        wrap_printf("#no such key: \"%s\"", arg);
    }
}

static void cmd_keyedit(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0') {
        message_printf("#syntax: #keyedit <function>\n");
        return;
    }

    char *param;
    int function = lookup_edit_name(arg, &param);
    if (function != 0)
        internal_functions[function].funct(param);
    else {
        wrap_printf("#no such editing function: \"%s\"", arg);
    }
}

static void cmd_map(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0')  /* show map */
        map_show();
    else if (*arg == '-')  /* retrace steps without walking */
        map_retrace(atoi(arg + 1), false);
    else
        map_walk(arg, true, true);
}

static void cmd_retrace(char *arg)
{
    map_retrace(atoi(arg), true);
}

static void cmd_mark(char *arg)
{
    if (*arg == '\0')
        show_marks();
    else
        parse_mark(arg);
}

static void cmd_nice(char *arg)
{
    int nnice = a_nice;
    arg = skipspace(arg);
    if (*arg == '\0') {
        message_printf("#nice: %d\n", a_nice);
        return;
    }
    if (isdigit((unsigned char)*arg)) {
        a_nice = 0;
        while (isdigit((unsigned char)*arg)) {
            a_nice *= 10;
            a_nice += *arg++ - '0';
        }
    } else if (*arg++ == '(') {
        long buf;
        enum eval_type type = evall(&buf, &arg);
        if (!real_error() && type != EVAL_TYPE_NUM)
            error = NO_NUM_VALUE_ERROR;
        else if (!real_error() && *arg++ != ')')
            error = MISSING_PAREN_ERROR;
        if (real_error()) {
            message_printf("#nice: ");
            print_error(error);
            return;
        }
        a_nice = (int)buf;
        if (a_nice < 0)
            a_nice = 0;
    }
    arg = skipspace(arg);
    if (*arg != '\0') {
        parse_instruction(arg, false, false, true);
        a_nice = nnice;
    }
}

static void cmd_prefix(char *arg)
{
    strcpy(prefixstr, arg);
    if (opt_info) {
        message_printf("#prefix %s\n", *arg != '\0' ? "set" : "cleared");
    }
}

static void cmd_quote(char *arg)
{
    arg = strip_end(skipspace(arg));
    if (*arg == '\0')
        verbatim = !verbatim;
    else if (strcmp(arg, "on") == 0)
        verbatim = true;
    else if (strcmp(arg, "off") == 0)
        verbatim = false;
    if (opt_info) {
        message_printf("#%s mode\n", verbatim ? "verbatim" : "normal");
    }
}

/*
 * change the escape sequence of an existing binding
 */
static void cmd_rebind(char *arg)
{
    parse_rebind(arg);
}

static void cmd_rebindall(char *arg)
{
    arg = strip_end(skipspace(arg));
    bool every = strcmp(arg, "--every") == 0;
    if (*arg != '\0' && !every) {
        message_printf("#syntax: #rebindall [--every]\n");
        return;
    }
    for (keynode *kp = keydefs; kp != NULL; kp = kp->next) {
        const char *seq = kp->sequence;
        /* control keys, keys that follow one, such as C-x 8 Ret, and M-
         * with a letter or digit */
        bool trivial = (((unsigned char)seq[0] < ' ' && seq[0] != ASCII_ESC)
                        || (kp->seqlen == 2 && seq[0] == ASCII_ESC
                            && isalnum((unsigned char)seq[1])));
        if (every || !trivial) {
            parse_rebind(kp->name);
            if (error != NO_ERROR)
                break;
        }
    }
}

static void reset_usage(const char *arg)
{
    if (*arg == '\0')
        message_printf("#reset: must specify one of:\n");
    else
        wrap_printf("#reset: unknown list \"%s\", must specify one of:", arg);
    tty_puts(" action, alias, all, at, bind [<key>|--missing], editsuffix,"
             " in, mark, prompt, substitute, var\n");
}

static void cmd_reset(char *arg)
{
    arg = skipspace(arg);
    for (size_t len = strlen(arg); len > 0 && arg[len - 1] == ' '; --len)
        arg[len - 1] = '\0';
    if (*arg == '\0') {
        reset_usage(arg);
        return;
    }
    if (strcmp(arg, "bind --missing") == 0) {
        tty_add_missing_binds();
        return;
    }
    if (strncmp(arg, "bind ", 5) == 0) {
        char name[BUFSIZE];
        split_first_word(name, BUFSIZE, arg + 5);
        reset_bind(name);
        return;
    }
    bool all = (strcmp(arg, "all") == 0);
    if (all || strcmp(arg, "alias") == 0) {
        for (int n = 0; n < MAX_HASH; ++n) {
            while (aliases[n] != NULL)
                delete_aliasnode(&aliases[n]);
        }
        if (!all)
            return;
    }
    if (all || strcmp(arg, "action") == 0) {
        while (actions != NULL)
            delete_actionnode(&actions);
        if (!all)
            return;
    }
    if (all || strcmp(arg, "bind") == 0) {
        while (keydefs != NULL)
            delete_keynode(&keydefs);
        tty_add_initial_binds();
        tty_add_walk_binds();
        if (!all)
            return;
    }
    if (all || strcmp(arg, "editsuffix") == 0) {
        reset_edit_suffixes();
        if (!all)
            return;
    }
    if (all || strcmp(arg, "in") == 0 || strcmp(arg, "at") == 0) {
        while (delays != NULL)
            delete_delaynode(&delays);
        while (dead_delays != NULL)
            delete_delaynode(&dead_delays);
        if (!all)
            return;
    }
    if (all || strcmp(arg, "mark") == 0) {
        while (markers != NULL)
            delete_marknode(&markers);
        if (!all)
            return;
    }
    if (all || strcmp(arg, "prompt") == 0) {
        while (prompts != NULL)
            delete_promptnode(&prompts);
        if (!all)
            return;
    }
    if (all || strcmp(arg, "substitute") == 0) {
        while (substitutions != NULL)
          delete_substnode(&substitutions);
        if (!all)
          return;
    }
    if (all || strcmp(arg, "var") == 0) {
        for (int n = 0; n < MAX_HASH; ++n) {
            while (named_vars[VAR_NUM].buckets[n] != NULL)
                delete_varnode(&named_vars[VAR_NUM].buckets[n], VAR_NUM);
            varnode **first = &named_vars[VAR_TEXT].buckets[n];
            while (*first != NULL) {
                if (is_permanent_variable(*first))
                    first = &(*first)->next;
                else
                    delete_varnode(first, VAR_TEXT);
            }
        }

        for (int n = -GLOBAL_VAR_COUNT; n < 0; ++n) {
            *num_var(n) = 0;
            ptrdel(text_var(n));
        }
        if (!all)
            return;
    }
    if (!all)
        reset_usage(arg);
}

static void cmd_snoop(char *arg)
{
    /* connection names have no spaces; Tab completion adds one after */
    arg = strip_end(skipspace(arg));
    if (*arg == '\0') {
        message_printf("#snoop: which connection?\n");
    } else
        tcp_togglesnoop(arg);
}

static void cmd_stop(char *arg)
{
    if (delays != NULL)
        update_now();

    while (delays != NULL) {
        delaynode *dying = delays;
        delays = dying->next;
        dying->when.tv_sec = now.tv_sec;
        dying->when.tv_usec = now.tv_usec;
        dying->next = dead_delays;
        dead_delays = dying;
    }
    if (opt_info) {
        message_printf("#all delayed labels are now disabled\n");
    }
}

static void cmd_editsuffix(char *arg)
{
    parse_edit_suffix(arg);
}

static void cmd_substitute(char *arg)
{
    if (*arg == '\0')
      show_substitutions();
    else
      parse_substitute(arg);
}

static void cmd_time(char *arg)
{
    update_now();
    struct tm *s = localtime(&now.tv_sec);
    char buf[BUFSIZE];
    strftime(buf, BUFSIZE - 1, "%a,  %d %b %Y  %H:%M:%S", s);
    message_printf("#current time is %s\n", buf);
}

static void cmd_ver(char *arg)
{
    arg = strip_end(skipspace(arg));
    if (*arg == '\0')
        printver(0);
    else if (strcmp(arg, "-v") == 0)
        printver(2);
    else
        message_printf("#syntax: #ver [-v]\n");
}

static void cmd_emulate(char *arg)
{
    char kind;
    long start, end;
    ptr *pbuf = NULL;

    arg = redirect(arg, &pbuf, &kind, "emulate", false, &start, &end);
    if (real_error() || arg == NULL)
        return;

    if (kind != 0) {
        char buf[BUFSIZE];

        FILE *fp = (kind == '!') ? shell_popen(arg, "r") : fopen(arg, "r");
        if (fp == NULL) {
            wrap_printf("#emulate: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            print_error(error);
            ptrdel(&pbuf);
            return;
        }
        status(-1); /* we're pretending we got something from the MUD */
        long i = 1;
        while (error == NO_ERROR && (start == 0 || i <= end)
               && utf8_fgets(buf, BUFSIZE, fp) != NULL)
            if (start == 0 || i++ >= start)
                process_remote_input(buf, strlen(buf));

        if (kind == '!') pclose(fp); else fclose(fp);
    } else {
        status(-1); /* idem */
        /* WARNING: no guarantee there is space! */
        int len = strlen(arg);
        arg[len] = '\n';
        arg[++len] = '\0';
        process_remote_input(arg, len);
    }
    ptrdel(&pbuf);
}

static void cmd_eval(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '(') {
        ++arg;
        evaln(&arg);
        if (*arg != ')') {
            message_printf("#(): ");
            error = MISSING_PAREN_ERROR;
            print_error(error);
        }
    } else {
        message_printf("#(): ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
    }
}

static void cmd_exe(char *arg)
{
    char kind;
    long start, end;
    ptr *pbuf = NULL;

    arg = redirect(arg, &pbuf, &kind, "exe", false, &start, &end);
    if (real_error() || arg == NULL)
        return;

    if (kind != 0) {
        char buf[BUFSIZE];

        FILE *fp = (kind == '!') ? shell_popen(arg, "r") : fopen(arg, "r");
        if (fp == NULL) {
            wrap_printf("#exe: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            ptrdel(&pbuf);
            return;
        }
        long offset = 0;
        long i = 1;
        /* We may go in to a loop if a single function is more than 4k, but
         * if that's the case then maybe you should break it down a little
         * bit :p */
        while (error == NO_ERROR && (start == 0 || i <= end)
               && utf8_fgets(buf + offset, BUFSIZE - offset, fp) != NULL)
            /* If it ends with \\\n then it's a line continuation, so clear
             * the \\\n and do another fgets */
            if (buf[offset + strlen(buf + offset) - 2] == '\\') {
                /* Clear \n prefixed with a literal backslash '\\' */
                char *clear = strstr(buf + offset, "\\\n");
                if (clear != NULL)
                    *clear = '\0';
                offset += strlen(buf + offset);
            } else {
                if (start == 0 || i++ >= start) {
                    buf[strlen(buf) - 1] = '\0';
                    parse_user_input(buf, false);
                    offset = 0;
                }
            }

        if (kind == '!') pclose(fp); else fclose(fp);
    } else
        parse_user_input(arg, false);
    ptrdel(&pbuf);
}

static void cmd_print(char *arg)
{
    clear_input_line(opt_compact);

    if (*arg == '\0') {
        smart_print(*text_var(0) != NULL ? ptrdata(*text_var(0)) : "", true);
        return;
    }

    char kind;
    long start, end;
    ptr *pbuf = NULL;
    arg = redirect(arg, &pbuf, &kind, "print", true, &start, &end);
    if (real_error() || arg == NULL)
        return;

    if (kind != 0) {
        char buf[BUFSIZE];
        FILE *fp = (kind == '!') ? shell_popen(arg, "r") : fopen(arg, "r");
        if (fp == NULL) {
            wrap_printf("#print: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            ptrdel(&pbuf);
            return;
        }
        long i = 1;
        while (error == NO_ERROR && (start == 0 || i <= end)
               && utf8_fgets(buf, BUFSIZE, fp) != NULL)
            if (start == 0 || i++ >= start)
                tty_puts(buf);
        tty_putc('\n');

        if (kind == '!') pclose(fp); else fclose(fp);
    } else
        smart_print(arg, true);
    ptrdel(&pbuf);
}

static void cmd_send(char *arg)
{
    char kind;
    long start, end;
    ptr *pbuf = NULL;

    arg = redirect(arg, &pbuf, &kind, "send", false, &start, &end);
    if (real_error() ||arg == NULL)
        return;

    if (kind != 0) {
        char buf[BUFSIZE];
        FILE *fp = (kind == '!') ? shell_popen(arg, "r") : fopen(arg, "r");
        if (fp == NULL) {
            wrap_printf("#send: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            ptrdel(&pbuf);
            return;
        }
        long i = 1;
        while (error == NO_ERROR && (start == 0 || i <= end)
               && utf8_fgets(buf, BUFSIZE, fp) != NULL) {
            char *newline = strchr(buf, '\n');
            if (newline != NULL)
                *newline = '\0';

            if (start == 0 || i++ >= start) {
                if (opt_echo) {
                    message_printf("[%s]\n", buf);
                }
                tcp_write(current_connection, buf);
            }
        }
        if (kind == '!') pclose(fp); else fclose(fp);
    } else {
        if (opt_echo) {
            message_printf("[%s]\n", arg);
        }
        tcp_write(current_connection, arg);
    }
    ptrdel(&pbuf);
}

static void cmd_rawsend(char *arg)
{
    char *tmp = skipspace(arg);

    if (*tmp == '(') {
        ptr *pbuf = NULL;
        arg = tmp + 1;
        raw_escapes = true;
        evalp(&pbuf, &arg);
        raw_escapes = false;
        if (real_error()) {
            print_error(error);
            ptrdel(&pbuf);
        } else if (pbuf != NULL)
            tcp_raw_write(current_connection, ptrdata(pbuf), ptrlen(pbuf));
    } else {
        int len = memunescape(arg, strlen(arg), true);
        if (len != 0)
            tcp_raw_write(current_connection, arg, len);
    }
}

static void cmd_rawprint(char *arg)
{
    char *tmp = skipspace(arg);

    if (*tmp == '(') {
        ptr *pbuf = NULL;
        arg = tmp + 1;
        raw_escapes = true;
        evalp(&pbuf, &arg);
        raw_escapes = false;
        if (real_error()) {
            print_error(error);
            ptrdel(&pbuf);
        } else if (pbuf != NULL)
            tty_raw_write(ptrdata(pbuf), ptrlen(pbuf));
    } else {
        int len = memunescape(arg, strlen(arg), true);
        if (len != 0)
            tty_raw_write(arg, len);
    }
}


static void cmd_write(char *arg)
{
    ptr *p1 = NULL, *p2 = NULL;
    char *tmp = skipspace(arg);

    char kind = *tmp;
    if (kind == '!' || kind == '>')
        arg = ++tmp;
    else
        kind = 0;

    if (*tmp == '(') {
        arg = tmp + 1;
        evalp(&p1, &arg);
        if (real_error())
            goto write_cleanup;

        if (*arg == CMDSEP) {
            ++arg;
            evalp(&p2, &arg);
            if (!real_error() && p2 == NULL)
                error = NO_STRING_ERROR;
            if (real_error())
                goto write_cleanup;
        } else {
            message_printf("#write: ");
            error = SYNTAX_ERROR;
            goto write_cleanup;
        }
        if (*arg != ')') {
            message_printf("#write: ");
            error = MISSING_PAREN_ERROR;
            goto write_cleanup;
        }
        arg = ptrdata(p2);
        if (kind != '!' && !file_name_allowed(arg))
            goto write_cleanup2;

        FILE *fp = (kind == '!'
                    ? shell_popen(arg, "w")
                    : fopen(arg, kind != 0 ? "w" : "a"));
        if (fp == NULL) {
            wrap_printf("#write: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            goto write_cleanup2;
        }
        fprintf(fp, "%s\n", p1 != NULL ? ptrdata(p1) : "");
        fflush(fp);
        if (kind == '!') pclose(fp); else fclose(fp);
    } else {
        message_printf("#write: ");
        error = MISMATCH_PAREN_ERROR;
    }

 write_cleanup:
    if (real_error())
        print_error(error);
 write_cleanup2:
    ptrdel(&p1);
    ptrdel(&p2);
}

static void cmd_var(char *arg)
{
    arg = skipspace(arg);
    char *expr = first_regular(arg, '=');

    bool right = false, deleting = false;
    if (*expr != '\0') {
        *expr++ = '\0';     /* skip the = */
        strip_end(arg);     /* the spaces before it, as in @n = 5 */
        if (*expr == '\0')
            deleting = true;
        else {
            right = true;
            if (*expr == ' ')
                ++expr;
        }
    }

    enum var_kind kind;
    if (*arg == '$')
        kind = VAR_TEXT;
    else if (*arg == '@')
        kind = VAR_NUM;
    else if (*arg != '\0') {
        error = INVALID_NAME_ERROR;
        print_error(error);
        return;
    } else {
        show_vars();
        return;
    }

    varnode **p_named_var = NULL, *named_var = NULL;
    ptr *pbuf = NULL;
    int idx = 0;
    ++arg;
    if (isalpha((unsigned char)*arg) || *arg == '_') {
        /* found a named variable */
        char *tmp = arg;
        while (*tmp != '\0' && (isalnum((unsigned char)*tmp) || *tmp == '_'))
            ++tmp;
        if (*tmp != '\0') {
            error = INVALID_NAME_ERROR;
            print_error(error);
            return;
        }
        p_named_var = lookup_varnode(arg, kind);
        if (*p_named_var == NULL) {
            /* it doesn't (yet) exist */
            if (!deleting) {
                named_var = add_varnode(arg, kind);
                if (opt_info) {
                    wrap_printf("#new variable: \"%s\"", arg - 1);
                }
            } else {
                error = UNDEFINED_VARIABLE_ERROR;
                print_error(error);
                return;
            }
        } else
            named_var = *p_named_var;
    } else {
        /* not a named variable, may be
         * an unnamed variable or an expression */
        char *tmp = skipspace(arg);
        if (*tmp == '(') {
            /* an expression: its text, or a number, which evalp() writes
             * as text, is the name or the number of the variable */
            arg = tmp + 1;
            idx = evalp(&pbuf, &arg);
            if (real_error()) {
                message_printf("#var: ");
                print_error(error);
                ptrdel(&pbuf);
                return;
            }
            char *buf;
            if (pbuf != NULL)
                buf = ptrdata(pbuf);
            else {
                error = INVALID_NAME_ERROR;
                print_error(error);
                return;
            }
            char err_det;
            if (isdigit((unsigned char)*buf) || *buf == '-' || *buf == '+') {
                if (sscanf(buf, "%d%c", &idx, &err_det) == 1) {
                    if (idx < -GLOBAL_VAR_COUNT || idx >= PARAM_COUNT) {
                        error = OUT_RANGE_ERROR;
                        print_error(error);
                        ptrdel(&pbuf);
                        return;
                    }
                } else {
                    error = INVALID_NAME_ERROR;
                    print_error(error);
                    return;
                }
            } else {
                if (!isalpha((unsigned char)*buf) && *buf != '_') {
                    error = INVALID_NAME_ERROR;
                    print_error(error);
                    return;
                }
                tmp = buf + 1;
                while (*tmp != '\0'
                       && (isalnum((unsigned char)*tmp) || *tmp == '_'))
                    ++tmp;
                if (*tmp != '\0') {
                    error = INVALID_NAME_ERROR;
                    print_error(error);
                    return;
                }
                p_named_var = lookup_varnode(buf, kind);
                named_var = *p_named_var;
                if (named_var == NULL) {
                    if (!deleting) {
                        named_var = add_varnode(buf, kind);
                        if (opt_info) {
                            message_printf("#new variable: %c%s\n",
                                           kind == VAR_TEXT ? '$' : '@', buf);
                        }
                    } else {
                        error = UNDEFINED_VARIABLE_ERROR;
                        print_error(error);
                        ptrdel(&pbuf);
                        return;
                    }
                }
            }
        } else {
            /* an unnamed var */
            long buf2;

            idx = evall(&buf2, &arg);
            if (!real_error() && idx != EVAL_TYPE_NUM)
                error = NO_STRING_ERROR;
            if (real_error()) {
                message_printf("#var: ");
                print_error(error);
                return;
            }
            idx = (int)buf2;
            if (idx < -GLOBAL_VAR_COUNT || idx >= PARAM_COUNT) {
                error = OUT_RANGE_ERROR;
                print_error(error);
                return;
            }
            /* ok, it's an unnamed var */
        }
    }

    long *var_num = named_var != NULL ? &named_var->num : num_var(idx);
    ptr **var_text = named_var != NULL ? &named_var->str : text_var(idx);

    if (kind == VAR_TEXT && right && *var_text == NULL) {
        *var_text = ptrnew(PARAMLEN);
        if (mem_error()) {
            print_error(error);
            ptrdel(&pbuf);
            return;
        }
    }

    if (deleting) {
        /* R.I.P. named variables */
        if (named_var != NULL) {
            if (is_permanent_variable(named_var)) {
                wrap_printf("#cannot delete variable: \"%s\"", arg - 1);
            } else {
                delete_varnode(p_named_var, kind);
                if (opt_info) {
                    wrap_printf("#deleted variable: \"%s\"", arg - 1);
                }
            }
        } else if (kind == VAR_TEXT) {
        /* R.I.P. unnamed variables */
            if (*var_text != NULL) {
                if (idx < 0) {
                    ptrdel(var_text);
                    *var_text = NULL;
                } else
                    ptrzero(*var_text);
            }
        } else
            *var_num = 0;
        ptrdel(&pbuf);
        return;
    } else if (!right) {
        /* no right-hand expression, just show */
        if (named_var != NULL) {
            if (kind == VAR_TEXT) {
                pbuf = ptrescape(pbuf, *var_text, false);
                if (real_error()) {
                    print_error(error);
                    ptrdel(&pbuf);
                    return;
                }
                fmt_next_edit("#($%s = \"%s\")",
                              named_var->name,
                              pbuf != NULL ? ptrdata(pbuf) : "");
            } else {
                fmt_next_edit("#(@%s = %ld)",
                              named_var->name,
                              *var_num);
            }
        } else {
            if (kind == VAR_TEXT) {
                pbuf = ptrescape(pbuf, *var_text, false);
                fmt_next_edit("#($%d = \"%s\")", idx,
                              pbuf != NULL ? ptrdata(pbuf) : "");
            } else {
                fmt_next_edit("#(@%d = %ld)", idx,
                              *var_num);
            }
        }
        ptrdel(&pbuf);
        return;
    }

    /* only case left: assign a value to a variable */
    char from;
    long start, end;
    arg = redirect(expr, &pbuf, &from, "var", true, &start, &end);
    if (real_error() || arg == NULL)
        return;

    if (from != 0) {
        char buf2[BUFSIZE];
        FILE *fp = (from == '!') ? shell_popen(arg, "r") : fopen(arg, "r");
        if (fp == NULL) {
            wrap_printf("#var: #error opening " LQUOTE "%s" RQUOTE, arg);
            error = SYNTAX_ERROR;
            ptrdel(&pbuf);
            return;
        }
        /* as much as fits in buf2: fgets reads nothing into a full one,
         * which would never end */
        int len = 0;
        long i = 1;
        while (error == NO_ERROR && (start == 0 || i <= end)
               && len < BUFSIZE - 1
               && utf8_fgets(buf2 + len, BUFSIZE - len, fp) != NULL)
            if (start == 0 || i++ >= start)
                len += strlen(buf2 + len);

        if (from == '!') pclose(fp); else fclose(fp);
        buf2[len] = '\0';
        arg = buf2;
    }

    if (kind == VAR_NUM) {
        arg = skipspace(arg);

        char *num_end;
        errno = 0;
        long num = strtol(arg, &num_end, 10);

        if (errno == ERANGE) {
            message_printf("#var: ");
            error = OUT_RANGE_ERROR;
            print_error(error);
        } else {
            if (num_end == arg) {
                message_printf("#var: ");
                error = NO_NUM_VALUE_ERROR;
                print_error(error);
            }
            *var_num = num;
        }
    } else {
        *var_text = ptrmcpy(*var_text, arg, strlen(arg));
        if (mem_error())
            print_error(error);
    }
    ptrdel(&pbuf);
}

/* " (default)" after the value of a #setvar variable that has its default */
static const char *default_note(bool is_default)
{
    return is_default ? " (default)" : "";
}

static void cmd_setvar(char *arg)
{
    arg = skipspace(arg);
    char *name = arg;
    arg = first_regular(arg, '=');
    bool set = false;           /* else show */
    bool def = false;           /* default, for all but timer */
    long buf;
    if (*arg != '\0') {
        *arg++ = '\0';
        if (strcmp(arg, "default") == 0) {
            def = true;
            buf = 0;
        } else if (*arg != '\0') {
            set = true;
            if (*arg == '(') {
                ++arg;
                int i = evall(&buf, &arg);
                if (!real_error() && i != EVAL_TYPE_NUM)
                    error = NO_NUM_VALUE_ERROR;
                else if (!real_error() && *arg != ')')
                    error = MISSING_PAREN_ERROR;
            } else {
                /* a number as in expressions, decimal or such as #ff */
                char *value = arg;
                int i = evall(&buf, &arg);
                if (real_error() || i != EVAL_TYPE_NUM
                    || *skipspace(arg) != '\0') {
                    error = NO_ERROR;
                    wrap_printf("#setvar: not an integer: %s", value);
                    return;
                }
            }
        } else
            buf = 0;

        if (real_error()) {
            message_printf("#setvar: ");
            print_error(error);
            return;
        }
    }

    strip_end(name);
    int i = strlen(name);
    /* the timer has no default */
    if (def && (i == 0 || strncmp(name, "timer", i) == 0)) {
        message_printf("#setvar: not an integer: default\n");
        return;
    }
    if (i != 0 && strncmp(name, "timer", i) == 0) {
        update_now();
        if (!set)
            fmt_next_edit("#setvar timer=%ld",
                          diff_vtime(&now, &ref_time));
        else {
            vtime t;
            t.tv_usec = ((-buf) % mSEC_PER_SEC) * uSEC_PER_mSEC;
            t.tv_sec = (-buf) / mSEC_PER_SEC;
            ref_time.tv_usec = now.tv_usec;
            ref_time.tv_sec = now.tv_sec;
            add_vtime(&ref_time, &t);
        }
    } else if (i != 0 && strncmp(name, "lines", i) == 0) {
        if (!set && !def)
            fmt_next_edit("#setvar lines=%d", lines);
        else if (!def && (buf < 1 || buf > INT_MAX)) {
            message_printf("#lines must be from 1 to %d\n", INT_MAX);
        } else {
            /* by default, the terminal's, as when its window changes
             * size, or else powwow's own */
            if (!def)
                lines = buf;
            else if (!tty_sig_winch_bottomhalf())
                lines = DEFAULT_LINES;
            if (opt_info) {
                message_printf("#setvar: lines=%d%s\n", lines,
                               default_note(lines == tty_window_lines()));
            }
        }
    } else if (i != 0 && strncmp(name, "editmem", i) == 0) {
        if (!set && !def)
            fmt_next_edit("#setvar editmem=%d", limit_editmem);
        else if (!def && buf != 0
                 && (buf < MIN_LIMIT_EDITMEM || buf > INT_MAX)) {
            message_printf("#editmem must be 0 (zero) or from %d to %d\n",
                           MIN_LIMIT_EDITMEM, INT_MAX);
        } else {
            limit_editmem = def ? DEFAULT_LIMIT_EDITMEM : (int)buf;
            if (opt_info) {
                message_printf("#setvar: editmem=%d%s\n", limit_editmem,
                               (limit_editmem == 0 ? " (unlimited)"
                                : default_note(limit_editmem
                                               == DEFAULT_LIMIT_EDITMEM)));
            }
        }
    } else if (i != 0 && strncmp(name, "mem", i) == 0) {
        if (!set && !def)
            fmt_next_edit("#setvar mem=%d", limit_mem);
        else if (!def && buf != 0 && (buf < MIN_LIMIT_MEM || buf > INT_MAX)) {
            message_printf("#mem must be 0 (zero) or from %d to %d\n",
                           MIN_LIMIT_MEM, INT_MAX);
        } else {
            limit_mem = def ? DEFAULT_LIMIT_MEM : (int)buf;
            if (opt_info) {
                message_printf("#setvar: mem=%d%s\n", limit_mem,
                               (limit_mem == 0 ? " (unlimited)"
                                : default_note(limit_mem
                                               == DEFAULT_LIMIT_MEM)));
            }
        }
    } else if (i != 0 && strncmp(name, "keepalive", i) == 0) {
        /* the user-wide one in the user-wide settings file, else the
         * MUD's own, which "default" drops */
        if (!set && !def) {
            if (keepalive_own)
                fmt_next_edit("#setvar keepalive=%d", keepalive_mud);
            else
                fmt_next_edit("#setvar keepalive=default");
        } else if (!def && (buf < 0 || buf > 86400)) {
            message_printf("#keepalive must be from 0 to 86400 seconds\n");
        } else {
            if (reading_config)
                keepalive_user = def ? 0 : (int)buf;
            else if (def)
                keepalive_own = false;
            else {
                keepalive_mud = (int)buf;
                keepalive_own = true;
            }
            keepalive_update();
            if (opt_info) {
                message_printf("#setvar: keepalive=%d%s\n", keepalive,
                               (keepalive_own ? (keepalive != 0 ? "" : " (off)")
                                : (keepalive != 0 ? " (user-wide default)"
                                   : " (off, the user-wide default)")));
            }
        }
    } else if (i != 0 && strncmp(name, "buffer", i) == 0) {
        if (!set && !def)
            fmt_next_edit("#setvar buffer=%d", log_getsize());
        else
            log_resize(def ? 0 : buf);
    } else {
        update_now();
        message_printf("#setvar buffer=%d%s\n"
                       "#setvar editmem=%d%s\n"
                       "#setvar keepalive=%d%s\n"
                       "#setvar lines=%d%s\n"
                       "#setvar mem=%d%s\n"
                       "#setvar timer=%ld\n",
                       log_getsize(), default_note(log_getsize() == 0),
                       limit_editmem,
                       default_note(limit_editmem == DEFAULT_LIMIT_EDITMEM),
                       keepalive, keepalive_own ? "" : " (user-wide default)",
                       lines, default_note(lines == tty_window_lines()),
                       limit_mem, default_note(limit_mem == DEFAULT_LIMIT_MEM),
                       diff_vtime(&now, &ref_time));
    }
}

static void cmd_if(char *arg)
{
    arg = skipspace(arg);
    if (*arg != '(') {
        message_printf("#if: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    ++arg;  /* skip the '(' */

    long buf;
    enum eval_type type = evall(&buf, &arg);
    if (!real_error()) {
        if (type != EVAL_TYPE_NUM)
            error = NO_NUM_VALUE_ERROR;
        if (*arg != ')')
            error = MISSING_PAREN_ERROR;
        else {              /* skip the ')' */
            if (*++arg == ' ')
                ++arg;
        }
    }
    if (real_error()) {
        message_printf("#if: ");
        print_error(error);
        return;
    }

    if (buf != 0)
        parse_instruction(arg, false, false, true);
    else {
        arg = get_next_instr(arg);
        arg = skipspace(arg);
        if (strncmp(arg, "#else ", 6) == 0)
            parse_instruction(arg + 6, false, false, true);
    }
}

static void cmd_for(char *arg)
{
    arg = skipspace(arg);
    if (*arg != '(') {
        message_printf("#for: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    push_params();
    if (real_error())
        return;

    arg = skipspace(arg + 1);    /* skip the '(' */
    if (*arg != CMDSEP)
        evaln(&arg);       /* execute <init> */

    char *check = arg + 1;
    enum eval_type type = EVAL_TYPE_NUM;
    int loop = MAX_LOOP;
    long buf;
    char *increm = 0;

    if (real_error())
        ;
    else if (*arg != CMDSEP) {
        message_printf("#for: ");
        error = MISSING_SEPARATOR_ERROR;
        print_error(error);
    } else while (error == NO_ERROR && loop != 0
                && (increm = check,
                    ((type = evall(&buf, &increm)) == EVAL_TYPE_NUM
                     && error == NO_ERROR && *increm == CMDSEP && buf != 0))) {

        char *tmp = first_regular(increm + 1, ')');
        if (*tmp != '\0')
            parse_instruction(tmp + 1, true, true, true);
        else {
            message_printf("#for: ");
            error = MISSING_PAREN_ERROR;
            print_error(error);
        }

        if (error == NO_ERROR) {
            tmp = increm + 1;
            if (*tmp != ')')
                evaln(&tmp);
        }

        --loop;
    }
    if (real_error())
        ;
    else if (increm != NULL && *increm != CMDSEP)
        error = MISSING_SEPARATOR_ERROR;
    else if (loop == 0)
        error = MAX_LOOP_ERROR;
    else if (type != EVAL_TYPE_NUM)
        error = NO_NUM_VALUE_ERROR;
    if (real_error()) {
        message_printf("#for: ");
        print_error(error);
    }
    if (error != DYN_STACK_UND_ERROR && error != DYN_STACK_OV_ERROR)
        pop_params();
}

static void cmd_while(char *arg)
{
    arg = skipspace(arg);
    if (*arg != '(') {
        message_printf("#while: ");
        error = MISMATCH_PAREN_ERROR;
        print_error(error);
        return;
    }
    push_params();

    char *check = ++arg;   /* skip the '(' */
    enum eval_type type = EVAL_TYPE_NUM;
    int loop = MAX_LOOP;
    long buf;
    while (error == NO_ERROR && loop != 0
           && (arg = check,
               ((type = evall(&buf, &arg)) == EVAL_TYPE_NUM
                && error == NO_ERROR && *arg == ')' && buf != 0))) {

        char *tmp = arg + 1;
        if (*tmp == ' ')          /* skip the ')' */
            ++tmp;
        if (*tmp != '\0')
            parse_instruction(tmp, true, true, true);
        --loop;
    }
    if (real_error())
        ;
    else if (*arg != ')')
        error = MISSING_PAREN_ERROR;
    else if (loop == 0)
        error = MAX_LOOP_ERROR;
    else if (type != EVAL_TYPE_NUM)
        error = NO_NUM_VALUE_ERROR;
    if (real_error()) {
        message_printf("#while: ");
        print_error(error);
    }
    if (error != DYN_STACK_UND_ERROR && error != DYN_STACK_OV_ERROR)
        pop_params();
}

static void cmd_capture(char *arg)
{
    static char name[BUFSIZE];  /* of the file, for the end */
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */

    /* --telnet: the bytes from the MUD, before the telnet protocol is
     * interpreted; --pcap: those and the bytes sent to it, for Wireshark;
     * --pcap-raw: as --pcap, with the bytes from the MUD as read, before
     * MCCP decompresses them */
    static const struct {
        const char *option;
        const char *what;
        FILE **file;
    } kinds[] = {
        { NULL,       "capture",        &capturefile },
        { "--telnet", "telnet capture", &telnetfile  },
        { "--pcap",   "pcap capture",   &pcapfile    },
        { "--pcap-raw", "raw pcap capture", &rawpcapfile },
    };
    const size_t nkinds = sizeof kinds / sizeof kinds[0];
    size_t kind = 0;
    for (size_t i = 1; i < nkinds; ++i) {
        size_t len = strlen(kinds[i].option);
        if (strncmp(arg, kinds[i].option, len) == 0
            && (arg[len] == ' ' || arg[len] == '\0')) {
            kind = i;
            arg = skipspace(arg + len);
            break;
        }
    }

    size_t active = nkinds;     /* the capture active, if any */
    for (size_t i = 0; i < nkinds; ++i) {
        if (*kinds[i].file != NULL)
            active = i;
    }

    if (*arg == '\0' && kind == 0) {
        if (active == nkinds) {
            wrap_printf("#capture to what file?");
            return;
        }
        if (active == 0)
            log_flush();
        fclose(*kinds[active].file);
        *kinds[active].file = NULL;
        if (opt_info) {
            wrap_printf("#end of %s to " LQUOTE "%s" RQUOTE,
                        kinds[active].what, name);
        }
    } else if (active != nkinds) {
        message_printf("#capture already active\n");
    } else if (*arg == '\0') {
        wrap_printf("#capture %s to what file?", kinds[kind].option);
    } else {
        bool append = false;
        /* Append to log file, if the name starts with '>' */
        if (*arg == '>') {
            ++arg;
            append = true;
        }
        char buf[BUFSIZE];
        const char *file = file_name(arg, buf, sizeof(buf));
        if (!file_name_allowed(file))
            return;
        /* binary for --telnet and the pcaps, where \r\n stays as it is on
         * Windows */
        bool binary = kind != 0;
        FILE *f = fopen(file, (binary
                               ? (append ? "ab" : "wb")
                               : (append ? "a" : "w")));
        if (f == NULL) {
            wrap_printf("#error writing file " LQUOTE "%s" RQUOTE, file);
        } else {
            *kinds[kind].file = f;
            if (f == pcapfile || f == rawpcapfile)
                log_pcap_start(f);
            snprintf(name, sizeof(name), "%s", file);
            if (opt_info) {
                wrap_printf("#%s to " LQUOTE "%s" RQUOTE " active, "
                            LQUOTE "#capture" RQUOTE " ends",
                            kinds[kind].what, file);
            }
        }
    }
}

static void cmd_movie(char *arg)
{
    static char name[BUFSIZE];  /* of the file, for the end */
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */

    if (*arg == '\0') {
        if (moviefile != NULL) {
            log_flush();
            fclose(moviefile);
            moviefile = NULL;
            if (opt_info) {
                wrap_printf("#end of movie to " LQUOTE "%s" RQUOTE, name);
            }
        } else {
            wrap_printf("#movie to what file?");
        }
    } else {
        if (moviefile != NULL) {
            message_printf("#movie already active\n");
        } else {
            char buf[BUFSIZE];
            const char *file = file_name(arg, buf, sizeof(buf));
            if (!file_name_allowed(file))
                return;
            moviefile = fopen(file, "w");
            if (moviefile == NULL) {
                wrap_printf("#error writing file " LQUOTE "%s" RQUOTE, file);
            } else {
                if (opt_info) {
                    wrap_printf("#movie to " LQUOTE "%s" RQUOTE " active, "
                                LQUOTE "#movie" RQUOTE " ends", file);
                }
                snprintf(name, sizeof(name), "%s", file);
                update_now();
                movie_last = now;
                log_clearsleep();
            }
        }
    }
}

static void cmd_record(char *arg)
{
    static char name[BUFSIZE];  /* of the file, for the end */
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */

    if (*arg == '\0') {
        if (recordfile != NULL) {
            fclose(recordfile);
            recordfile = NULL;
            if (opt_info) {
                wrap_printf("#end of record to " LQUOTE "%s" RQUOTE, name);
            }
        } else {
            wrap_printf("#record to what file?");
        }
    } else {
        if (recordfile != NULL) {
            message_printf("#record already active\n");
        } else {
            char buf[BUFSIZE];
            const char *file = file_name(arg, buf, sizeof(buf));
            if (!file_name_allowed(file))
                return;
            recordfile = fopen(file, "w");
            if (recordfile == NULL) {
                wrap_printf("#error writing file " LQUOTE "%s" RQUOTE, file);
            } else {
                snprintf(name, sizeof(name), "%s", file);
                if (opt_info)
                    wrap_printf("#record to " LQUOTE "%s" RQUOTE " active, "
                                LQUOTE "#record" RQUOTE " ends", file);
            }
        }
    }
}

static void cmd_edit(char *arg)
{
    if (edit_sess != NULL) {
        for (editsess *sp = edit_sess; sp != NULL; sp = sp->next) {
            message_printf("# %s (%u)\n", sp->descr, sp->key);
        }
    } else {
        message_printf("#no active editors\n");
    }
}

static void cmd_cancel(char *arg)
{
    arg = skipspace(arg);
    char *end = arg;
    unsigned long key = 0;
    bool too_large = false;
    if (isdigit((unsigned char)*arg)) {
        errno = 0;
        key = strtoul(arg, &end, 10);
        too_large = errno == ERANGE;
    }
    if (*skipspace(end) != '\0') {
        message_printf("#syntax: #cancel [<number>]\n");
    } else if (edit_sess == NULL) {
        message_printf("#no editing sessions to cancel\n");
    } else if (end != arg) {
        editsess *sp = too_large ? NULL : edit_sess;
        while (sp != NULL && sp->key != key) {
            sp = sp->next;
        }
        if (sp == NULL) {
            message_printf("#unknown editing session %.*s\n",
                           (int)(end - arg), arg);
        } else if (sp->cancel) {
            message_printf("#editing session %u already cancelled\n",
                           sp->key);
        } else {
            cancel_edit(sp);
        }
    } else {
        bool cancelled = false;
        for (editsess *sp = edit_sess; sp != NULL; sp = sp->next) {
            if (!sp->cancel) {
                cancel_edit(sp);
                cancelled = true;
            }
        }
        if (!cancelled) {
            message_printf("#no editing sessions to cancel\n");
        }
    }
}

static void cmd_net(char *arg)
{
    wrap_printf("#received from host: %ld chars, sent to host: %ld chars",
                received, sent);
}

static void cmd_cpu(char *arg)
{
    update_now();
    cpu_clock = clock();
    float f = (float)(cpu_clock - start_clock) / (float)CLOCKS_PER_SEC;
    float l = (float)(diff_vtime(&now, &start_time)) / (float)mSEC_PER_SEC;
    message_printf("#CPU time used: %.3f sec. (%.2f%%)\n", f,
                   (l > 0 && l > f) ? f * 100.0 / l : 100.0);
}

/*
 * consume any --tls, --no-tls, --utf8 and --latin1 flags starting at
 * *argp, leaving *argp at the next non-flag argument; *tls is set to 1
 * for --tls and 0 for --no-tls, *utf8 to 1 for --utf8 and 0 for --latin1
 */
static bool maybe_flag_args(char **argp, struct tls_options *tlsopt,
                            int *tls, int *utf8)
{
    while (*argp != NULL && **argp != '\0') {
        bool u;
        if (parse_charset_flag(*argp, &u)) {
            *utf8 = u;
        } else {
            if (*tls >= 0)
                return true;

            if (strcmp(*argp, NO_TLS_FLAG) == 0) {
                *tls = 0;
            } else {
                const char *targ = *argp;
                if (!parse_tls_flag(tlsopt, &targ, true)) {
                    wrap_printf("#connect: invalid argument '%s'", *argp);
                    return false;
                }
                if (!tlsopt->use_tls)
                    return true;
                *tls = 1;
            }
        }
        *argp = strtok(NULL, " ");
    }
    return true;
}

static void cmd_connect(char *arg)
{
    if (*skipspace(arg) == '\0') {
        if (tcp_count == 0 && *hostinfo.name != '\0')
            connect_default();
        else
            tcp_show();
        return;
    }

    struct tls_options tlsopt = { .use_tls = false };
    int tls = -1;               /* no --tls or --no-tls */
    int utf8 = -1;              /* no --utf8 or --latin1 */

    int argc = 1;
    char *s1 = strtok(arg, " ");
    if (!maybe_flag_args(&s1, &tlsopt, &tls, &utf8))
        return;

    char *s2 = strtok(NULL, " ");
    if (!maybe_flag_args(&s2, &tlsopt, &tls, &utf8))
        return;

    char *s3 = NULL, *s4 = NULL;

    if (s2 != NULL && *s2 != '\0') {
        ++argc;
        s3 = strtok(NULL, " ");
        if (!maybe_flag_args(&s3, &tlsopt, &tls, &utf8))
            return;
        if (s3 != NULL && *s3 != '\0') {
            ++argc;
            s4 = strtok(NULL, " ");
            if (!maybe_flag_args(&s4, &tlsopt, &tls, &utf8))
                return;
            if (s4 != NULL && *s4 != '\0')
                ++argc;
        }
    }

    /* an address and a port, which is a number, connect the session main */
    char main_id[] = "main";
    if (argc == 2 && strspn(s2, "0123456789") == strlen(s2)) {
        s3 = s2;
        s2 = s1;
        s1 = main_id;
        argc = 3;
    }

    if (argc <= 2) {
        if (*hostinfo.name != '\0')
            tcp_open(s1, s2, hostinfo.name, hostinfo.port,
                     tls >= 0 ? &tlsopt : &hostinfo.tlsopt,
                     (utf8 >= 0 ? utf8 : hostinfo.utf8) != 0);
        else {
            message_printf("#connect: no host defined\n"
                           "#syntax: #connect"
                           " [<session-id> [<initstr>]] <host> <port>"
                           " [--tls[=<options>]|" NO_TLS_FLAG "]"
                           " [" UTF8_FLAG "|" LATIN1_FLAG "]\n");
        }
    } else if (argc == 3) {
        if (tls < 0)
            tlsopt.use_tls = default_tls;
        if (utf8 < 0)
            utf8 = default_utf8;
        if (*hostinfo.name == '\0') {
            my_strncpy(hostinfo.name, s2, BUFSIZE - 1);
            hostinfo.port = atoi(s3);
            hostinfo.tlsopt = tlsopt;
            hostinfo.utf8 = utf8 != 0;
        }
        tcp_open(s1, NULL, s2, atoi(s3), &tlsopt, utf8 != 0);
    } else {
        char *s5 = strtok(NULL, " ");
        if (!maybe_flag_args(&s5, &tlsopt, &tls, &utf8))
            return;
        if (tls < 0)
            tlsopt.use_tls = default_tls;
        if (utf8 < 0)
            utf8 = default_utf8;

        if (*hostinfo.name == '\0') {
            my_strncpy(hostinfo.name, s3, BUFSIZE - 1);
            hostinfo.port = atoi(s4);
            hostinfo.tlsopt = tlsopt;
            hostinfo.utf8 = utf8 != 0;
        }
        tcp_open(s1, s2, s3, atoi(s4), &tlsopt, utf8 != 0);
    }
}


static void cmd_spawn(char *arg)
{
    /*
     * the command would run in sh, and the programs of Windows cannot talk
     * through the socket of Cygwin that it would be connected to
     */
    if (windows_mode) {
        message_printf("#spawn: #error: not available with --windows\n");
        return;
    }
    arg = skipspace(arg);
    if (*arg != '\0') {
        char s[BUFSIZE];
        arg = split_first_word(s, BUFSIZE, arg);
        if (*arg != '\0' && *s != '\0') {
            tcp_spawn(s, arg);
            return;
        }
    }
    message_printf("#syntax: #spawn <session-id> <command>\n");
}

/* If you have speedwalk off but still want to use a speedwalk sequence,
 * you can manually trigger a speedwalk this way */
static void cmd_speedwalk(char *arg)
{
    bool save_speedwalk = opt_speedwalk;
    wrap_printf("#executing speedwalk '%s'", arg);
    opt_speedwalk = true;
    if (!map_walk(skipspace(arg), false, false)) {
        message_printf("#cannot execute the speedwalk\n");
    }
    opt_speedwalk = save_speedwalk;
}

static void cmd_zap(char *arg)
{
    /* connection names have no spaces; Tab completion adds one after */
    arg = strip_end(skipspace(arg));
    if (*arg == '\0') {
        message_printf("#zap: give the name of the connection to close;"
                       " #connect lists them\n");
    } else
        tcp_close(arg);
}

static void cmd_qui(char *arg)
{
    wrap_printf("#you have to write '#quit' - no less, to quit");
}

static void cmd_quit(char *arg)
{
    if (*arg != '\0') { /* no skipspace() here! */
        message_printf("#quit: spurious argument?\n");
    } else
        exit_powwow();
}

/* #option links was set, not guessed from the terminal */
static bool links_own;

/* the on/off options; the user-wide ones, and all the command options, go
 * in the user-wide settings file when powwow saves it */
static const struct {
    const char *name;
    bool *option;
    const char *doc;
    bool global;
    bool *own;          /* whether it was set, for one whose default is a
                         * guess, which is then saved even if it is the
                         * same, until <name>=auto makes it the guess */
} options[] = {
    { .name = "autoclear", .option = &opt_autoclear,
      .doc = "clear input line before executing commands" },
    { .name = "autoprint", .option = &opt_autoprint,
      .doc = (const char *)u8"‘#print’ lines matched by actions" },
    { .name = "compact", .option = &opt_compact,
      .doc = "remove prompt when receiving new messages from mud" },
    { .name = "compress", .option = &opt_compress,
      .doc = "let the mud compress what it sends (MCCP2)" },
    { .name = "debug", .option = &opt_debug,
      .doc = "print commands before executing" },
    { .name = "echo", .option = &opt_echo,
      .doc = "print command action commands when executed" },
    { .name = "exit", .option = &opt_exit,
      .doc = "automatically exit powwow when mud connection closes" },
    { .name = "history", .option = &opt_history,
      .doc = "enable saving command history" },
    { .name = "identify", .option = &opt_identify,
      .doc = "tell MUME on connecting that powwow edits texts" },
    { .name = "info", .option = &opt_info,
      .doc = "print information about command effects" },
    { .name = "keyecho", .option = &opt_keyecho,
      .doc = "print command bound to key when executed" },
    { .name = "links", .option = &opt_links,
      .doc = "show hyperlinks from the mud, and tell it so", .global = true,
      .own = &links_own },
    { .name = "reprint", .option = &opt_reprint,
      .doc = "reprint sent commands when getting new prompt" },
    { .name = "save", .option = &opt_save,
      .doc = "save the definition file when powwow exits", .global = true },
    { .name = "sendsize", .option = &opt_sendsize,
      .doc = "send terminal size when opening connection" },
    { .name = "speedwalk", .option = &opt_speedwalk,
      .doc = (const char *)u8"enable speed walking (‘ness3ew...’)" },
    { .name = "words", .option = &opt_words,
      .doc = "enable saving word history" },
    { .name = "wrap", .option = &opt_wrap,
      .doc = "enable word wrapping" },
    { 0 }
};

/* the values of the options when powwow starts, their defaults */
static bool option_defaults[sizeof options / sizeof *options];

/* the option 'i', whose default is a guess, the guess again: auto */
static void option_auto(int i)
{
    *options[i].option = option_defaults[i];
    *options[i].own = false;
}

/* is the option 'i' one whose default is a guess, and not set? */
static bool option_is_auto(int i)
{
    return options[i].own != NULL && !*options[i].own;
}

/* remember the defaults of the options, before anything changes them */
void remember_option_defaults(void)
{
    for (int i = 0; options[i].name != NULL; ++i)
        option_defaults[i] = *options[i].option;
}

/*
 * set the options of the MUD, all but the user-wide ones, to their
 * defaults, as a definition file that does not have them wants them
 */
void reset_mud_options(void)
{
    for (int i = 0; options[i].name != NULL; ++i) {
        if (!options[i].global)
            *options[i].option = option_defaults[i];
    }
}

char *opt_editor, *opt_help_pager, *opt_link_schemes, *opt_pager, *opt_shell;

/* the options that are commands, or other text, set as
 * #option <name>=<command> */
static const struct {
    const char *name;
    char **value;
    const char *doc;
} command_options[] = {
    { .name = "editor", .value = &opt_editor,
      .doc = "program for editing texts" },
    { .name = "help-pager", .value = &opt_help_pager,
      .doc = (const char *)u8"program for showing ‘#help’" },
    { .name = "link-schemes", .value = &opt_link_schemes,
      .doc = "URL schemes of the hyperlinks shown" },
    { .name = "pager", .value = &opt_pager,
      .doc = "program for showing texts" },
    { .name = "shell", .value = &opt_shell,
      .doc = (const char *)u8"program for running ‘#!’ and ‘!’" },
    { 0 }
};

/* write "#option <name>=<command>" for the command options set to 'file',
 * or the tty, as messages, if it is NULL: as typed, with its escapes,
 * which #option keeps; return -1 on error */
static int print_command_options(FILE *file)
{
    for (int i = 0; command_options[i].name != NULL; ++i) {
        const char *value = *command_options[i].value;
        if (value == NULL)
            continue;
        int res = (file != NULL
                   ? fprintf(file, "#option %s=%s\n",
                             command_options[i].name, value)
                   : tty_message("#option %s=%s\n",
                                 command_options[i].name, value));
        if (res < 0)
            return -1;
    }
    return 1;
}

/* write the line 'line' of options to 'file', or the tty, as a message,
 * if it is NULL; return -1 on error */
static int print_option_line(FILE *file, const char *line)
{
    return (file != NULL ? fprintf(file, "%s\n", line)
            : tty_message("%s\n", line));
}

/*
 * print the options of 'scope' to 'file', or the tty, as messages, if it
 * is NULL: to a file, only those that are not their defaults, which a file
 * that does not have them gets; return -1 on error, 1 on success
 */
int print_options(FILE *file, enum option_scope scope)
{
    /* in a file, the command options come first */
    if (file != NULL && scope != OPTIONS_LOCAL
        && print_command_options(file) < 0)
        return -1;
    int width = (file != NULL ? WRAP_COLUMNS : wrap_width() + 1) - 16;
    char line[BUFSIZE];
    int len = 0;
    for (int i = 0; options[i].name != NULL; ++i) {
        if ((scope == OPTIONS_LOCAL && options[i].global)
            || (scope == OPTIONS_GLOBAL && !options[i].global)
            || (file != NULL && (option_is_auto(i)
                                 || (options[i].own == NULL
                                     && *options[i].option
                                        == option_defaults[i]))))
            continue;
        if (len == 0)
            len = sprintf(line, "#option");
        if (option_is_auto(i))
            len += snprintf(line + len, sizeof line - len, " %s=auto",
                            options[i].name);
        else
            len += snprintf(line + len, sizeof line - len, " %c%s",
                            *options[i].option ? '+' : '-', options[i].name);
        /* each line whole, so that messages have their attributes once */
        if (len >= width) {
            if (print_option_line(file, line) < 0)
                return -1;
            len = 0;
        }
    }
    if (len > 0 && print_option_line(file, line) < 0)
        return -1;
    if (file == NULL) {
        if (print_command_options(NULL) < 0)
            return -1;
        status(1);
    }
    return 1;
}

const char *option_name(int i)
{
    return options[i].name;
}

/* the name of command option 'i', or NULL after the last */
const char *command_option_name(int i)
{
    return command_options[i].name;
}

/*
 * the command of the command option 'i': its value, with 'from' NULL, or if
 * it is not set, the command used instead, with where it comes from in
 * 'from': "" for powwow's own default, a variable such as "EDITOR", or
 * "#option pager"
 */
static const char *command_option_used(int i, const char **from)
{
    const char *name = command_options[i].name;
    const char *value = *command_options[i].value;
    *from = NULL;
    if (value != NULL)
        return value;
    if (strcmp(name, "link-schemes") == 0) {
        *from = "";
        return LINK_SCHEMES_DEFAULT;
    }
    if (strcmp(name, "shell") == 0) {
        value = shell_choice(from);
        if (value == NULL || *value == '\0') {
            value = "/bin/sh";
            *from = "";
        }
        return value;
    }
    bool help = strcmp(name, "help-pager") == 0;
    return editor_command(help || strcmp(name, "pager") == 0, help, from);
}

/* " (from $EDITOR)", or %EDITOR% in Windows mode, in 'buf' of 'size' bytes for 'from' of
 * command_option_used(), or "" if it is NULL or powwow's own default */
static const char *from_note(char *buf, size_t size, const char *from)
{
    if (from == NULL || *from == '\0')
        return "";
    char var[BUFSIZE];
    snprintf(buf, size, " (from %s)",
             *from == '#' ? from : env_name(from, var, sizeof var));
    return buf;
}

/*
 * #option <name>=[<command>] and #option =<name>, if 'word', of 'len'
 * bytes, names a command option: set it to 'rest', the text after the
 * '=' to the end of the line, or clear it if that is empty; or put it in
 * the input line to edit; return false if 'word' is not one
 */
static bool command_option(const char *word, int len, const char *rest)
{
    bool edit = word[0] == '=';
    if (edit) {
        ++word;
        --len;
    }
    /* =editor= too, as Tab completes =ed */
    if (edit && len > 0 && word[len - 1] == '=')
        --len;
    const char *eq = memchr(word, '=', len);
    int name_len = eq != NULL ? (int)(eq - word) : len;
    if (edit == (eq != NULL) || name_len <= 0)
        return false;
    int i = 0;
    while (command_options[i].name != NULL
           && (strncmp(command_options[i].name, word, name_len) != 0
               || command_options[i].name[name_len] != '\0'))
        ++i;
    if (command_options[i].name == NULL)
        return false;

    char **value = command_options[i].value;
    if (edit) {
        fmt_next_edit("#option %s=%s", command_options[i].name,
                      *value != NULL ? *value : "");
        return true;
    }
    free(*value);
    *value = NULL;
    if (*rest != '\0') {
        *value = xstrdup(rest);
    }
    config_changed();
    if (opt_info) {
        if (*value != NULL)
            message_printf("#option %s is now: %s\n", command_options[i].name,
                           *value);
        else {
            /* the default, and what it is now */
            const char *from;
            const char *used = command_option_used(i, &from);
            /* such as " (from $EDITOR)" */
            char note[64];
            message_printf("#option %s is now the default: %s%s\n",
                           command_options[i].name, used,
                           from_note(note, sizeof note, from));
        }
    }
    return true;
}

/*
 * print the option 'opt', as #option list does, with its description
 * 'doc' in a column, also where it wraps; after a command option set to
 * a command longer than the column, on the next line
 */
/*
 * the line of #option list of the command option 'i' in 'buf' of 'size'
 * bytes: if it is not set, with the command that is used instead and where
 * it comes from, such as "#option editor=vi (from $EDITOR)", or
 * %EDITOR% in Windows mode
 */
static void command_option_line(char *buf, size_t size, int i)
{
    const char *name = command_options[i].name;
    const char *from;
    const char *value = command_option_used(i, &from);
    /* such as " (from $EDITOR)" */
    char note[64];
    if (from != NULL && *from == '\0')
        snprintf(buf, size, "#option %s=%s (the default)", name, value);
    else
        snprintf(buf, size, "#option %s=%s%s", name, value,
                 from_note(note, sizeof note, from));
}

static void print_option_doc(const char *opt, const char *doc)
{
    static const char cont[] = "#                        ";
    int col = (int)strlen(cont) - 1;
    if ((int)strlen(opt) <= col) {
        message_wrap(cont, "%-*s %s", col, opt, doc);
    } else {
        message_wrap(cont, "%s", opt);
        message_wrap(cont, "%s%s", cont, doc);
    }
}

/* the heading of options of #option list that #save writes to 'file' */
static void print_option_heading(const char *title, const char *file)
{
    if (*file != '\0')
        message_wrap(WRAP_CONT, "%s, saved in " LQUOTE "%s" RQUOTE ":", title,
                     file);
    else
        message_wrap(WRAP_CONT, "%s, not saved without a definition file:",
                     title);
}

/* print the user-wide options, if 'global', or else those of the MUD */
static void print_option_group(bool global)
{
    char opt[BUFSIZE];
    for (int i = 0; options[i].name != NULL; ++i) {
        assert(options[i].option != NULL);
        if (options[i].global != global)
            continue;
        if (option_is_auto(i))
            snprintf(opt, sizeof opt, "#option %s=auto", options[i].name);
        else
            snprintf(opt, sizeof opt, "#option %c%s",
                     *options[i].option ? '+' : '-', options[i].name);
        print_option_doc(opt, options[i].doc);
    }
    /* the command options, which are all user-wide */
    for (int i = 0; global && command_options[i].name != NULL; ++i) {
        command_option_line(opt, sizeof opt, i);
        print_option_doc(opt, command_options[i].doc);
    }
}

/*
 * print the options as #option list does, under where #save writes them:
 * with --config, the user-wide ones in the user-wide settings file and
 * those of the MUD in the definition file, else all in the definition file
 */
static void print_option_list(void)
{
    if (config_global && *config_file != '\0') {
        print_option_heading("#user-wide options", config_file);
        print_option_group(true);
        /* after an empty line */
        print_option_heading("\n#options of this MUD", deffile);
    } else {
        print_option_heading("#options", deffile);
        print_option_group(true);
    }
    print_option_group(false);
}

void keepalive_update(void)
{
    keepalive = keepalive_own ? keepalive_mud : keepalive_user;
}

/*
 * the user-wide settings as when powwow starts, before the user-wide
 * settings file is read again: the command options not set, #option save
 * on, #option links guessed again, no user-wide #hilite, no secrets, and
 * the default #editsuffix rules
 */
void reset_user_wide_settings(void)
{
    for (int i = 0; command_options[i].name != NULL; ++i) {
        free(*command_options[i].value);
        *command_options[i].value = NULL;
    }
    opt_save = true;
    for (int i = 0; options[i].name != NULL; ++i) {
        if (options[i].own != NULL)
            option_auto(i);
    }
    input_hilite.user = input_hilite.def;
    message_hilite.user = message_hilite.def;
    hilite_update();
    keepalive_user = 0;
    keepalive_update();
    while (secret_count() > 0)
        secret_delete(0);
    reset_user_edit_suffixes();
}

static void cmd_option(char *arg);

/* the #hilite of --get and --set 'name', or NULL: the user-wide one, or
 * with "mud-", the MUD's own, then *own is true */
static struct hilite *hilite_setting(const char *name, size_t len, bool *own)
{
    *own = len > 4 && strncmp(name, "mud-", 4) == 0;
    if (*own) {
        name += 4;
        len -= 4;
    }
    if (len == 12 && strncmp(name, "hilite-input", len) == 0)
        return &input_hilite;
    if (len == 15 && strncmp(name, "hilite-messages", len) == 0)
        return &message_hilite;
    return NULL;
}

/*
 * the settings of --get and --set: the command options, such as editor,
 * the on/off options, as on or off, host, as #host takes it, the
 * user-wide attributes of #hilite input and messages, as #hilite takes
 * them, or nothing for none, and the MUD's own, or default if it has
 * none, the paths of the user-wide settings file, config-file, of the
 * manual, manual, and of the notes of this release, release-notes, and
 * the pid of a powwow that has the definition file open, in-use, which
 * --set cannot set
 */
bool print_setting(const char *name)
{
    for (int i = 0; command_options[i].name != NULL; ++i) {
        if (strcmp(name, command_options[i].name) == 0) {
            const char *value = *command_options[i].value;
            printf("%s\n", value != NULL ? value : "");
            return true;
        }
    }
    for (int i = 0; options[i].name != NULL; ++i) {
        if (strcmp(name, options[i].name) != 0)
            continue;
        if (option_is_auto(i))
            printf("auto\n");
        else
            printf("%s\n", *options[i].option ? "on" : "off");
        return true;
    }
    bool own;
    const struct hilite *h = hilite_setting(name, strlen(name), &own);
    char buf[BUFSIZE];
    if (h != NULL && own) {
        if (h->own)
            attr_format(&h->mud, buf, sizeof buf);
        else
            snprintf(buf, sizeof buf, "default");
        printf("%s\n", buf);
        return true;
    }
    if (h != NULL) {
        if (attr_is_none(&h->user))
            *buf = '\0';
        else
            attr_format(&h->user, buf, sizeof buf);
        printf("%s\n", buf);
        return true;
    }
    if (strcmp(name, "keepalive") == 0) {
        printf("%d\n", keepalive_user);
        return true;
    }
    if (strcmp(name, "mud-keepalive") == 0) {
        if (keepalive_own)
            printf("%d\n", keepalive_mud);
        else
            printf("default\n");
        return true;
    }
    /* the files of powwow, as paths on Windows on Cygwin, as the launcher
     * there opens them */
    if (strcmp(name, "config-file") == 0) {
        printf("%s\n", (*config_file != '\0'
                        ? windows_path(config_file, buf, sizeof buf) : ""));
        return true;
    }
    /* next to the help file */
    const char *doc = (strcmp(name, "manual") == 0 ? "powwow.md"
                       : strcmp(name, "release-notes") == 0
                       ? "release-notes.md"
                       : NULL);
    if (doc != NULL) {
        char path[BUFSIZE];
        snprintf(path, sizeof path, "%s", helpfile);
        char *slash = strrchr(path, '/');
        char *base = slash != NULL ? slash + 1 : path;
        snprintf(base, sizeof path - (size_t)(base - path), "%s", doc);
        printf("%s\n", windows_path(path, buf, sizeof buf));
        return true;
    }
    if (strcmp(name, "in-use") == 0) {
        /* tried with the lock of a session, and let go at once; 0 if its
         * pid cannot be told */
        if (*deffile != '\0' && !lock_deffile() && deffile_busy)
            printf("%ld\n", deffile_owner);
        else
            printf("\n");
        unlock_deffile();
        return true;
    }
    if (strcmp(name, "host") == 0) {
        if (*hostinfo.name != '\0')
            printf("%s %d%s%s\n", hostinfo.name, hostinfo.port,
                   tlsopt_str(&hostinfo.tlsopt),
                   charset_flag_str(hostinfo.utf8));
        else
            printf("\n");
        return true;
    }
    return false;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* the settings of --get besides the options, and the files of powwow,
 * which --set cannot set */
static const char *const other_settings[] = { "host" };
static const char *const number_settings[] = { "keepalive", "mud-keepalive" };
static const char *const hilite_settings[] = {
    "hilite-input", "hilite-messages", "mud-hilite-input",
    "mud-hilite-messages"
};
static const char *const file_settings[] = {
    "config-file", "in-use", "manual", "release-notes"
};

size_t setting_names(const char **names, size_t size)
{
    size_t count = 0;
    for (int i = 0; command_options[i].name != NULL; ++i)
        names[count++] = command_options[i].name;
    for (int i = 0; options[i].name != NULL; ++i)
        names[count++] = options[i].name;
    for (size_t i = 0; i < sizeof other_settings / sizeof *other_settings; ++i)
        names[count++] = other_settings[i];
    for (size_t i = 0; i < sizeof number_settings / sizeof *number_settings;
         ++i) {
        names[count++] = number_settings[i];
    }
    for (size_t i = 0; i < sizeof hilite_settings / sizeof *hilite_settings;
         ++i) {
        names[count++] = hilite_settings[i];
    }
    for (size_t i = 0; i < sizeof file_settings / sizeof *file_settings; ++i)
        names[count++] = file_settings[i];
    assert(count <= size);
    qsort(names, count, sizeof *names, compare_names);
    return count;
}

enum setting_kind setting_kind(const char *name)
{
    for (int i = 0; command_options[i].name != NULL; ++i)
        if (strcmp(name, command_options[i].name) == 0)
            return SETTING_COMMAND;
    for (int i = 0; options[i].name != NULL; ++i)
        if (strcmp(name, options[i].name) == 0)
            return options[i].own != NULL ? SETTING_ON_OFF_AUTO
                                          : SETTING_ON_OFF;
    for (size_t i = 0; i < sizeof file_settings / sizeof *file_settings; ++i)
        if (strcmp(name, file_settings[i]) == 0)
            return SETTING_FILE;
    for (size_t i = 0; i < sizeof number_settings / sizeof *number_settings;
         ++i) {
        if (strcmp(name, number_settings[i]) == 0)
            return SETTING_NUMBER;
    }
    bool own;
    if (hilite_setting(name, strlen(name), &own) != NULL)
        return SETTING_ATTR;
    return SETTING_HOST;
}

/* print all the settings of --get, as name=value, sorted by name, for
 * --list-settings */
void print_settings(void)
{
    const char *names[SETTINGS_MAX];
    size_t count = setting_names(names, SETTINGS_MAX);
    for (size_t i = 0; i < count; ++i) {
        printf("%s=", names[i]);
        print_setting(names[i]);
    }
}

/* is the setting 'name' of --set user-wide, one that goes in the user-wide
 * settings file, and not in the definition file? */
bool setting_is_global(const char *name)
{
    for (int i = 0; command_options[i].name != NULL; ++i)
        if (strcmp(name, command_options[i].name) == 0)
            return true;
    for (int i = 0; options[i].name != NULL; ++i)
        if (strcmp(name, options[i].name) == 0)
            return options[i].global;
    if (strcmp(name, "keepalive") == 0)
        return true;
    bool own;
    return hilite_setting(name, strlen(name), &own) != NULL && !own;
}

bool set_setting(const char *spec)
{
    const char *eq = strchr(spec, '=');
    if (eq == NULL)
        return false;
    int len = (int)(eq - spec);
    const char *value = eq + 1;
    char buf[BUFSIZE];

    /* quietly, but keep #option info as it is, unless it is set */
    bool info = opt_info;
    opt_info = false;
    bool ok = false;
    error = NO_ERROR;
    for (int i = 0; !ok && command_options[i].name != NULL; ++i) {
        if ((int)strlen(command_options[i].name) == len
            && strncmp(spec, command_options[i].name, len) == 0) {
            snprintf(buf, sizeof buf, "%s", spec);
            cmd_option(buf);
            ok = true;
        }
    }
    for (int i = 0; !ok && options[i].name != NULL; ++i) {
        if ((int)strlen(options[i].name) == len
            && strncmp(spec, options[i].name, len) == 0) {
            if (options[i].own != NULL && strcmp(value, "auto") == 0) {
                option_auto(i);
                ok = true;
                break;
            }
            if (strcmp(value, "on") != 0 && strcmp(value, "off") != 0)
                break;
            *options[i].option = strcmp(value, "on") == 0;
            if (options[i].own != NULL)
                *options[i].own = true;
            if (options[i].option == &opt_info)
                info = opt_info;
            ok = true;
        }
    }
    bool own = false;
    struct hilite *h = ok ? NULL : hilite_setting(spec, (size_t)len, &own);
    struct attr attr;
    if (h != NULL && own && strcmp(value, "default") == 0) {
        h->own = false;
        ok = true;
    } else if (h != NULL && own) {
        ok = attr_parse(strcmp(value, "off") == 0 ? "none" : value, &attr);
        if (ok) {
            h->mud = attr;
            h->own = true;
        }
    } else if (h != NULL && strcmp(value, "default") == 0) {
        h->user = h->def;
        ok = true;
    } else if (h != NULL) {
        ok = attr_parse(value, &attr);
        if (ok)
            h->user = attr;
    }
    if (ok && h != NULL)
        hilite_update();
    bool mud_keepalive = len == 13 && strncmp(spec, "mud-keepalive", len) == 0;
    if (!ok && h == NULL && mud_keepalive && strcmp(value, "default") == 0) {
        keepalive_own = false;
        keepalive_update();
        ok = true;
    } else if (!ok && h == NULL
               && (mud_keepalive
                   || (len == 9 && strncmp(spec, "keepalive", len) == 0))) {
        char *end;
        long n = strtol(value, &end, 10);
        if (*value != '\0' && *end == '\0' && n >= 0 && n <= 86400) {
            if (mud_keepalive) {
                keepalive_mud = (int)n;
                keepalive_own = true;
            } else
                keepalive_user = (int)n;
            keepalive_update();
            ok = true;
        }
    }
    if (!ok && h == NULL && len == 4 && strncmp(spec, "host", len) == 0) {
        snprintf(buf, sizeof buf, "%s", value);
        cmd_host(buf);
        ok = error == NO_ERROR;
    }
    opt_info = info;
    return ok;
}

/*
 * #option <name>=auto, if 'word' is that for an option whose default is a
 * guess: make it the guess again; return false if it is not
 */
static bool option_auto_word(const char *word)
{
    const char *eq = strchr(word, '=');
    if (eq == NULL || strcmp(eq + 1, "auto") != 0)
        return false;
    size_t len = eq - word;
    for (int i = 0; options[i].name != NULL; ++i) {
        if (options[i].own == NULL || strlen(options[i].name) != len
            || strncmp(options[i].name, word, len) != 0)
            continue;
        bool was = *options[i].option;
        option_auto(i);
        if (options[i].option == &opt_links && opt_links != was)
            tcp_links_changed();
        if (options[i].global)
            config_changed();
        if (opt_info)
            message_printf("#option %s is now auto: o%s\n", options[i].name,
                           *options[i].option ? "n" : "ff");
        return true;
    }
    return false;
}

static void cmd_option(char *arg)
{
    arg = skipspace(arg);
    if (*arg == '\0') {
        print_options(NULL, OPTIONS_ALL);
        return;
    }

    char buf[BUFSIZE];
    int count = 0;
    for (;;) {
        /* the command of a command option is the rest of the line */
        const char *word = arg;
        int word_len = (int)strcspn(word, " ");
        const char *eq = memchr(word, '=', word_len);
        if (eq != NULL
            && command_option(word, word_len,
                              word[0] == '=' ? "" : eq + 1)) {
            return;
        }
        arg = skipspace(split_first_word(buf, BUFSIZE, arg));
        if (*buf == '\0')
            break;
        if (option_auto_word(buf))
            continue;
        enum { MODE_ON, MODE_OFF, MODE_TOGGLE, MODE_REP } mode;
        char *p = buf;
        char c = *p;
        int len = strlen(p);

        switch (c) {
        case '=': mode = MODE_REP; ++p; break;
        case '+': mode = MODE_ON;  ++p; break;
        case '-': mode = MODE_OFF; ++p; break;
        default:  mode = MODE_TOGGLE;     break;
        }
        ++count;
        bool *varp = NULL;
        int i;
        for (i = 0; options[i].name != NULL; ++i) {
            if (strncmp(options[i].name, p, len) == 0) {
                varp = options[i].option;
                break;
            }
        }
        if (varp == NULL) {
            if (strncmp("list", p, len) == 0) {
                print_option_list();
            } else {
                tty_message("#syntax: #option [[+|-|=]<option>|list]..."
                            " | <option>=[<command>]\n");
            }
            status(1);
            return;
        }
        /* in a settings file, info takes effect at its end */
        if (varp == &opt_info && pending_info != NULL)
            varp = pending_info;

        switch (mode) {
        case MODE_REP:
            fmt_next_edit("#option %c%s", *varp ? '+' : '-', p);
            break;
        case MODE_ON:     *varp = true; break;
        case MODE_OFF:    *varp = false; break;
        case MODE_TOGGLE: *varp = !*varp; break;
        }
        if (mode != MODE_REP && options[i].own != NULL)
            *options[i].own = true;
        if (mode != MODE_REP && options[i].global)
            config_changed();
        /*
         * reset the reprint buffer if changing its status
         */
        if (varp == &opt_reprint)
            reprint_clear();
        if (varp == &opt_links && mode != MODE_REP)
            tcp_links_changed();
        if (varp == &opt_compress && mode != MODE_REP)
            tcp_compress_changed();

        /* as above, but always print status if
         * "#option info" alone was typed */
        if (mode != MODE_REP && *arg == '\0' && count == 1
            && (opt_info || (mode == MODE_TOGGLE && varp == &opt_info))) {
            message_printf("#option %s is now o%s\n",
                           options[i].name,
                           *varp ? "n" : "ff");
        }
    }
}

static void cmd_file(char *arg)
{
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */
    if (*arg == '=') {
        char buf[BUFSIZE];
        if (!file_name_allowed(file_name(++arg, buf, sizeof(buf))))
            return;
        set_deffile(arg);
        if (opt_info) {
            if (*arg != '\0') {
                wrap_printf("#save-file set to " LQUOTE "%s" RQUOTE, deffile);
            } else {
                wrap_printf("#save-file is now undefined");
            }
        }
    } else if (*deffile != '\0') {
        fmt_next_edit("#file =%s", deffile);
    } else {
        wrap_printf("#save-file not defined");
    }
}

static void cmd_save(char *arg)
{
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */
    if (*arg != '\0') {
        char buf[BUFSIZE];
        if (!file_name_allowed(file_name(arg, buf, sizeof(buf))))
            return;
        set_deffile(arg);
        if (opt_info) {
            wrap_printf("#save-file set to " LQUOTE "%s" RQUOTE, deffile);
        }
    } else if (*deffile == '\0') {
        wrap_printf("#save-file not defined");
        return;
    }

    if (*deffile != '\0' && save_settings() > 0 && opt_info) {
        wrap_printf("#settings saved to " LQUOTE "%s" RQUOTE, deffile);
    }
}

static void cmd_load(char *arg)
{
    arg = skipspace(arg);
    strip_end(arg);        /* such as after Tab completion */
    if (*arg != '\0') {
        char buf[BUFSIZE];
        if (!file_name_allowed(file_name(arg, buf, sizeof(buf))))
            return;
        set_deffile(arg);
        if (opt_info) {
            wrap_printf("#save-file set to " LQUOTE "%s" RQUOTE, deffile);
        }
    } else if (*deffile == '\0') {
        wrap_printf("#save-file not defined");
        return;
    }

    int res = read_settings();

    if (res > 0) {
        if (opt_info) {
            wrap_printf("#settings loaded from file");
        }
    } else if (res < 0) {
        /* critical error */
        while (keydefs != NULL)
            delete_keynode(&keydefs);
        tty_add_initial_binds();
        tty_add_walk_binds();
        limit_mem = DEFAULT_LIMIT_MEM;
        limit_editmem = DEFAULT_LIMIT_EDITMEM;
        message_printf("#emergency loaded default settings\n");
    }
}

static char *trivial_eval(ptr **pbuf, char *arg, const char *name)
{
    if (pbuf == NULL)
        return NULL;

    char *tmp = skipspace(arg);
    if (*tmp == '(') {
        arg = tmp + 1;
        evalp(pbuf, &arg);
        if (!real_error() && *arg != ')')
            error = MISSING_PAREN_ERROR;
        if (real_error()) {
            message_printf("#%s: ", name);
            print_error(error);
            return NULL;
        }
        if (*pbuf != NULL)
            arg = ptrdata(*pbuf);
        else
            arg += strlen(arg); /* the empty string at its end */
    } else
        unescape(arg);

    return arg;
}

static void do_cmd_add(char *arg, bool is_static)
{
    ptr *pbuf = NULL;

    arg = trivial_eval(&pbuf, arg, "add");
    if (!real_error())
        while (*arg != '\0') {
            char buf[BUFSIZE];
            arg = split_first_word(buf, BUFSIZE, arg);
            if (strlen(buf) >= MIN_WORDLEN)
                (is_static ? put_static_word : put_word)(buf);
        }
    ptrdel(&pbuf);
}

static void cmd_add(char *arg)
{
    do_cmd_add(arg, false);
}

static void cmd_addstatic(char *arg)
{
    do_cmd_add(arg, true);
}

static void cmd_put(char *arg)
{
    ptr *pbuf = NULL;
    arg = trivial_eval(&pbuf, arg, "put");
    if (!real_error() && *arg != '\0')
        put_history(arg);
    ptrdel(&pbuf);
}

/* what #secret is reading a secret for */
static enum { SECRET_NONE, SECRET_ADD, SECRET_DELETE } secret_mode;

bool secret_reading(void)
{
    return secret_mode != SECRET_NONE;
}

void secret_entered(const char *s, size_t len)
{
    int mode = secret_mode;
    secret_mode = SECRET_NONE;
    input_label_end();
    if (len == 0) {
        message_printf("#secret: cancelled\n");
    } else if (mode == SECRET_ADD) {
        if (len < SECRET_MIN_LEN) {
            message_printf("#secret too short: at least %d bytes\n",
                           SECRET_MIN_LEN);
        } else if (secret_find(s, len) >= 0) {
            message_printf("#secret already kept\n");
        } else {
            struct secret_salt salt = secret_new_salt();
            struct secret sec = secret_make(&salt, s, len);
            secret_add(&sec);
            purge_secrets();
            config_changed();
            message_printf("#secret number %d added\n", secret_count());
            if (len < SECRET_WARN_LEN)
                wrap_printf("#warning: a secret shorter than %d bytes may"
                            " match other text, and is easy to find from"
                            " its hash", SECRET_WARN_LEN);
        }
    } else {
        int i = secret_find(s, len);
        if (i < 0) {
            message_printf("#no such secret\n");
        } else {
            secret_delete(i);
            config_changed();
            message_printf("#secret deleted\n");
        }
    }
}

static void read_secret(int mode)
{
    secret_mode = mode;
    input_label_start(mode == SECRET_ADD
                      ? "(secret to add, not shown): "
                      : "(secret to delete, not shown): ");
}

static void list_secrets(void)
{
    if (secret_count() == 0)
        message_printf("#no secrets\n");
    for (int i = 0; i < secret_count(); ++i)
        message_printf("#%d: %zu bytes\n", i + 1, secret_get(i)->len);
}

static void delete_secret(const char *arg)
{
    char *end;
    long n = strtol(arg, &end, 10);
    if (end == arg || *skipspace(end) != '\0') {
        message_printf("#syntax: #secret [add|delete [<number>]|=<hash>]\n");
    } else if (n < 1 || n > secret_count()) {
        wrap_printf("#no secret %s", arg);
    } else {
        secret_delete((int)n - 1);
        config_changed();
        message_printf("#secret %ld deleted\n", n);
    }
}

static void cmd_secret(char *arg)
{
    arg = skipspace(arg);
    for (size_t len = strlen(arg); len > 0 && arg[len - 1] == ' '; --len)
        arg[len - 1] = '\0';

    char word[BUFSIZE];
    char *rest = skipspace(split_first_word(word, BUFSIZE, arg));
    if (*arg == '\0') {
        list_secrets();
    } else if (*arg == '=') {
        struct secret sec;
        if (!secret_parse(&sec, arg + 1))
            wrap_printf("#secret: invalid hash \"%s\"", arg + 1);
        else if (secret_add(&sec)) {
            config_changed();
            if (opt_info)
                message_printf("#new secret of %zu bytes\n", sec.len);
        }
    } else if (strcmp(word, "add") == 0 && *rest == '\0') {
        read_secret(SECRET_ADD);
    } else if (strcmp(word, "delete") == 0 && *rest == '\0') {
        read_secret(SECRET_DELETE);
    } else if (strcmp(word, "delete") == 0) {
        delete_secret(rest);
    } else {
        message_printf("#syntax: #secret [add|delete [<number>]|=<hash>]\n");
    }
}


