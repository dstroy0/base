// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// ruleset_flat_check.cpp: the reader of the .krs (ruleset_core.h, ruleset_flat/flat.cu and files.cu) on the processor
// of the host.
//
// The check reads an invented ruleset, and compares each part with what the check writes out. The parts are the pieces
// and the places of each form, the fixed registers, the lines of a construct, and the scratch of each form.
//
// Then it reads one broken file for each reason that the reader gives, and compares the reason. Last, it reads the
// files of a ruleset from the disk.
//
//     ruleset_flat_check <folder>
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

enum
{
    FORM_ADD,
    FORM_MOVE,
    FORM_HALT,
    FORM_PAIR,
    FORM_OPEN,
    FORM_REST,
    FORM_COUNT
};

static const RulesetName s_forms[FORM_COUNT] = {{"add", 3u},  {"move", 2u}, {"halt", 0u},
                                                {"pair", 2u}, {"open", 1u}, {"rest", 0u}};
static const RulesetName s_banks[2] = {{"wide", 1u}, {"narrow", 1u}};
static const RulesetName s_fixed[1] = {{"zero", 0u}};
static const RulesetSchema s_schema = {EMBED_NULL, EMBED_NULL, EMBED_NULL, s_forms, FORM_COUNT,
                                       s_banks,    2u,         s_fixed,    1u};

static Ruleset s_rules;

// `text` read by the core and stored in s_rules, as a caller of the reader does it. The result is how the read ended
static unsigned int read_text(const char *text, unsigned int length)
{
    RulesetFlat flat;
    ruleset_flat_schema(&s_schema, &flat);
    RulesetCoreRead read = {};
    read.schema = flat.schema;
    read.text = (const unsigned char *)text;
    read.text_length = length;
    ruleset_capacities(length, &read);
    RulesetMemory memory;
    const int sized = ruleset_memory_size(&memory, &read);
    check_that(sized, "the pool gives the memory of a read", "0");
    if (sized != 0)
    {
        ruleset_core_read(&read);
        ruleset_store(&read, text, &s_rules);
    }
    ruleset_memory_ended(&memory);
    ruleset_flat_ended(&flat);
    return read.end;
}

static unsigned int text_length(const char *text)
{
    return (unsigned int)EMBED_CALL(cellul.len, CatenaFinitaCfg, .src = text, .cap = PLATFORM_TEXT_TO_TERMINATOR);
}

// the form `form` holds exactly the `count` pieces at `pieces`, with `places` between them
static void check_form(unsigned int form, const char *const *pieces, unsigned int count, const unsigned int *places)
{
    const InstrTemplate *const made = &s_rules.forms[form];
    int same = made->placeholder_count == (count - 1u);
    for (unsigned int at = 0u; (same != 0) && (at < count); at += 1u)
    {
        same =
            same_text(made->pieces[at], pieces[at]) && ((at == 0u) || (made->placeholders[at - 1u] == places[at - 1u]));
    }
    check_that(same, "a form is its pieces and its places", s_forms[form].text);
}

static const char s_whole[] = "krs 1\n"
                              "# a comment\n"
                              "\n"
                              "ruleset demo\n"
                              "toolchain none\n"
                              "header inline\n"
                              "shared 1\n"
                              "write_ports 2\n"
                              "scalars 1\n"
                              "bank wide = w{n}\n"
                              "bank narrow = p{n}.x\n"
                              "form add to left right = ADD {to}, {left}, {right}, {zero}\\n\n"
                              "fixed zero = RZ\n"
                              "form move to from = \\tMOV {to}, {from}\\\\{wide:7}{wide:7} {odd}\n"
                              "nop halt\n"
                              "err open file\n"
                              "construct pair to from\n"
                              "move {wide:1} from\n"
                              "add to {wide:1} {narrow:2}\n"
                              "add to {wide:1} fixed9\n"
                              "end\n";

typedef struct
{
    PseudoOperandType type;
    unsigned int placeholder;
    unsigned int number;
} OperandWanted;

// what s_rules must hold after a read of s_whole
static void check_whole(const char *how)
{
    check_that(same_text(s_rules.error, ""), "a whole ruleset reads", s_rules.error);
    if (s_rules.cell == EMBED_NULL)
    {
        return;
    }
    check_that(same_text(s_rules.name, "demo") && same_text(s_rules.toolchain, "none") &&
                   same_text(s_rules.header, "inline") && same_text(s_rules.shared, "1") &&
                   same_text(s_rules.write_ports, "2") && same_text(s_rules.part, "") &&
                   (ruleset_scalars(&s_rules) == 1u),
               "the head gives each value", how);
    check_that(same_text(s_rules.banks[0].pieces[0], "w") && same_text(s_rules.banks[0].pieces[1], "") &&
                   same_text(s_rules.banks[1].pieces[0], "p") && same_text(s_rules.banks[1].pieces[1], ".x"),
               "a bank is cut at its number", how);
    check_that(same_text(s_rules.fixed[0], "RZ"), "a fixed register is its text", how);
    // the register zero stands in the last piece of add, though the file gives it after the form
    static const char *const s_add[4] = {"ADD ", ", ", ", ", ", RZ\n"};
    static const unsigned int s_add_places[3] = {0u, 1u, 2u};
    check_form(FORM_ADD, s_add, 4u, s_add_places);
    static const char *const s_move[5] = {"\tMOV ", ", ", "\\", "", " {odd}"};
    static const unsigned int s_move_places[4] = {0u, 1u, RULESET_CORE_SCRATCH_PLACEHOLDER(0u, 7u),
                                                  RULESET_CORE_SCRATCH_PLACEHOLDER(0u, 7u)};
    check_form(FORM_MOVE, s_move, 5u, s_move_places);
    check_that((s_rules.form_given[FORM_ADD] == RULESET_CORE_GIVEN) &&
                   (s_rules.form_given[FORM_HALT] == RULESET_CORE_GIVEN_NOP) &&
                   (s_rules.form_given[FORM_OPEN] == RULESET_CORE_GIVEN_ERR) &&
                   (s_rules.form_given[FORM_REST] == RULESET_CORE_NOT_GIVEN),
               "a form, a nop, an err and a form that is not there each have their mark", how);

    static const unsigned int s_line_forms[3] = {FORM_MOVE, FORM_ADD, FORM_ADD};
    static const unsigned int s_line_counts[3] = {2u, 3u, 3u};
    static const OperandWanted s_wanted[3][3] = {
        {{PSEUDO_SCRATCH, 0u, 1u}, {PSEUDO_PARAMETER, 1u, 0u}, {PSEUDO_TEXT, 0u, 0u}},
        {{PSEUDO_PARAMETER, 0u, 0u}, {PSEUDO_SCRATCH, 0u, 1u}, {PSEUDO_SCRATCH, 1u, 2u}},
        {{PSEUDO_PARAMETER, 0u, 0u}, {PSEUDO_SCRATCH, 0u, 1u}, {PSEUDO_TEXT, 0u, 0u}}};
    const Pseudo *const pair = &s_rules.constructs[FORM_PAIR];
    int same = (pair->line_count == 3u) && (s_rules.constructs[FORM_ADD].line_count == 0u);
    for (unsigned int line = 0u; (same != 0) && (line < 3u); line += 1u)
    {
        same =
            (pair->lines[line].form == s_line_forms[line]) && (pair->lines[line].argument_count == s_line_counts[line]);
        for (unsigned int at = 0u; (same != 0) && (at < s_line_counts[line]); at += 1u)
        {
            const PseudoOperand *const operand = &pair->lines[line].arguments[at];
            same = (operand->type == s_wanted[line][at].type) &&
                   (operand->placeholder == s_wanted[line][at].placeholder) &&
                   (operand->number == s_wanted[line][at].number);
        }
    }
    check_that(same && same_text(pair->lines[2].arguments[2].text, "fixed9"),
               "a construct is its lines, each with its arguments", how);
}

// the four words of scratch of each form of s_rules, for the three banks at `banks`
static void check_scratch(const unsigned int banks[3], const unsigned int wanted[FORM_COUNT][4], const char *how)
{
    RulesetFlatConstructs flat;
    const int flattened = ruleset_flat_constructs(&s_rules, &flat);
    check_that(flattened && (flat.line_count == 3u) && (flat.argument_count == 8u) && (flat.placeholder_count == 7u),
               "the constructs of a ruleset go flat", how);
    unsigned int scratch[4u * FORM_COUNT];
    unsigned char counted[FORM_COUNT];
    RulesetCoreFrame frames[FORM_COUNT];
    unsigned int taken_bank[8];
    unsigned int taken_number[8];
    RulesetCoreScratch arranged = {};
    ruleset_flat_constructs_at(&flat, (unsigned char *)flat.cell, &arranged);
    arranged.form_count = FORM_COUNT;
    arranged.scratch = scratch;
    arranged.counted = counted;
    arranged.frames = frames;
    arranged.taken_bank = taken_bank;
    arranged.taken_number = taken_number;
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        arranged.banks[at] = banks[at];
    }
    ruleset_core_scratch(&arranged);
    for (unsigned int form = 0u; form < FORM_COUNT; form += 1u)
    {
        int same = 1;
        for (unsigned int word = 0u; word < 4u; word += 1u)
        {
            same = same && (scratch[(4u * form) + word] == wanted[form][word]);
        }
        check_that(same, "a form takes the scratch that it names, and that of the forms that it writes",
                   s_forms[form].text);
    }
    ruleset_flat_constructs_ended(&flat);
}

#define CHECK_HEAD "ruleset a\ntoolchain b\nheader c\n"
#define CHECK_BANKS "bank wide = w{n}\nbank narrow = p{n}\n"
#define CHECK_MOVE "form move to from = M\n"
#define BANK_WRONG " is not one the code generator takes from, or is given twice or written wrong"
#define REGISTER_WRONG " is not one the code generator names, or is given twice or written wrong"
#define FORM_WRONG " is not one the code generator writes, takes other parameters, or is given twice or written wrong"
#define CONSTRUCT_WRONG " is not a form the code generator writes, takes other parameters, or is given twice"
#define LINE_WRONG ", which the file has not given before it or which takes other arguments"
#define SCRATCH_WRONG " of no bank the ruleset gives, or with no number"

typedef struct
{
    const char *text;
    const char *reason;
} BrokenFile;

static const BrokenFile s_broken[] = {
    {"krs 2\n", "line 1: it is not krs 1"},
    {"krs 1\nruleset a b\n", "line 2: ruleset is not one word given once"},
    {"krs 1\nruleset a\nruleset b\n", "line 3: ruleset is not one word given once"},
    {"krs 1\nheader = c\n", "line 2: header is not one word given once"},
    {"krs 1\nword x\n", "line 2: no entry is of the type word"},
    {"krs 1\nalone\n", "line 2: no entry is of the type alone"},
    {"krs 1\nbank other = x{n}\n", "line 2: the bank other" BANK_WRONG},
    {"krs 1\nbank wide = a\\q\n", "line 2: the bank wide" BANK_WRONG},
    {"krs 1\nbank wide\n", "line 2: the bank wide" BANK_WRONG},
    {"krs 1\n" CHECK_BANKS "bank wide = v{n}\n", "line 4: the bank wide" BANK_WRONG},
    {"krs 1\nfixed other = R1\n", "line 2: the register other" REGISTER_WRONG},
    {"krs 1\nfixed zero = RZ\nfixed zero = R0\n", "line 3: the register zero" REGISTER_WRONG},
    {"krs 1\nform other = x\n", "line 2: the form other" FORM_WRONG},
    {"krs 1\nform add to left = x\n", "line 2: the form add" FORM_WRONG},
    {"krs 1\nform add to left right = \n", "line 2: the form add" FORM_WRONG},
    {"krs 1\nform halt = \\\n", "line 2: the form halt" FORM_WRONG},
    {"krs 1\n" CHECK_MOVE CHECK_MOVE, "line 3: the form move" FORM_WRONG},
    {"krs 1\nnop add to\n", "line 2: the form add" FORM_WRONG},
    {"krs 1\nnop halt = x\n", "line 2: the form halt" FORM_WRONG},
    {"krs 1\nnop halt\nerr halt\n", "line 3: the form halt" FORM_WRONG},
    {"krs 1\nconstruct pair to\n", "line 2: the construct pair" CONSTRUCT_WRONG},
    {"krs 1\nconstruct other\n", "line 2: the construct other" CONSTRUCT_WRONG},
    {"krs 1\nconstruct pair to from\nend\n", "line 3: the construct pair has no lines"},
    {"krs 1\nconstruct pair to from\nadd a b c\n", "line 3: the construct pair writes add" LINE_WRONG},
    {"krs 1\nconstruct pair to from\npair to from\n", "line 3: the construct pair writes pair" LINE_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove to\n", "line 4: the construct pair writes move" LINE_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\n  \n", "line 4: the construct pair writes " LINE_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove {odd:1} from\n",
     "line 4: the construct pair takes a scratch register {odd:1}" SCRATCH_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove {wide:} from\n",
     "line 4: the construct pair takes a scratch register {wide:}" SCRATCH_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove {wide:1x} from\n",
     "line 4: the construct pair takes a scratch register {wide:1x}" SCRATCH_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove {wide:65536} from\n",
     "line 4: the construct pair takes a scratch register {wide:65536}" SCRATCH_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove {wide:100000} from\n",
     "line 4: the construct pair takes a scratch register {wide:100000}" SCRATCH_WRONG},
    {"krs 1\n" CHECK_MOVE "construct pair to from\nmove to from\n", "the construct pair has no end"},
    {"krs 1\n" CHECK_HEAD, "the bank wide is not given"},
    {"krs 1\n" CHECK_HEAD CHECK_BANKS, "the register zero is not given"},
    {"krs 1\nruleset a\nheader c\n" CHECK_BANKS "fixed zero = RZ\n", "its ruleset, toolchain or header is not named"},
    {"", "the bank wide is not given"},
};

static void check_path(char *path, const char *folder, const char *leaf)
{
    VerbaLinea line = mmgr_line_over(path, PLATFORM_PATH_BYTES);
    mmgr_line_put(&line, folder);
    mmgr_line_ch(&line, '/');
    mmgr_line_put(&line, leaf);
    (void)mmgr_line_finish(&line);
}

static int ends_with(const char *text, const char *end)
{
    const unsigned int length = text_length(text);
    const unsigned int end_length = text_length(end);
    return (length >= end_length) && same_text(&text[length - end_length], end);
}

// the files of a ruleset on the disk: its own, those of its part, and the .ksc beside it
static void check_files(const char *folder)
{
    char path[PLATFORM_PATH_BYTES];
    char beside[PLATFORM_PATH_BYTES];
    static char s_paths[RULESET_PATHS_MAX][PLATFORM_PATH_BYTES];
    static const char s_folds[] = "outside the block\n__krs__(\nnop halt\nerr open file)__krs__\nafter it\n";
    static const char s_own[] = "krs 1\nruleset demo";
    check_path(path, folder, "beside.krs");
    check_path(beside, folder, "beside.ksc");
    check_that(platform_file_written(path, s_own, sizeof(s_own) - 1u) &&
                   platform_file_written(beside, s_folds, sizeof(s_folds) - 1u),
               "the files of the check are written", path);
    check_that((ruleset_paths(&s_schema, path, s_paths) == 2u) && same_text(s_paths[1], beside),
               "a ruleset with a .ksc beside it has two files", s_paths[1]);
    PlatformText text;
    ruleset_text_begun(&text);
    s_rules.schema = &s_schema;
    check_that(ruleset_file(&s_rules, path, &text) && same_text(s_rules.path, path) &&
                   same_text(platform_text_bytes(&text), "krs 1\nruleset demo\n\nnop halt\nerr open file\n"),
               "the blocks of the .ksc follow the ruleset, each on lines of its own", platform_text_bytes(&text));
    platform_text_ended(&text);

    static const char s_parted[] = "krs 1\nruleset demo\npart sm_86 \n";
    check_path(path, folder, "parted.krs");
    check_that(platform_file_written(path, s_parted, sizeof(s_parted) - 1u) &&
                   (ruleset_paths(&s_schema, path, s_paths) == 3u) && ends_with(s_paths[1], "/sm_86.krs") &&
                   ends_with(s_paths[2], "/sm_86.kdm"),
               "a ruleset that names a part has the .krs and the .kdm of the part", s_paths[1]);
    ruleset_text_begun(&text);
    check_that(ruleset_file(&s_rules, path, &text) && (platform_text_size(&text) > (sizeof(s_parted) + 100ULL)) &&
                   (EMBED_CALL(cellul.find, CatenaFinitaCfg, .src = platform_text_bytes(&text) + 6,
                               .cap = PLATFORM_TEXT_TO_TERMINATOR, .other = "krs 1\n", .other_cap = 6u,
                               .ci = EMBED_FALSE) == EMBED_NULL),
               "the lines of the part follow the ruleset, with no second head", s_rules.error);
    platform_text_ended(&text);

    static const char s_unknown[] = "krs 1\npart no_such_part\n";
    check_path(path, folder, "unknown.krs");
    ruleset_text_begun(&text);
    check_that(platform_file_written(path, s_unknown, sizeof(s_unknown) - 1u) &&
                   (ruleset_file(&s_rules, path, &text) == 0) && ends_with(s_rules.error, " could not be opened"),
               "a part with no file is a refusal", s_rules.error);
    platform_text_ended(&text);
    check_path(path, folder, "absent");
    ruleset_text_begun(&text);
    check_that((ruleset_file(&s_rules, path, &text) == 0) && same_text(s_rules.error, "it could not be opened"),
               "a ruleset with no file is a refusal", s_rules.error);
    platform_text_ended(&text);
}

int program_main(int count, char **words)
{
    if (count != 2)
    {
        mmgr_line_put(platform_line_out(), "ruleset_flat_check <folder>\n");
        platform_line_out_ended();
        return 2;
    }
    s_rules.schema = &s_schema;
    s_rules.tier = PLATFORM_TIER_TEMPORARY;
    check_that(read_text(s_whole, sizeof(s_whole) - 1u) == RULESET_CORE_OK, "a whole ruleset ends well", "newlines");
    check_whole("newlines");
    static const unsigned int s_first[3] = {0u, 1u, 9u};
    static const unsigned int s_first_wanted[FORM_COUNT][4] = {{0u, 0u, 0u, 0u}, {1u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u},
                                                               {2u, 1u, 0u, 0u}, {0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}};
    check_scratch(s_first, s_first_wanted, "both banks");
    // the bank narrow is none of the three, and the fourth word says so
    static const unsigned int s_second[3] = {9u, 9u, 0u};
    static const unsigned int s_second_wanted[FORM_COUNT][4] = {{0u, 0u, 0u, 0u}, {0u, 0u, 1u, 0u}, {0u, 0u, 0u, 0u},
                                                                {0u, 0u, 2u, 1u}, {0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}};
    check_scratch(s_second, s_second_wanted, "one bank");
    static const unsigned int s_third[3] = {9u, 9u, 9u};
    static const unsigned int s_third_wanted[FORM_COUNT][4] = {{0u, 0u, 0u, 0u}, {0u, 0u, 0u, 1u}, {0u, 0u, 0u, 0u},
                                                               {0u, 0u, 0u, 1u}, {0u, 0u, 0u, 0u}, {0u, 0u, 0u, 0u}};
    check_scratch(s_third, s_third_wanted, "no bank");

    // the same file with a carriage return before each newline
    static char s_returns[2u * sizeof(s_whole)];
    VerbaLinea line = mmgr_line_over(s_returns, EMBED_SIZEOF(s_returns));
    for (const char *at = s_whole; *at != '\0';)
    {
        const embed_word length =
            EMBED_CALL(cellul.span_not, CatenaFinitaCfg, .src = at, .cap = PLATFORM_TEXT_TO_TERMINATOR, .other = "\n");
        (void)mmgr_line_put_n(&line, at, length);
        mmgr_line_put(&line, "\r\n");
        at += length + 1u;
    }
    const embed_word returns = mmgr_line_finish(&line);
    check_that((returns != 0u) && (read_text(s_returns, (unsigned int)returns) == RULESET_CORE_OK),
               "a whole ruleset ends well", "returns");
    check_whole("returns");

    for (unsigned int at = 0u; at < (sizeof(s_broken) / sizeof(s_broken[0])); at += 1u)
    {
        (void)read_text(s_broken[at].text, text_length(s_broken[at].text));
        check_that(same_text(s_rules.error, s_broken[at].reason), s_broken[at].reason, s_rules.error);
    }
    check_files(words[1]);
    ruleset_released(&s_rules);
    check_that((s_rules.cell == EMBED_NULL) && same_text(s_rules.name, "") && (ruleset_scalars(&s_rules) == 0u),
               "a ruleset that is released is empty", s_rules.name);

    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "ruleset_flat_check: ");
    mmgr_line_decimal(out, s_checks, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
