// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// test_catalog_store.c: a catalog's jobs made, found and copied, and the values of a job (catalog.c).
//
// The case of the values puts them in from a seed. It keeps its own list of each key, and the store must give that
// list. The case of the full catalog takes each store down to a size that the job does not fit.
#include "platform/owners.h"
#include "program/command_line/catalog.h"
#include "utils/test/support/suite.h"

#define ROOM 64u
#define TEXT_ROOM 4096u

typedef struct
{
    Catalog catalog;
    CatalogJob job[ROOM];
    Param param[ROOM];
    CatalogStep step[ROOM];
    Arg arg[ROOM];
    unsigned int list[ROOM];
    char text[TEXT_ROOM];
} Store;

static Store s_store;
static Store s_other;
static Values s_values;
static char s_long[VALUES_TEXT + 1u];

void setUp(void)
{
    cli_unity_begun();
}

void tearDown(void)
{
}

// `store` made empty, with room for the counts of `extent` and one job
static void begun(Store *store, const CatalogExtent *extent)
{
    EMBED_CALL(catalog_jobs_max.begin, CatalogJobsMaxCfg, .catalog = &store->catalog, .jobs = store->job,
               .jobs_max = 1u, .params = store->param, .params_max = extent->params, .steps = store->step,
               .steps_max = extent->steps, .request = store->arg, .args_max = extent->args, .lists = store->list,
               .lists_max = extent->lists, .text_out = store->text, .text_max = (unsigned int)extent->text);
}

static const CatalogExtent s_room = {ROOM, ROOM, ROOM, ROOM, TEXT_ROOM};

static const char *text_at(const Catalog *catalog, unsigned int text)
{
    return EMBED_CALL(catalog_text_table.at, CatalogTextCfg, .catalog_read = catalog, .text_u32 = text);
}

// a job with each kind of param, two steps, and an argument with words
static unsigned int job_made(Catalog *catalog)
{
    const unsigned int job =
        EMBED_CALL(catalog_id_group.job, CatalogIdGroupCfg, .catalog = catalog, .id = "build", .group = "builds",
                   .title = "Build it", .file = EMBED_NULL, .about = "What it does", .opens = "program");
    EMBED_CALL(catalog_choice_table.trace, CatalogChoiceCfg, .catalog = catalog);
    EMBED_CALL(catalog_key_type.param, CatalogKeyTypeCfg, .catalog = catalog, .key = "parts", .type = "many",
               .required = 0);
    EMBED_CALL(catalog_choice_table.choice, CatalogChoiceCfg, .catalog = catalog, .choice = "one");
    EMBED_CALL(catalog_choice_table.choice, CatalogChoiceCfg, .catalog = catalog, .choice = "two");
    EMBED_CALL(catalog_choice_table.words, CatalogChoiceCfg, .catalog = catalog);
    EMBED_CALL(catalog_text_program.step, CatalogTextProgramCfg, .catalog = catalog, .program = PROGRAM_BASH,
               .text = "build.sh", .tool_program = EMBED_NULL, .system = 0);
    EMBED_CALL(command_line_catalog_type.arg, CatalogTypeCfg, .catalog = catalog, .type_u32 = ARG_WHEN, .a = TRACE,
               .b = TRACE_VERBOSE);
    EMBED_CALL(catalog_word_table.word_text, CatalogWordCfg, .catalog = catalog, .word_text = "-v");
    EMBED_CALL(catalog_word_table.word_text, CatalogWordCfg, .catalog = catalog, .word_text = "-x");
    EMBED_CALL(catalog_text_program.step, CatalogTextProgramCfg, .catalog = catalog, .program = PROGRAM_TOOL,
               .text = "cargo", .tool_program = "rustc", .system = 1);
    EMBED_CALL(command_line_catalog_type.arg, CatalogTypeCfg, .catalog = catalog, .type_u32 = ARG_WORDS,
               .a = "arguments", .b = "", .c = "third", .d = "fourth", .separated = 1);
    return job;
}

// `catalog` holds the job of job_made at `job`
static void assert_job(const Catalog *catalog, unsigned int job)
{
    TEST_ASSERT_EQUAL_INT(0, catalog->full);
    const CatalogJob *const one = &catalog->job[job];
    TEST_ASSERT_EQUAL_STRING("build", text_at(catalog, one->id));
    TEST_ASSERT_EQUAL_STRING("builds", one->group);
    TEST_ASSERT_EQUAL_STRING("Build it", text_at(catalog, one->title));
    TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, one->file);
    TEST_ASSERT_EQUAL_STRING("", text_at(catalog, one->file));
    TEST_ASSERT_EQUAL_STRING("What it does", text_at(catalog, one->about));
    TEST_ASSERT_EQUAL_STRING("program", one->opens);
    TEST_ASSERT_EQUAL_UINT(3u, one->params);
    TEST_ASSERT_EQUAL_UINT(2u, one->steps);

    static const char *const s_keys[3] = {TRACE, "parts", "arguments"};
    static const char *const s_types[3] = {"choice", "many", "words"};
    // the first of a choice is its default, and no other type has one
    static const char *const s_fallbacks[3] = {TRACE_VERBOSE, "", ""};
    static const char *const s_choices[3][2] = {{TRACE_VERBOSE, TRACE_QUIET}, {"one", "two"}, {"", ""}};
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        const Param *const param = &catalog->param[one->param_first + at];
        TEST_ASSERT_EQUAL_STRING(s_keys[at], text_at(catalog, param->key));
        TEST_ASSERT_EQUAL_STRING(s_types[at], param->type);
        TEST_ASSERT_EQUAL_STRING(s_fallbacks[at], text_at(catalog, param->fallback));
        TEST_ASSERT_EQUAL_INT((at == 0u) ? 1 : 0, param->required);
        TEST_ASSERT_EQUAL_UINT((at < 2u) ? 2u : 0u, param->choices);
        for (unsigned int each = 0u; each < param->choices; each += 1u)
        {
            TEST_ASSERT_EQUAL_STRING(s_choices[at][each], text_at(catalog, catalog->list[param->first + each]));
        }
    }

    const CatalogStep *const first = &catalog->step[one->step_first];
    TEST_ASSERT_EQUAL_UINT(PROGRAM_BASH, first->program);
    TEST_ASSERT_EQUAL_STRING("build.sh", text_at(catalog, first->text));
    TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, first->tool_program);
    TEST_ASSERT_EQUAL_UINT(1u, first->args);
    const Arg *const when = &catalog->arg[first->first];
    TEST_ASSERT_EQUAL_UINT(ARG_WHEN, when->type);
    TEST_ASSERT_EQUAL_STRING(TRACE, text_at(catalog, when->text[0]));
    TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, when->text[2]);
    TEST_ASSERT_EQUAL_UINT(2u, when->words);
    TEST_ASSERT_EQUAL_STRING("-v", text_at(catalog, catalog->list[when->first]));
    TEST_ASSERT_EQUAL_STRING("-x", text_at(catalog, catalog->list[when->first + 1u]));

    const CatalogStep *const second = &catalog->step[one->step_first + 1u];
    TEST_ASSERT_EQUAL_STRING("rustc", text_at(catalog, second->tool_program));
    TEST_ASSERT_EQUAL_INT(1, second->system);
    const Arg *const words = &catalog->arg[second->first];
    TEST_ASSERT_EQUAL_STRING("fourth", text_at(catalog, words->text[3]));
    TEST_ASSERT_EQUAL_INT(1, words->separated);
    TEST_ASSERT_EQUAL_UINT(0u, words->words);
}

void test_a_job_holds_what_the_calls_put_on_it(void)
{
    begun(&s_store, &s_room);
    const unsigned int job = job_made(&s_store.catalog);
    TEST_ASSERT_EQUAL_UINT(0u, job);
    assert_job(&s_store.catalog, job);
    TEST_ASSERT_EQUAL_UINT(0u,
                           EMBED_CALL(catalog_id.find, CatalogIdCfg, .catalog_read = &s_store.catalog, .id = "build"));
    TEST_ASSERT_EQUAL_UINT(CATALOG_NONE,
                           EMBED_CALL(catalog_id.find, CatalogIdCfg, .catalog_read = &s_store.catalog, .id = "buil"));
    TEST_ASSERT_EQUAL_STRING("", text_at(&s_store.catalog, s_store.catalog.used));
}

void test_a_copy_fits_the_extent_of_its_job_and_nothing_smaller(void)
{
    begun(&s_store, &s_room);
    const unsigned int job = job_made(&s_store.catalog);
    CatalogExtent extent;
    catalog_job_extent(&(CatalogFromIndexCfg){.from = &s_store.catalog, .index = job, .extent = &extent});
    begun(&s_other, &extent);
    const unsigned int copied =
        catalog_copy(&(CatalogFromCfg){.from = &s_store.catalog, .index = job, .to = &s_other.catalog});
    TEST_ASSERT_EQUAL_UINT(0u, copied);
    assert_job(&s_other.catalog, copied);
    TEST_ASSERT_EQUAL_UINT(extent.params, s_other.catalog.params);
    TEST_ASSERT_EQUAL_UINT(extent.steps, s_other.catalog.steps);
    TEST_ASSERT_EQUAL_UINT(extent.args, s_other.catalog.args);
    TEST_ASSERT_EQUAL_UINT(extent.lists, s_other.catalog.lists);
    TEST_ASSERT_LESS_OR_EQUAL_UINT64(extent.text, s_other.catalog.used);
    // the second job past the room of one, and then each store one short of what the job takes
    TEST_ASSERT_EQUAL_UINT(
        CATALOG_NONE, catalog_copy(&(CatalogFromCfg){.from = &s_store.catalog, .index = job, .to = &s_other.catalog}));
    const unsigned int used = s_other.catalog.used;
    for (unsigned int each = 0u; each < 5u; each += 1u)
    {
        CatalogExtent less = extent;
        less.params -= (each == 0u) ? 1u : 0u;
        less.steps -= (each == 1u) ? 1u : 0u;
        less.args -= (each == 2u) ? 1u : 0u;
        less.lists -= (each == 3u) ? 1u : 0u;
        less.text = (each == 4u) ? (used - 1ULL) : less.text;
        begun(&s_other, &less);
        TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, catalog_copy(&(CatalogFromCfg){
                                                 .from = &s_store.catalog, .index = job, .to = &s_other.catalog}));
        TEST_ASSERT_EQUAL_INT(1, s_other.catalog.full);
    }
}

void test_a_part_with_nothing_to_go_on_fills_the_catalog(void)
{
    for (unsigned int each = 0u; each < 5u; each += 1u)
    {
        begun(&s_store, &s_room);
        Catalog *const catalog = &s_store.catalog;
        switch (each)
        {
        case 0u:
            EMBED_CALL(catalog_key_type.param, CatalogKeyTypeCfg, .catalog = catalog, .key = "key", .type = "file");
            break;
        case 1u:
            EMBED_CALL(catalog_choice_table.choice, CatalogChoiceCfg, .catalog = catalog, .choice = "one");
            break;
        case 2u:
            EMBED_CALL(catalog_text_program.step, CatalogTextProgramCfg, .catalog = catalog, .text = "step");
            break;
        case 3u:
            EMBED_CALL(command_line_catalog_type.arg, CatalogTypeCfg, .catalog = catalog, .a = "arg");
            break;
        default:
            EMBED_CALL(catalog_word_table.word_text, CatalogWordCfg, .catalog = catalog, .word_text = "word");
            break;
        }
        TEST_ASSERT_EQUAL_INT(1, catalog->full);
        TEST_ASSERT_EQUAL_UINT(0u, catalog->params + catalog->steps + catalog->args + catalog->lists);
    }
}

void test_a_catalog_of_the_pool_keeps_its_cell_as_it_empties(void)
{
    static Catalog s_catalog;
    cli_unity_pool_filled(g_checks_owner);
    EMBED_CALL(catalog_cells.take, CatalogCellsCfg, .catalog = &s_catalog, .cells = g_checks_owner, .jobs_max = 2u);
    cli_unity_pool_emptied();
    TEST_ASSERT_EQUAL_INT(1, s_catalog.full);
    TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, job_made(&s_catalog));

    EMBED_CALL(catalog_cells.take, CatalogCellsCfg, .catalog = &s_catalog, .cells = g_checks_owner, .jobs_max = 2u);
    TEST_ASSERT_EQUAL_INT(0, s_catalog.full);
    for (unsigned int turn = 0u; turn < 2u; turn += 1u)
    {
        assert_job(&s_catalog, job_made(&s_catalog));
        assert_job(&s_catalog, job_made(&s_catalog));
        TEST_ASSERT_EQUAL_UINT(CATALOG_NONE, job_made(&s_catalog));
        TEST_ASSERT_EQUAL_INT(1, s_catalog.full);
        EMBED_CALL(catalog_cells.emptied, CatalogCellsCfg, .catalog = &s_catalog);
        TEST_ASSERT_EQUAL_UINT(0u, s_catalog.jobs);
        TEST_ASSERT_EQUAL_INT(0, s_catalog.full);
        TEST_ASSERT_EQUAL_PTR(g_checks_owner, s_catalog.cells);
    }
    g_platform_guard->buf_release(s_catalog.job, g_checks_owner);
}

// ---- the values of a job ----

static void value_put(const char *key, const char *value)
{
    EMBED_CALL(catalog_key_values.values_append, CatalogKeyValuesCfg, .values_out = &s_values, .key = key,
               .value = value);
}

static const unsigned int *values_of(const char *key, unsigned int *count)
{
    return EMBED_CALL(catalog_key.values_get, CatalogKeyCfg, .values = &s_values, .key = key, .count = count);
}

void test_the_values_of_a_key_come_back_in_their_order(void)
{
    static const char *const s_keys[4] = {"a", "ab", "b", "longer"};
    static const char *const s_puts[5] = {"", "1", "two", "3", "four"};
    unsigned int held[4][40];
    unsigned int counts[4] = {0u, 0u, 0u, 0u};
    unsigned int seed = 3u;
    EMBED_CALL(catalog_key_values.values_begin, CatalogKeyValuesCfg, .values_out = &s_values);
    for (unsigned int turn = 0u; turn < 40u; turn += 1u)
    {
        seed = (seed * 1103515245u) + 12345u;
        const unsigned int key = (seed >> 16u) % 4u;
        const unsigned int put = (seed >> 20u) % 5u;
        value_put(s_keys[key], s_puts[put]);
        held[key][counts[key]] = put;
        counts[key] += 1u;
        for (unsigned int each = 0u; each < 4u; each += 1u)
        {
            unsigned int count = 99u;
            const unsigned int *const items = values_of(s_keys[each], &count);
            TEST_ASSERT_EQUAL_UINT(counts[each], count);
            TEST_ASSERT_TRUE((items == EMBED_NULL) == (counts[each] == 0u));
            for (unsigned int at = 0u; at < count; at += 1u)
            {
                TEST_ASSERT_EQUAL_STRING(s_puts[held[each][at]], command_line_values_at(&(CatalogTextValuesCfg){
                                                                     .text_u32 = items[at], .values = &s_values}));
            }
            const char *const first =
                command_line_values_first(&(CatalogKeyCfg){.values = &s_values, .key = s_keys[each]});
            if (counts[each] == 0u)
            {
                TEST_ASSERT_NULL(first);
            }
            else
            {
                TEST_ASSERT_EQUAL_STRING(s_puts[held[each][0]], first);
            }
        }
    }
}

void test_values_past_a_bound_are_not_put(void)
{
    unsigned int count = 0u;
    // a key that takes its whole room with its end, and one a byte longer
    EMBED_CALL(catalog_key_values.values_begin, CatalogKeyValuesCfg, .values_out = &s_values);
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_long, .bytes = VALUES_TEXT, .val = 'k');
    value_put(&s_long[VALUES_TEXT - NAME_MAX_LEN], "past");
    TEST_ASSERT_EQUAL_UINT(0u, s_values.keys);
    value_put(&s_long[(VALUES_TEXT - NAME_MAX_LEN) + 1u], "whole");
    TEST_ASSERT_EQUAL_UINT(1u, s_values.keys);
    TEST_ASSERT_NOT_NULL(values_of(&s_long[(VALUES_TEXT - NAME_MAX_LEN) + 1u], &count));
    // a value past the room of the texts
    value_put("text", s_long);
    TEST_ASSERT_NULL(values_of("text", &count));

    // more keys than the store has
    EMBED_CALL(catalog_key_values.values_begin, CatalogKeyValuesCfg, .values_out = &s_values);
    for (unsigned int each = 0u; each <= VALUES_KEYS; each += 1u)
    {
        const char key[3] = {(char)('A' + (each / 26u)), (char)('a' + (each % 26u)), '\0'};
        value_put(key, "v");
    }
    TEST_ASSERT_EQUAL_UINT(VALUES_KEYS, s_values.keys);
    // a key that is there still takes a value, up to the count of all values
    for (unsigned int each = 0u; each < VALUES_ITEMS; each += 1u)
    {
        value_put("Aa", "w");
    }
    TEST_ASSERT_EQUAL_UINT(VALUES_ITEMS, s_values.items);
    (void)values_of("Aa", &count);
    TEST_ASSERT_EQUAL_UINT((VALUES_ITEMS - VALUES_KEYS) + 1u, count);
    TEST_ASSERT_EQUAL_STRING("v", command_line_values_first(&(CatalogKeyCfg){.values = &s_values, .key = "Ab"}));
}
