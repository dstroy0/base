// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// ruleset_relation_check.cpp: the relations between the entries of rulesets, device maps and classifications
// (ruleset_core_relation.h), on the processor of the host.
//
// Each case gives one or two invented files and the list of the relations that they hold. The check writes the
// relations that the walk records in the form of that list, and compares the two. A relation is
// `<type>@<line>/<other>`. The other is the line of an entry where the type names an entry. Else it is the number that
// the relation holds, or `-` for none.
//
//     ruleset_relation_check <folder>
//     ruleset_relation_check <folder> <file>...    the relations of the files alone, written out. A verdict among them
//                                                  is an exit of 1
#include "file_defs/krs/ruleset_flat.h"

#include "cellularum_laboro/cellularum_laboro.h"
#include "memoria_operor/memoria_operor.h"
#include "verba_scribo/verba_scribo.h"

static unsigned int s_checks = 0u;
static unsigned int s_failed = 0u;

static void check_that(int passed, const char *what, const char *given)
{
    s_checks += 1u;
    if (passed == 0)
    {
        s_failed += 1u;
        VerbaLinea *const line = platform_line_out();
        mmgr_line_put(line, "  FAILED: ");
        mmgr_line_put(line, what);
        mmgr_line_put(line, ": ");
        mmgr_line_put(line, given);
        mmgr_line_ch(line, '\n');
        platform_line_out_ended();
    }
}

static int same_text(const char *one, const char *other)
{
    return EMBED_CALL(cellul.eq, CatenaFinitaCfg, .src = one, .cap = PLATFORM_TEXT_TO_TERMINATOR, .other = other,
                      .ci = EMBED_FALSE) != 0;
}

static const RulesetName s_forms[6] = {{"add", 3u},  {"move", 2u}, {"halt", 0u},
                                       {"pair", 2u}, {"open", 1u}, {"rest", 0u}};
static const RulesetName s_banks[2] = {{"wide", 1u}, {"narrow", 1u}};
static const RulesetName s_fixed[1] = {{"zero", 0u}};
static const RulesetSchema s_schema = {EMBED_NULL, EMBED_NULL, EMBED_NULL, s_forms, 6u, s_banks, 2u, s_fixed, 1u};

// 1 where the other of a relation of `type` is an entry
static int other_is_entry(unsigned int type)
{
    return (type <= RULESET_CORE_RELATION_OPENED) || (type == RULESET_CORE_RELATION_LINE_ARGUMENTS) ||
           (type == RULESET_CORE_RELATION_LOOP) || (type == RULESET_CORE_RELATION_NUMERIC_NAME) ||
           (type == RULESET_CORE_RELATION_ROW_TWICE);
}

// `type`, `entry` and `other` onto `line`, a space before them where the line holds a relation already
static void relation_put(VerbaLinea *line, unsigned int type, unsigned int entry, unsigned int other)
{
    mmgr_line_put(line, (line->at != 0u) ? " " : "");
    mmgr_line_decimal(line, type, 1u);
    mmgr_line_ch(line, '@');
    mmgr_line_decimal(line, entry, 1u);
    mmgr_line_ch(line, '/');
    if (other == RULESET_CORE_NONE)
    {
        mmgr_line_ch(line, '-');
        return;
    }
    mmgr_line_decimal(line, other, 1u);
}

// the relations of `read` as the text of the list, into `text`
static void relations_said(const RulesetCoreRelations *read, char *text, embed_word room)
{
    VerbaLinea line = mmgr_line_over(text, room);
    text[0] = '\0';
    for (unsigned int at = 0u; at < read->relation_count; at += 1u)
    {
        const RulesetCoreRelation *const one = &read->relations[at];
        // a name of the schema that no entry gives is by its place in the list of the schema
        const unsigned int entry =
            (one->type == RULESET_CORE_RELATION_SCHEMA_NOT_GIVEN) ? one->entry : read->entries[one->entry].line;
        relation_put(&line, one->type, entry,
                     (other_is_entry(one->type) && (one->other != RULESET_CORE_NONE)) ? read->entries[one->other].line
                                                                                      : one->other);
    }
    if (line.at != 0u)
    {
        (void)mmgr_line_finish(&line);
    }
}

typedef struct
{
    const char *what;
    const char *file[2];
    const char *relations;
    int with_schema;
} RelationCase;

static const RelationCase s_cases[] = {
    {"two forms apart have no relation", {"krs 1\nform a x = A {x}\nform b x = B {x}\n", EMBED_NULL}, "", 0},
    {"comments, blank lines and returns are nothing",
     {"krs 1\r\n# form a x = A {x}\r\n\r\nform a x = A {x}\r\n", EMBED_NULL},
     "",
     0},
    {"a form and a nop of one name", {"krs 1\nform a x = A {x}\nnop a x\n", EMBED_NULL}, "0@3/2", 0},
    {"a bank given twice", {"krs 1\nbank w = w{n}\nbank w = v{n}\n", EMBED_NULL}, "0@3/2", 0},
    {"a bank and a fixed register of one name", {"krs 1\nbank w = w{n}\nfixed w = q\n", EMBED_NULL}, "", 0},
    {"one name in two files", {"krs 1\nform a x = A {x}\n", "krs 1\n\nform a x = B {x}\n"}, "0@3/2", 0},
    {"one text under two names", {"krs 1\nform a x = A {x}\nform b y = A {y}\n", EMBED_NULL}, "1@3/2", 0},
    {"one text whose places change", {"krs 1\nform a x y = A {x} {y}\nform b y x = A {x} {y}\n", EMBED_NULL}, "", 0},
    {"two modifiers of one name",
     {"krs 1\nform add_s x = ADD.S {x}\nform add_u x = ADD.U {x}\n", EMBED_NULL},
     "3@3/2",
     0},
    {"a modifier and none", {"krs 1\nform add x = ADD {x}\nform add_s x = ADD.S.LO {x}\n", EMBED_NULL}, "3@3/2", 0},
    {"names two words apart", {"krs 1\nform add_s_x a = ADD.S {a}\nform add a = ADD {a}\n", EMBED_NULL}, "", 0},
    {"names a word and a change apart", {"krs 1\nform add_s a = ADD.S {a}\nform sub a = ADD {a}\n", EMBED_NULL}, "", 0},
    {"a literal operand that another form opens",
     {"krs 1\nform five to = MOV {to}, 5;\nform any to from = MOV {to}, {from};\n", EMBED_NULL},
     "4@3/2",
     0},
    {"an opened form before its literal",
     {"krs 1\nform any to from = MOV {to}, {from};\nform five to = MOV {to}, 5;\n", EMBED_NULL},
     "4@2/3",
     0},
    {"a construct that renames a form", {"krs 1\nform a x = A {x}\nconstruct b y\na y\nend\n", EMBED_NULL}, "2@3/2", 0},
    {"a line that no file gives", {"krs 1\nconstruct b y\nmissing y\nend\n", EMBED_NULL}, "5@3/-", 0},
    {"a line that the other file gives",
     {"krs 1\nconstruct b y\nhalf y y\nend\n", "krs 1\nform half x z = H {x} {z}\n"},
     "",
     0},
    {"a line with another count of arguments",
     {"krs 1\nform a x = A {x}\nconstruct b y z\na y y\nend\n", EMBED_NULL},
     "6@4/2",
     0},
    {"two constructs that reach each other",
     {"krs 1\nconstruct a x\nb x x\nend\nconstruct b x y\na x\nend\n", EMBED_NULL},
     "7@2/6 7@5/3",
     0},
    {"a parameter that the text leaves out", {"krs 1\nform a x y = A {x}\n", EMBED_NULL}, "8@2/1", 0},
    {"a parameter marked as not written", {"krs 1\nform a x _y = A {x}\n", EMBED_NULL}, "", 0},
    {"a place that the head does not take", {"krs 1\nform a x = A {x} {q}\n", EMBED_NULL}, "9@2/6", 0},
    {"a place that a fixed register fills", {"krs 1\nform a x = A {x} {q}\nfixed q = R1\n", EMBED_NULL}, "", 0},
    {"braces of the target", {"krs 1\nform a x = A {x} { b } {} {c\n", EMBED_NULL}, "", 0},
    {"a form with no equals", {"krs 1\nform a x\n", EMBED_NULL}, "10@2/-", 0},
    {"a form with no text", {"krs 1\nform a x = \n", EMBED_NULL}, "10@2/-", 0},
    {"the numeric name of a register",
     {"krs 1\nbank r = R{n}\nfixed zero = R255\nform a x = MOV {x}, R255;\n", EMBED_NULL},
     "11@4/3",
     0},
    {"a numeric name after an escape",
     {"krs 1\nbank r = R{n}\nfixed zero = R255\nform a x = MOV {x},\\tR255\n", EMBED_NULL},
     "11@4/3",
     0},
    {"a longer word than the numeric name",
     {"krs 1\nbank r = R{n}\nfixed zero = R255\nform a x = MOV {x}, R2551 xR255\n", EMBED_NULL},
     "",
     0},
    {"a register whose name is no number",
     {"krs 1\nbank r = R{n}\nfixed zero = RZ\nform a x = MOV {x}, RZ;\n", EMBED_NULL},
     "",
     0},
    {"entries against the schema",
     {"krs 1\nform add to left right = ADD {to}, {left}, {right}\nform other = O\nbank odd = o{n}\nform move to = M "
      "{to}\n",
      EMBED_NULL},
     "12@3/0 12@4/1 14@5/1 13@2/0 13@3/0 13@4/0 13@5/0 13@0/1 13@1/1 13@0/2",
     1},
    {"an arrangement given twice",
     {"kdm 1\nop\tnodes\tchain\t1\nop\tother\tchain\t2\nop\tother\tapart\t2\n", EMBED_NULL},
     "15@3/2",
     0},
    {"a count that agrees", {"ksc 1\nchannel c x\nclass k x\ncount c k 1\nc k question\n", EMBED_NULL}, "", 0},
    {"a count that does not agree",
     {"ksc 1\nchannel c x\nclass k x\ncount c k 12\nc k question\nc k another\n", EMBED_NULL},
     "16@4/2",
     0},
    {"a class that the file does not name", {"ksc 1\nchannel c x\nclass k x\nc m question\n", EMBED_NULL}, "17@4/-", 0},
    {"a class that only the other file names",
     {"ksc 1\nchannel c x\nc k question\n", "ksc 1\nclass k x\n"},
     "17@3/-",
     0},
};

typedef struct
{
    const char *what;
    const char *from;
    const char *to;
    const char *relations;
} MapCase;

static const MapCase s_maps[] = {
    {"two sets that give the same", "krs 1\nform a x = A {x}\nform b x = B {x}\n",
     "krs 1\nform b x = C {x}\nform a x = D {x}\n", ""},
    {"one text that is two", "krs 1\nform a x = A {x}\nform b x = A {x}\n",
     "krs 1\nform a x = A {x}\nform b x = B {x}\n", "0@3/2"},
    {"two texts that are one", "krs 1\nform a x = A {x}\nform b x = B {x}\n",
     "krs 1\nform a x = A {x}\nform b x = A {x}\n", "1@3/2"},
    {"a form that is a nop", "krs 1\nform a x = A {x}\n", "krs 1\n\nnop a x\n", "2@2/3"},
    {"a name that is not there", "krs 1\nform a x = A {x}\nerr b\n", "krs 1\nform a x = A {x}\n", "3@3/-"},
};

static char s_paths[2][PLATFORM_PATH_BYTES];

// `text` written as the file `leaf` of `folder`, its path into s_paths[at]
static int file_given(const char *folder, const char *leaf, unsigned int at, const char *text)
{
    VerbaLinea line = mmgr_line_over(s_paths[at], PLATFORM_PATH_BYTES);
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, leaf);
    (void)mmgr_line_finish(&line);
    return platform_file_written(
        s_paths[at], text, EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = text, .cap = PLATFORM_TEXT_TO_TERMINATOR));
}

// the `count` files at `paths` read into `read`: 1, or 0 with the failure said
static int relations_of(const char (*paths)[PLATFORM_PATH_BYTES], unsigned int count, const RulesetCoreSchema *schema,
                        RulesetRelationMemory *memory, RulesetCoreRelations *read)
{
    char why[PLATFORM_PATH_BYTES] = "";
    VerbaLinea error = mmgr_line_over(why, EMBED_SIZEOF(why));
    const int done = ruleset_relations_read(paths, count, schema, memory, read, &error);
    (void)mmgr_line_finish(&error);
    check_that(done, "the files of a case read", why);
    return done;
}

static void check_cases(const char *folder)
{
    RulesetFlat flat;
    ruleset_flat_schema(&s_schema, &flat);
    for (unsigned int at = 0u; at < (sizeof(s_cases) / sizeof(s_cases[0])); at += 1u)
    {
        const RelationCase *const one = &s_cases[at];
        const unsigned int count = (one->file[1] != EMBED_NULL) ? 2u : 1u;
        int given = file_given(folder, "first.krs", 0u, one->file[0]);
        given = given && ((count == 1u) || file_given(folder, "second.krs", 1u, one->file[1]));
        check_that(given, "the files of a case are written", one->what);
        RulesetRelationMemory memory;
        RulesetCoreRelations read;
        if (relations_of(s_paths, count, one->with_schema ? &flat.schema : EMBED_NULL, &memory, &read) == 0)
        {
            continue;
        }
        char said[1024];
        relations_said(&read, said, EMBED_SIZEOF(said));
        check_that(same_text(said, one->relations), one->what, said);
        check_that(read.relation_count <= read.relation_capacity, "the relations fit their room", one->what);
        ruleset_relation_memory_ended(&memory);
    }
    ruleset_flat_ended(&flat);
}

static void check_maps(const char *folder)
{
    for (unsigned int at = 0u; at < (sizeof(s_maps) / sizeof(s_maps[0])); at += 1u)
    {
        const MapCase *const one = &s_maps[at];
        check_that(file_given(folder, "first.krs", 0u, one->from) && file_given(folder, "second.krs", 1u, one->to),
                   "the files of a case are written", one->what);
        RulesetRelationMemory from_memory;
        RulesetRelationMemory to_memory;
        RulesetCoreRelations from;
        RulesetCoreRelations to;
        if ((relations_of(&s_paths[0], 1u, EMBED_NULL, &from_memory, &from) == 0) ||
            (relations_of(&s_paths[1], 1u, EMBED_NULL, &to_memory, &to) == 0))
        {
            continue;
        }
        RulesetCoreRelation maps[8];
        const unsigned int count = ruleset_core_map(&from, &to, maps, 8u);
        char said[256] = "";
        VerbaLinea line = mmgr_line_over(said, EMBED_SIZEOF(said));
        for (unsigned int map = 0u; map < count; map += 1u)
        {
            const RulesetCoreRelations *const holds = (maps[map].type == RULESET_CORE_MAP_TYPE) ? &to : &from;
            relation_put(&line, maps[map].type, from.entries[maps[map].entry].line,
                         (maps[map].other != RULESET_CORE_NONE) ? holds->entries[maps[map].other].line
                                                                : RULESET_CORE_NONE);
        }
        (void)mmgr_line_finish(&line);
        check_that(same_text(said, one->relations), one->what, said);
        check_that(ruleset_core_map(&from, &to, maps, 0u) == count, "a map with no room counts the same", one->what);
        ruleset_relation_memory_ended(&from_memory);
        ruleset_relation_memory_ended(&to_memory);
    }
}

static void check_texts(void)
{
    int all = 1;
    for (unsigned int type = 0u; type < RULESET_CORE_RELATION_TYPES; type += 1u)
    {
        all = all && !same_text(ruleset_relation_text(type), "");
    }
    for (unsigned int type = 0u; type < RULESET_CORE_MAP_TYPES; type += 1u)
    {
        all = all && !same_text(ruleset_map_text(type), "");
    }
    check_that(all && same_text(ruleset_relation_text(RULESET_CORE_RELATION_TYPES), "") &&
                   same_text(ruleset_map_text(RULESET_CORE_MAP_TYPES), ""),
               "each type of relation has its text, and no other number has one", "");
}

// the relations of the files at `words`, each on a line of its own: 0, or 1 where one of them is a verdict
static int files_said(int count, char **words)
{
    static char s_given[8][PLATFORM_PATH_BYTES];
    if (count > 8)
    {
        return 2;
    }
    for (int at = 0; at < count; at += 1)
    {
        (void)EMBED_CALL(cellul.copy, CatenaFinitaCfg, .src = words[at], .cap = PLATFORM_PATH_BYTES,
                         .dst = s_given[at]);
    }
    RulesetRelationMemory memory;
    RulesetCoreRelations read;
    if (relations_of(s_given, (unsigned int)count, EMBED_NULL, &memory, &read) == 0)
    {
        return 1;
    }
    int verdicts = 0;
    for (unsigned int at = 0u; at < read.relation_count; at += 1u)
    {
        const RulesetCoreRelation *const one = &read.relations[at];
        const RulesetCoreEntry *const entry = &read.entries[one->entry];
        verdicts = verdicts || RULESET_CORE_RELATION_VERDICT(one->type);
        VerbaLinea *const line = platform_line_out();
        mmgr_line_put(line, RULESET_CORE_RELATION_VERDICT(one->type) ? "verdict " : "relation ");
        mmgr_line_put(line, memory.labels[entry->file]);
        mmgr_line_ch(line, ':');
        mmgr_line_decimal(line, entry->line, 1u);
        mmgr_line_ch(line, ' ');
        (void)mmgr_line_put_n(line, (const char *)&read.text[entry->name.first], entry->name.length);
        mmgr_line_ch(line, ' ');
        mmgr_line_put(line, ruleset_relation_text(one->type));
        if (other_is_entry(one->type) && (one->other != RULESET_CORE_NONE))
        {
            const RulesetCoreEntry *const other = &read.entries[one->other];
            mmgr_line_ch(line, ' ');
            (void)mmgr_line_put_n(line, (const char *)&read.text[other->name.first], other->name.length);
        }
        mmgr_line_ch(line, '\n');
        platform_line_out_ended();
    }
    ruleset_relation_memory_ended(&memory);
    return verdicts;
}

int program_main(int count, char **words)
{
    if (count < 2)
    {
        mmgr_line_put(platform_line_out(), "ruleset_relation_check <folder> [<file>...]\n");
        platform_line_out_ended();
        return 2;
    }
    if (count > 2)
    {
        return files_said(count - 2, &words[2]);
    }
    check_cases(words[1]);
    check_maps(words[1]);
    check_texts();
    char why[PLATFORM_PATH_BYTES] = "";
    VerbaLinea error = mmgr_line_over(why, EMBED_SIZEOF(why));
    RulesetRelationMemory memory;
    RulesetCoreRelations read;
    static const char s_absent[1][PLATFORM_PATH_BYTES] = {"no_such_file.krs"};
    const int opened = ruleset_relations_read(s_absent, 1u, EMBED_NULL, &memory, &read, &error);
    (void)mmgr_line_finish(&error);
    check_that((opened == 0) && same_text(why, s_absent[0]), "a file that is not there is named", why);

    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "ruleset_relation_check: ");
    mmgr_line_decimal(out, s_checks, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
