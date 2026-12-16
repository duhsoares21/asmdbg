/*
 * gdb/mi.h — the records of gdb's machine interface (GDB/MI, version 3).
 *
 * gdb started with --interpreter=mi3 prints one record per line:
 *
 *     [token]^done|^running|^connected|^error|^exit[,results]    the answer to a command
 *     *stopped,...  *running,...                                  execution changed (exec)
 *     =library-loaded,...  =thread-group-started,...              something happened (notify)
 *     +...                                                        progress (status)
 *     ~"text"  @"text"  &"text"                                   console, program, log text
 *     (gdb)                                                       ready for a command
 *
 * Results are `name=value` pairs; a value is a C string, a tuple {name=value,...} or a list
 * [value,...] / [name=value,...]. They become a Value tree (base/value): strings, objects and
 * arrays, shaped as the Python version's dicts and lists so both can be compared:
 * - a name repeated in a tuple keeps its first place and its last value;
 * - a name repeated at the top level (frame=...,frame=...) becomes an array of the values;
 * - a list of pairs becomes an array of one-member objects.
 * Any line that is not a record (the program writing to gdb's own console) is program text.
 *
 * GDB manual, "GDB/MI Output Syntax".
 */
#pragma once

#include "base/arena.h"
#include "base/str.h"
#include "base/value.h"

typedef enum : uint8_t {
    MI_RESULT,                  /* ^ */
    MI_EXEC,                    /* * */
    MI_NOTIFY,                  /* = */
    MI_STATUS,                  /* + */
    MI_CONSOLE,                 /* ~ */
    MI_TARGET,                  /* @, or a line that is not a record */
    MI_LOG,                     /* & */
    MI_EXIT,                    /* not from gdb: its output ended */
} MiKind;

typedef struct {
    MiKind kind;
    Str class_name;             /* done, error, stopped, library-loaded...; empty for text */
    bool has_token;
    uint64_t token;
    Value *data;                /* an object with the results (empty for text records) */
    Str text;                   /* console, target and log records */
} MiRecord;

/* Parses one line of gdb's output (with or without its line end). False for lines that
   carry nothing: empty, "(gdb)", or a bare token. A record whose results are malformed is
   kept as program text, so a strange line never stops the reading. Names and some texts
   point into `line`, which must live as long as the record; the rest is taken from `arena`. */
bool mi_parse_line(Arena *arena, Str line, MiRecord *record);

/* The name of a kind as the Python version writes it: "result", "exec"... "exit". */
Str mi_kind_name(MiKind kind);

/* `text` as an MI C string, with quotes, for command arguments: "C:\\a b\\x.exe". */
Str mi_quote(Arena *arena, Str text);

/* The member `name` of an object as text; empty when absent or not a string. */
Str mi_string(const Value *object, const char *name);

/* The member `name` of an object, or nullptr. */
Value *mi_member(const Value *object, const char *name);

/* A number written by gdb: decimal, 0x hex, or the hex number at the start of a longer
   text ("0x1234 <main+4>"). False when there is none. */
bool mi_number(Str text, uint64_t *value);
