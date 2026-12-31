// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// pdf_colors.c: the color spaces and the functions of a PDF file, as sections 7.10 and 8.6 of ISO 32000 give them. A
// space of an ICC profile takes the device space of its count of components. A tint of one or more inks goes through
// its function into the space under it. A function samples a table, raises a power, joins other functions, or runs a
// small program on a stack
#include "pdf_internal.h"

#include "base/arith/arith.h"

// the most numbers of a function's stack, the deepest blocks of its program, and the most inputs of a table
#define COLOR_STACK 100u
#define COLOR_BLOCKS 32u
#define COLOR_INPUTS 4u
#define COLOR_FUNCTIONS 8u

// ---- the functions ----

// `value` from the bounds `from` to the bounds `to`, each a least and a most
static float mapped(float value, float from_least, float from_most, float to_least, float to_most)
{
    const float span = from_most - from_least;
    return (span == 0.0f) ? to_least : to_least + (((value - from_least) * (to_most - to_least)) / span);
}

// the sample `at` of `bits` bits in the `size` bytes of `bytes`, from 0 to 1
static float table_sample(const unsigned char *bytes, unsigned long long size, unsigned long long at, unsigned int bits)
{
    const unsigned long long first = at * bits;
    unsigned long long value = 0ULL;
    for (unsigned int bit = 0u; bit < bits; bit += 1u)
    {
        const unsigned long long place = first + bit;
        const unsigned int one = ((place >> 3u) < size)
                                     ? (((unsigned int)bytes[place >> 3u] >> (7u - (unsigned int)(place & 7ULL))) & 1u)
                                     : 0u;
        value = (value << 1u) | one;
    }
    // a sample is at most 32 bits
    return (float)((double)value / (double)((1ULL << bits) - 1ULL));
}

// a table of samples: the value between the samples about the inputs, each input's two weighed by its place
static unsigned int function_table(PdfDocument *document, PdfValue function, const float *in, const float *domain,
                                   unsigned int inputs, const float *range, unsigned int outputs, float *out)
{
    const unsigned int cells = document->cells;
    const unsigned char *bytes = EMBED_NULL;
    unsigned long long size = 0ULL;
    const long long depth = pdf_whole(pdf_key(document, function, "BitsPerSample"), 8LL);
    float counts[COLOR_INPUTS] = {0.0f};
    if ((inputs > COLOR_INPUTS) || (depth < 1LL) || (depth > 32LL) ||
        (pdf_numbers(document, pdf_key(document, function, "Size"), counts, inputs) != inputs) ||
        (pdf_stream(document, function, &bytes, &size) != PDF_STREAM_BYTES))
    {
        return 0u;
    }
    float encode[2u * COLOR_INPUTS];
    float decode[2u * PDF_COMPONENTS];
    const unsigned int encoded = pdf_numbers(document, pdf_key(document, function, "Encode"), encode, 2u * inputs);
    const unsigned int decoded = pdf_numbers(document, pdf_key(document, function, "Decode"), decode, 2u * outputs);
    unsigned long long low[COLOR_INPUTS];
    float share[COLOR_INPUTS];
    for (unsigned int input = 0u; input < inputs; input += 1u)
    {
        const float last = arith_max_f32(counts[input] - 1.0f, 0.0f);
        const float least = (encoded == (2u * inputs)) ? encode[2u * input] : 0.0f;
        const float most = (encoded == (2u * inputs)) ? encode[(2u * input) + 1u] : last;
        const float place =
            arith_clamp_f32(mapped(in[input], domain[2u * input], domain[(2u * input) + 1u], least, most), 0.0f, last);
        // the clamp keeps the place among the samples
        low[input] = (unsigned long long)place;
        share[input] = place - (float)low[input];
    }
    for (unsigned int output = 0u; output < outputs; output += 1u)
    {
        float sum = 0.0f;
        for (unsigned int corner = 0u; corner < (1u << inputs); corner += 1u)
        {
            float weight = 1.0f;
            unsigned long long at = 0ULL;
            unsigned long long stride = 1ULL;
            for (unsigned int input = 0u; input < inputs; input += 1u)
            {
                const unsigned int upper = (corner >> input) & 1u;
                weight *= (upper != 0u) ? share[input] : (1.0f - share[input]);
                at += (low[input] + upper) * stride;
                // a count of samples is a small whole number
                stride *= (unsigned long long)arith_max_f32(counts[input], 1.0f);
            }
            sum += (weight > 0.0f) ? weight * table_sample(bytes, size, (at * outputs) + output, (unsigned int)depth)
                                   : 0.0f;
        }
        const float least = (decoded == (2u * outputs)) ? decode[2u * output] : range[2u * output];
        const float most = (decoded == (2u * outputs)) ? decode[(2u * output) + 1u] : range[(2u * output) + 1u];
        out[output] = least + (sum * (most - least));
    }
    pdf_let(document, cells);
    return outputs;
}

// A list in the text of a function: the place of its first bracket, and the place past its last one
typedef struct
{
    unsigned long long at;
    unsigned long long end;
} FunctionNest;

// A text of functions with its lists in the order of their places. A function can lie in the text of another at any
// depth. A read that knows the end of each list goes past it in one step, and thus reads each byte of the text once
typedef struct
{
    PdfValue text;
    FunctionNest *nest;
    unsigned long long count;
} FunctionText;

// The count of the lists in `text`. Where `nest` is not EMBED_NULL, each list also goes into it. While a list is open,
// its end holds the count of the lists up to the one around it. The lists thus need no stack
static unsigned long long nests_read(PdfValue text, FunctionNest *nest)
{
    PdfValue cursor = text;
    PdfValue token;
    unsigned long long count = 0ULL;
    unsigned long long open = 0ULL;
    unsigned int kind = pdf_token(&cursor, 0, &token);
    while (kind != PDF_TOKEN_END)
    {
        if ((kind == PDF_TOKEN_ARRAY) || (kind == PDF_TOKEN_DICTIONARY))
        {
            if (nest != EMBED_NULL)
            {
                nest[count] = (FunctionNest){token.at, open};
            }
            count += 1ULL;
            open = count;
        }
        else if (((kind == PDF_TOKEN_ARRAY_END) || (kind == PDF_TOKEN_DICTIONARY_END)) && (nest != EMBED_NULL) &&
                 (open != 0ULL))
        {
            const unsigned long long around = nest[open - 1ULL].end;
            nest[open - 1ULL].end = cursor.at;
            open = around;
        }
        kind = pdf_token(&cursor, 0, &token);
    }
    while ((nest != EMBED_NULL) && (open != 0ULL))
    {
        const unsigned long long around = nest[open - 1ULL].end;
        nest[open - 1ULL].end = text.end;
        open = around;
    }
    return count;
}

// `text` taken as the text of functions, its lists in a cell of the document. The cells past the first `cells` go back
// before. 1, or 0 where the pool cannot meet the cell
static int function_text_taken(PdfDocument *document, FunctionText *functions, PdfValue text, unsigned int cells)
{
    pdf_let(document, cells);
    functions->text = text;
    functions->count = nests_read(text, EMBED_NULL);
    functions->nest = pdf_taken(document, functions->count * EMBED_SIZEOF(FunctionNest));
    if (functions->nest == EMBED_NULL)
    {
        return 0;
    }
    (void)nests_read(text, functions->nest);
    return 1;
}

// whether `value` lies in the text of `functions`
static int function_text_holds(const FunctionText *functions, PdfValue value)
{
    return (value.bytes == functions->text.bytes) && (value.at >= functions->text.at) &&
           (value.end <= functions->text.end);
}

// the next value of `cursor` in the text, as pdf_value_next gives it. A list goes past in one step
static unsigned int function_value_next(const FunctionText *functions, PdfValue *cursor, PdfValue *value)
{
    const unsigned int kind = pdf_token(cursor, 1, value);
    if ((kind != PDF_TOKEN_ARRAY) && (kind != PDF_TOKEN_DICTIONARY))
    {
        return kind;
    }
    unsigned long long low = 0ULL;
    unsigned long long high = functions->count;
    while (low < high)
    {
        const unsigned long long middle = low + ((high - low) / 2ULL);
        const int before = functions->nest[middle].at < value->at;
        low = before ? (middle + 1ULL) : low;
        high = before ? high : middle;
    }
    const int known = (low < functions->count) && (functions->nest[low].at == value->at);
    value->end = known ? functions->nest[low].end : cursor->end;
    cursor->at = value->end;
    return kind;
}

// The entries of a function that the walk of the joined functions reads, each resolved, or no value
enum
{
    FUNCTION_DOMAIN,
    FUNCTION_RANGE,
    FUNCTION_KIND,
    FUNCTION_PARTS,
    FUNCTION_BOUNDS,
    FUNCTION_ENCODE,
    FUNCTION_KEYS
};

// the entries of `function`, which lies in the text, into `entry` in one read. The first of two of one name counts
static void function_entries(PdfDocument *document, const FunctionText *functions, PdfValue function,
                             PdfValue entry[FUNCTION_KEYS])
{
    static const char *const s_names[FUNCTION_KEYS] = {"Domain",    "Range",  "FunctionType",
                                                       "Functions", "Bounds", "Encode"};
    memor.set(&(MemoriaCfg){.dst = entry, .val = 0, .bytes = FUNCTION_KEYS * EMBED_SIZEOF(entry[0])});
    PdfValue cursor = pdf_walk(function);
    PdfValue name;
    PdfValue value;
    int more = cursor.bytes != EMBED_NULL;
    while (more && (function_value_next(functions, &cursor, &name) == PDF_TOKEN_NAME))
    {
        const unsigned int kind = function_value_next(functions, &cursor, &value);
        more = (kind != PDF_TOKEN_END) && (kind != PDF_TOKEN_DICTIONARY_END);
        for (unsigned int key = 0u; more && (key < FUNCTION_KEYS); key += 1u)
        {
            if ((entry[key].bytes == EMBED_NULL) && pdf_named(name, s_names[key]))
            {
                entry[key] = pdf_resolved(document, value);
            }
        }
    }
}

// The part of a joined function of the entries `entry` that takes the input `*in`: the one whose bounds hold it. `*in`
// goes to the bounds that the part encodes. The answer is no value where the function has no such part
static PdfValue function_part(PdfDocument *document, FunctionText *functions, const PdfValue entry[FUNCTION_KEYS],
                              unsigned int cells, float *in, const float *domain)
{
    float bounds[PDF_COMPONENTS] = {0.0f};
    float encode[2u * PDF_COMPONENTS] = {0.0f};
    PdfValue parts[PDF_COMPONENTS];
    // the list of the parts can be an object of its own
    if ((pdf_kind(entry[FUNCTION_PARTS]) != PDF_TOKEN_ARRAY) ||
        (!function_text_holds(functions, entry[FUNCTION_PARTS]) &&
         !function_text_taken(document, functions, entry[FUNCTION_PARTS], cells)))
    {
        return (PdfValue){0};
    }
    PdfValue cursor = pdf_walk(entry[FUNCTION_PARTS]);
    PdfValue value;
    unsigned int count = 0u;
    unsigned int kind = function_value_next(functions, &cursor, &value);
    while ((kind != PDF_TOKEN_END) && (kind != PDF_TOKEN_ARRAY_END))
    {
        if (count == PDF_COMPONENTS)
        {
            return (PdfValue){0};
        }
        parts[count] = value;
        count += 1u;
        kind = function_value_next(functions, &cursor, &value);
    }
    if (count == 0u)
    {
        return (PdfValue){0};
    }
    (void)pdf_numbers(document, entry[FUNCTION_BOUNDS], bounds, count - 1u);
    (void)pdf_numbers(document, entry[FUNCTION_ENCODE], encode, 2u * count);
    unsigned int part = 0u;
    while (((part + 1u) < count) && (*in >= bounds[part]))
    {
        part += 1u;
    }
    const float least = (part == 0u) ? domain[0] : bounds[part - 1u];
    const float most = ((part + 1u) == count) ? domain[1] : bounds[part];
    *in = mapped(*in, least, most, encode[2u * part], encode[(2u * part) + 1u]);
    return pdf_resolved(document, parts[part]);
}

// The words of a function's program, in the order of their bytes for a search by halves
static const char *const s_words[] = {"abs",   "add",   "and", "atan", "bitshift", "ceiling", "copy",     "cos",
                                      "cvi",   "cvr",   "div", "dup",  "eq",       "exch",    "exp",      "false",
                                      "floor", "ge",    "gt",  "idiv", "index",    "le",      "ln",       "log",
                                      "lt",    "mod",   "mul", "ne",   "neg",      "not",     "or",       "pop",
                                      "roll",  "round", "sin", "sqrt", "sub",      "true",    "truncate", "xor"};
enum
{
    WORD_ABS,
    WORD_ADD,
    WORD_AND,
    WORD_ATAN,
    WORD_BITSHIFT,
    WORD_CEILING,
    WORD_COPY,
    WORD_COS,
    WORD_CVI,
    WORD_CVR,
    WORD_DIV,
    WORD_DUP,
    WORD_EQ,
    WORD_EXCH,
    WORD_EXP,
    WORD_FALSE,
    WORD_FLOOR,
    WORD_GE,
    WORD_GT,
    WORD_IDIV,
    WORD_INDEX,
    WORD_LE,
    WORD_LN,
    WORD_LOG,
    WORD_LT,
    WORD_MOD,
    WORD_MUL,
    WORD_NE,
    WORD_NEG,
    WORD_NOT,
    WORD_OR,
    WORD_POP,
    WORD_ROLL,
    WORD_ROUND,
    WORD_SIN,
    WORD_SQRT,
    WORD_SUB,
    WORD_TRUE,
    WORD_TRUNCATE,
    WORD_XOR,
    WORDS
};

// the place of the word `word` in s_words, WORDS where it is none of them
static unsigned int word_found(PdfValue word)
{
    unsigned int low = 0u;
    unsigned int high = WORDS;
    const unsigned long long length = word.end - word.at;
    while (low < high)
    {
        const unsigned int middle = low + ((high - low) / 2u);
        const unsigned long long known = cellul.len(&(CatenaFinitaCfg){.src = s_words[middle], .cap = 16u});
        const embed_iword order = memor.cmp(&(MemoriaCfg){
            .src = s_words[middle], .other = word.bytes + word.at, .bytes = (known < length) ? known : length});
        if ((order == 0) && (known == length))
        {
            return middle;
        }
        if ((order < 0) || ((order == 0) && (known < length)))
        {
            low = middle + 1u;
        }
        else
        {
            high = middle;
        }
    }
    return WORDS;
}

// the stack of a function's program
typedef struct
{
    float value[COLOR_STACK];
    unsigned int count;
} ColorStack;

static void stack_put(ColorStack *stack, float value)
{
    if (stack->count < COLOR_STACK)
    {
        stack->value[stack->count] = value;
        stack->count += 1u;
    }
}

static float stack_taken(ColorStack *stack)
{
    if (stack->count == 0u)
    {
        return 0.0f;
    }
    stack->count -= 1u;
    return stack->value[stack->count];
}

// the last `count` numbers of the stack moved up by `by` places, round
static void stack_rolled(ColorStack *stack, long long count, long long by)
{
    float moved[COLOR_STACK];
    if ((count <= 0LL) || (count > (long long)stack->count))
    {
        return;
    }
    float *const from = stack->value + (stack->count - (unsigned int)count);
    for (long long at = 0LL; at < count; at += 1LL)
    {
        moved[(((at + by) % count) + count) % count] = from[at];
    }
    memor.cpy(&(MemoriaCfg){.dst = from, .src = moved, .bytes = (unsigned long long)count * EMBED_SIZEOF(float)});
}

// the answer of a word that compares `first` to `last`, 1 or 0, or that joins their bits. WORD_XOR is the last of them
static float word_compared(unsigned int word, float first, float last)
{
    // the whole numbers of a program are small
    const long long first_whole = (long long)first;
    const long long last_whole = (long long)last;
    switch (word)
    {
    case WORD_EQ:
        return (first == last) ? 1.0f : 0.0f;
    case WORD_NE:
        return (first != last) ? 1.0f : 0.0f;
    case WORD_GE:
        return (first >= last) ? 1.0f : 0.0f;
    case WORD_GT:
        return (first > last) ? 1.0f : 0.0f;
    case WORD_LE:
        return (first <= last) ? 1.0f : 0.0f;
    case WORD_LT:
        return (first < last) ? 1.0f : 0.0f;
    case WORD_AND:
        return (float)(first_whole & last_whole);
    case WORD_OR:
        return (float)(first_whole | last_whole);
    default:
        return (float)(first_whole ^ last_whole);
    }
}

// the word `word` run on the stack
static void word_run(ColorStack *stack, unsigned int word)
{
    static const float s_degree = 0.017453293f;
    // a word that takes two numbers takes the second first
    const int single = (word == WORD_ABS) || (word == WORD_CEILING) || (word == WORD_COPY) || (word == WORD_COS) ||
                       (word == WORD_CVI) || (word == WORD_CVR) || (word == WORD_DUP) || (word == WORD_FLOOR) ||
                       (word == WORD_INDEX) || (word == WORD_LN) || (word == WORD_LOG) || (word == WORD_NEG) ||
                       (word == WORD_NOT) || (word == WORD_POP) || (word == WORD_ROUND) || (word == WORD_SIN) ||
                       (word == WORD_SQRT) || (word == WORD_TRUNCATE);
    if ((word == WORD_TRUE) || (word == WORD_FALSE))
    {
        stack_put(stack, (word == WORD_TRUE) ? 1.0f : 0.0f);
        return;
    }
    const float last = stack_taken(stack);
    const float first = single ? 0.0f : stack_taken(stack);
    // the whole numbers of a program are small
    const long long last_whole = (long long)last;
    const long long first_whole = (long long)first;
    switch (word)
    {
    case WORD_ABS:
        stack_put(stack, arith_abs_f32(last));
        break;
    case WORD_ADD:
        stack_put(stack, first + last);
        break;
    case WORD_ATAN: {
        const float angle = arith_atan2_f32(first, last) / s_degree;
        stack_put(stack, (angle < 0.0f) ? angle + 360.0f : angle);
        break;
    }
    case WORD_BITSHIFT: {
        const long long by = (last_whole > 31LL) ? 31LL : ((last_whole < -31LL) ? -31LL : last_whole);
        stack_put(stack, (float)((by >= 0LL) ? first_whole * (1LL << by) : first_whole / (1LL << -by)));
        break;
    }
    case WORD_CEILING:
        stack_put(stack, arith_ceil_f32(last));
        break;
    case WORD_COPY:
        if ((last_whole > 0LL) && (last_whole <= (long long)stack->count))
        {
            const unsigned int from = stack->count - (unsigned int)last_whole;
            for (unsigned int at = 0u; at < (unsigned int)last_whole; at += 1u)
            {
                stack_put(stack, stack->value[from + at]);
            }
        }
        break;
    case WORD_COS:
        stack_put(stack, arith_cos_f32(last * s_degree));
        break;
    case WORD_CVI:
    case WORD_TRUNCATE:
        stack_put(stack, (float)last_whole);
        break;
    case WORD_CVR:
        stack_put(stack, last);
        break;
    case WORD_DIV:
        stack_put(stack, (last != 0.0f) ? first / last : 0.0f);
        break;
    case WORD_DUP:
        stack_put(stack, last);
        stack_put(stack, last);
        break;
    case WORD_EXCH:
        stack_put(stack, last);
        stack_put(stack, first);
        break;
    case WORD_EXP:
        stack_put(stack, arith_pow_f32(first, last));
        break;
    case WORD_FLOOR:
        stack_put(stack, arith_floor_f32(last));
        break;
    case WORD_IDIV:
        stack_put(stack, (last_whole != 0LL) ? (float)(first_whole / last_whole) : 0.0f);
        break;
    case WORD_INDEX:
        stack_put(stack, ((last_whole >= 0LL) && (last_whole < (long long)stack->count))
                             ? stack->value[stack->count - 1u - (unsigned int)last_whole]
                             : 0.0f);
        break;
    case WORD_LN:
        stack_put(stack, (last > 0.0f) ? arith_log_f32(last) : 0.0f);
        break;
    case WORD_LOG:
        stack_put(stack, (last > 0.0f) ? arith_log_f32(last) / 2.30258509f : 0.0f);
        break;
    case WORD_MOD:
        stack_put(stack, (last_whole != 0LL) ? (float)(first_whole % last_whole) : 0.0f);
        break;
    case WORD_MUL:
        stack_put(stack, first * last);
        break;
    case WORD_NEG:
        stack_put(stack, -last);
        break;
    case WORD_NOT:
        stack_put(stack, (last == 0.0f) ? 1.0f : 0.0f);
        break;
    case WORD_POP:
        break;
    case WORD_ROLL:
        stack_rolled(stack, first_whole, last_whole);
        break;
    case WORD_ROUND:
        stack_put(stack, arith_floor_f32(last + 0.5f));
        break;
    case WORD_SIN:
        stack_put(stack, arith_sin_f32(last * s_degree));
        break;
    case WORD_SQRT:
        stack_put(stack, (last > 0.0f) ? arith_root_f32(last) : 0.0f);
        break;
    case WORD_SUB:
        stack_put(stack, first - last);
        break;
    default:
        stack_put(stack, word_compared(word, first, last));
        break;
    }
}

// the block of a program whose brace opens at `cursor` passed, and its inside given
static PdfValue block_passed(PdfValue *cursor)
{
    PdfValue token;
    PdfValue inside = *cursor;
    unsigned int depth = 1u;
    while ((depth != 0u) && (pdf_token(cursor, 0, &token) != PDF_TOKEN_END))
    {
        const unsigned int byte = token.bytes[token.at];
        depth += (byte == '{') ? 1u : 0u;
        depth -= (byte == '}') ? 1u : 0u;
        inside.end = token.at;
    }
    return inside;
}

// the program `block` run on the stack, `depth` blocks deep
static void block_run(ColorStack *stack, PdfValue block, unsigned int depth)
{
    PdfValue token;
    // the last two blocks that no word took yet
    PdfValue held[2] = {{0}, {0}};
    unsigned int kind = pdf_token(&block, 0, &token);
    for (; kind != PDF_TOKEN_END; kind = pdf_token(&block, 0, &token))
    {
        if (kind == PDF_TOKEN_NUMBER)
        {
            stack_put(stack, pdf_number(token, 0.0f));
        }
        else if (token.bytes[token.at] == '{')
        {
            held[0] = held[1];
            held[1] = block_passed(&block);
        }
        else if (pdf_worded(token, "if") || pdf_worded(token, "ifelse"))
        {
            const int both = pdf_worded(token, "ifelse");
            const int holds = stack_taken(stack) != 0.0f;
            const PdfValue chosen = holds ? held[both ? 0 : 1] : (both ? held[1] : (PdfValue){0});
            if ((chosen.bytes != EMBED_NULL) && (depth < COLOR_BLOCKS))
            {
                block_run(stack, chosen, depth + 1u);
            }
        }
        else
        {
            const unsigned int word = word_found(token);
            if (word != WORDS)
            {
                word_run(stack, word);
            }
        }
    }
}

// a function that a program gives: the inputs on the stack, and the last numbers of the stack after it
static unsigned int function_program(PdfDocument *document, PdfValue function, const float *in, unsigned int inputs,
                                     unsigned int outputs, float *out)
{
    const unsigned int cells = document->cells;
    const unsigned char *bytes = EMBED_NULL;
    unsigned long long size = 0ULL;
    if (pdf_stream(document, function, &bytes, &size) != PDF_STREAM_BYTES)
    {
        return 0u;
    }
    ColorStack stack = {.count = 0u};
    for (unsigned int input = 0u; input < inputs; input += 1u)
    {
        stack_put(&stack, in[input]);
    }
    PdfValue cursor = {bytes, 0ULL, size};
    PdfValue token;
    (void)pdf_token(&cursor, 0, &token);
    block_run(&stack, block_passed(&cursor), 0u);
    for (unsigned int output = outputs; output > 0u; output -= 1u)
    {
        out[output - 1u] = stack_taken(&stack);
    }
    pdf_let(document, cells);
    return outputs;
}

// a function that raises a power: from C0 to C1 by the input to the power N
static unsigned int function_power(PdfDocument *document, PdfValue function, float in, float *out,
                                   unsigned int capacity)
{
    float from[PDF_COMPONENTS] = {0.0f};
    float to[PDF_COMPONENTS] = {1.0f};
    const unsigned int starts = pdf_numbers(document, pdf_key(document, function, "C0"), from, PDF_COMPONENTS);
    const unsigned int ends = pdf_numbers(document, pdf_key(document, function, "C1"), to, PDF_COMPONENTS);
    const float power = pdf_number(pdf_key(document, function, "N"), 1.0f);
    const float share = (power == 1.0f) ? in : ((in > 0.0f) ? arith_pow_f32(in, power) : 0.0f);
    unsigned int count = (starts > ends) ? starts : ends;
    count = (count == 0u) ? 1u : count;
    count = (count > capacity) ? capacity : count;
    for (unsigned int output = 0u; output < count; output += 1u)
    {
        out[output] = from[output] + (share * (to[output] - from[output]));
    }
    return count;
}

// The bounds of each output under every function of a walk so far. `held` is 1 for an output that has any
typedef struct
{
    float least[PDF_COMPONENTS];
    float most[PDF_COMPONENTS];
    int held[PDF_COMPONENTS];
} ColorBounds;

// The bounds of the next function in, the first `count` pairs of `range`, put inside those of the functions around it.
// One clamp by the two together gives the number that a clamp by each in turn gives
static void bounds_narrowed(ColorBounds *bounds, const float *range, unsigned int count)
{
    for (unsigned int output = 0u; output < count; output += 1u)
    {
        const float least = range[2u * output];
        const float most = range[(2u * output) + 1u];
        const int held = bounds->held[output];
        const float outer_least = bounds->least[output];
        const float outer_most = bounds->most[output];
        bounds->least[output] = held ? arith_clamp_f32(least, outer_least, outer_most) : least;
        bounds->most[output] = held ? arith_clamp_f32(most, outer_least, outer_most) : most;
        bounds->held[output] = 1;
    }
}

// The way from a joined function to its parts. A part inside the text of its function is shorter than it, and so such
// steps end. Any other part is an object of the file. `objects` counts those, and `seen` holds one of them. The walk
// takes a new one after 1, 2, 4 objects and so on
typedef struct
{
    PdfValue seen;
    unsigned long long objects;
    unsigned long long turn;
} FunctionWay;

// Whether the walk goes on from `function` to `part`. A function is no part of itself, and a walk that finds the object
// of `seen` again goes round. So does a walk through more objects than the file has
static int function_goes(FunctionWay *way, const PdfDocument *document, PdfValue function, PdfValue part)
{
    if ((part.bytes == function.bytes) && (part.at >= function.at) && (part.end <= function.end) &&
        ((part.end - part.at) < (function.end - function.at)))
    {
        return 1;
    }
    way->objects += 1ULL;
    if ((way->objects > document->places) || ((part.bytes == way->seen.bytes) && (part.at == way->seen.at)))
    {
        return 0;
    }
    if (way->objects == way->turn)
    {
        way->seen = part;
        way->turn *= 2ULL;
    }
    return 1;
}

// One function of the file. One part alone of a joined function takes the input (ISO 32000-1, 7.10.4), and the walk
// goes on to that part. The bounds of each function on the way hold the outputs. The answer is the count of the
// outputs, or 0
static unsigned int function_one(PdfDocument *document, PdfValue function, const float *in, unsigned int inputs,
                                 float *out, unsigned int capacity)
{
    float inside[PDF_COMPONENTS] = {0.0f};
    ColorBounds bounds;
    memor.set(&(MemoriaCfg){.dst = &bounds, .val = 0, .bytes = EMBED_SIZEOF(bounds)});
    FunctionWay way = {.seen = function, .objects = 0ULL, .turn = 1ULL};
    unsigned int taken = (inputs > PDF_COMPONENTS) ? 0u : inputs;
    for (unsigned int input = 0u; input < taken; input += 1u)
    {
        inside[input] = in[input];
    }
    const unsigned int cells = document->cells;
    FunctionText functions = {.nest = EMBED_NULL};
    unsigned int count = 0u;
    int joined = (taken != 0u) && (function.bytes != EMBED_NULL);
    while (joined)
    {
        float domain[2u * PDF_COMPONENTS] = {0.0f, 1.0f};
        float range[2u * PDF_COMPONENTS] = {0.0f};
        PdfValue entry[FUNCTION_KEYS];
        unsigned int domains = 0u;
        unsigned int ranges = 0u;
        joined = ((functions.nest != EMBED_NULL) && function_text_holds(&functions, function)) ||
                 function_text_taken(document, &functions, function, cells);
        if (joined)
        {
            function_entries(document, &functions, function, entry);
            domains = pdf_numbers(document, entry[FUNCTION_DOMAIN], domain, 2u * PDF_COMPONENTS) / 2u;
            ranges = pdf_numbers(document, entry[FUNCTION_RANGE], range, 2u * PDF_COMPONENTS) / 2u;
        }
        // a function with no cell, with too few domains or with too many ranges gives no number
        if (!joined || (domains < taken) || (ranges > capacity))
        {
            break;
        }
        for (unsigned int input = 0u; input < taken; input += 1u)
        {
            inside[input] = arith_clamp_f32(inside[input], domain[2u * input], domain[(2u * input) + 1u]);
        }
        bounds_narrowed(&bounds, range, ranges);
        const long long kind = pdf_whole(entry[FUNCTION_KIND], -1LL);
        joined = (kind == 3LL);
        if (joined)
        {
            const PdfValue part = function_part(document, &functions, entry, cells, &inside[0], domain);
            joined = (part.bytes != EMBED_NULL) && function_goes(&way, document, function, part);
            function = part;
            taken = 1u;
        }
        else if (kind == 0LL)
        {
            count = function_table(document, function, inside, domain, taken, range, ranges, out);
        }
        else if (kind == 2LL)
        {
            count = function_power(document, function, inside[0], out, capacity);
        }
        else if (kind == 4LL)
        {
            count = function_program(document, function, inside, taken, ranges, out);
        }
    }
    pdf_let(document, cells);
    for (unsigned int output = 0u; output < count; output += 1u)
    {
        out[output] =
            bounds.held[output] ? arith_clamp_f32(out[output], bounds.least[output], bounds.most[output]) : out[output];
    }
    return count;
}

unsigned int pdf_function(PdfDocument *document, PdfValue function, const float *in, unsigned int inputs, float *out,
                          unsigned int capacity)
{
    if (pdf_kind(function) != PDF_TOKEN_ARRAY)
    {
        return function_one(document, function, in, inputs, out, capacity);
    }
    // each entry of the array is one function and gives one number. An array is no function, and so no entry is one
    const unsigned int count = pdf_count(function);
    for (unsigned int at = 0u; at < count; at += 1u)
    {
        float one[PDF_COMPONENTS];
        if ((at >= capacity) ||
            (function_one(document, pdf_item(document, function, at), in, inputs, one, PDF_COMPONENTS) == 0u))
        {
            return at;
        }
        out[at] = one[0];
    }
    return count;
}

// ---- the spaces ----

// the device space of `count` components
static PdfSpace space_device(unsigned int count)
{
    const unsigned int kind = (count == 4u) ? PDF_SPACE_CMYK : ((count == 3u) ? PDF_SPACE_RGB : PDF_SPACE_GRAY);
    return (PdfSpace){.kind = kind, .components = (count == 4u) ? 4u : ((count == 3u) ? 3u : 1u)};
}

// the table of the indexed space `array` over `base`
static PdfSpace space_indexed(PdfDocument *document, PdfValue array, const PdfSpace *base)
{
    PdfSpace space = {.kind = PDF_SPACE_INDEXED,
                      .components = 1u,
                      .base = base->kind,
                      .base_components = base->components,
                      .function = base->function};
    const long long high = pdf_whole(pdf_item(document, array, 2u), 0LL);
    const PdfValue table = pdf_item(document, array, 3u);
    // the highest place of a table is 255 at most
    space.high = (high < 0LL) ? 0u : ((high > 255LL) ? 255u : (unsigned int)high);
    if (pdf_kind(table) == PDF_TOKEN_DICTIONARY)
    {
        (void)pdf_stream(document, table, &space.table, &space.table_size);
    }
    else
    {
        const unsigned long long room = 256ULL * PDF_COMPONENTS;
        unsigned char *const bytes = pdf_taken(document, room);
        space.table_size = (bytes != EMBED_NULL) ? pdf_string(table, bytes, room) : 0ULL;
        space.table = bytes;
    }
    return space;
}

// the components of the device space or the calibrated space that `name` names, or 0 for another name
static unsigned int space_components(PdfValue name)
{
    const int gray = pdf_named(name, "DeviceGray") || pdf_named(name, "G") || pdf_named(name, "CalGray");
    const int rgb = pdf_named(name, "DeviceRGB") || pdf_named(name, "RGB") || pdf_named(name, "CalRGB");
    const int cmyk = pdf_named(name, "DeviceCMYK") || pdf_named(name, "CMYK");
    return gray ? 1u : (rgb ? 3u : (cmyk ? 4u : 0u));
}

// the space that `value` stands for: itself, or the space among the resources that the name names
static PdfValue space_value(PdfDocument *document, PdfValue resources, PdfValue value)
{
    if ((pdf_kind(value) != PDF_TOKEN_NAME) || (space_components(value) != 0u) || pdf_named(value, "Pattern"))
    {
        return value;
    }
    PdfValue cursor = pdf_walk(pdf_key(document, resources, "ColorSpace"));
    PdfValue key;
    PdfValue found;
    while (pdf_pair_next(&cursor, &key, &found))
    {
        const unsigned long long length = value.end - value.at;
        if (((key.end - key.at) == length) &&
            (memor.cmp(&(MemoriaCfg){.src = key.bytes + key.at, .other = value.bytes + value.at, .bytes = length}) ==
             0))
        {
            return pdf_resolved(document, found);
        }
    }
    return (PdfValue){0};
}

// a device space or a space of the CIE. Any other value gives the gray of the device
static PdfSpace space_basic(PdfDocument *document, PdfValue value)
{
    const int listed = pdf_kind(value) == PDF_TOKEN_ARRAY;
    const PdfValue name = listed ? pdf_item(document, value, 0u) : value;
    if (listed && pdf_named(name, "ICCBased"))
    {
        const long long count = pdf_whole(pdf_key(document, pdf_item(document, value, 1u), "N"), 3LL);
        return space_device((count == 4LL) ? 4u : ((count == 3LL) ? 3u : 1u));
    }
    if (listed && pdf_named(name, "Lab"))
    {
        PdfSpace space = {.kind = PDF_SPACE_LAB,
                          .components = 3u,
                          .range = {-100.0f, 100.0f, -100.0f, 100.0f},
                          .white = {0.9505f, 1.0f, 1.089f}};
        const PdfValue options = pdf_item(document, value, 1u);
        (void)pdf_numbers(document, pdf_key(document, options, "Range"), space.range, 4u);
        (void)pdf_numbers(document, pdf_key(document, options, "WhitePoint"), space.white, 3u);
        return space;
    }
    // an array that holds a device space alone, and the calibrated spaces, take the device space of their count
    const unsigned int components = space_components(name);
    return space_device((components != 0u) ? components : 1u);
}

// A space of inks, or a space that space_basic gives. The space under inks is a device space or a space of the CIE, and
// no special space (ISO 32000-1, 8.6.6.4 and 8.6.6.5)
static PdfSpace space_inked(PdfDocument *document, PdfValue resources, PdfValue value)
{
    const PdfValue name = (pdf_kind(value) == PDF_TOKEN_ARRAY) ? pdf_item(document, value, 0u) : (PdfValue){0};
    const int many = pdf_named(name, "DeviceN");
    if (!many && !pdf_named(name, "Separation"))
    {
        return space_basic(document, value);
    }
    const PdfSpace base = space_basic(document, space_value(document, resources, pdf_item(document, value, 2u)));
    const unsigned int inks = many ? pdf_count(pdf_item(document, value, 1u)) : 1u;
    return (PdfSpace){.kind = PDF_SPACE_TINT,
                      .components = (inks > PDF_COMPONENTS) ? PDF_COMPONENTS : inks,
                      .base = base.kind,
                      .base_components = base.components,
                      .function = pdf_item(document, value, 3u)};
}

PdfSpace pdf_space(PdfDocument *document, PdfValue resources, PdfValue value)
{
    const PdfValue space = space_value(document, resources, value);
    const PdfValue name = (pdf_kind(space) == PDF_TOKEN_ARRAY) ? pdf_item(document, space, 0u) : (PdfValue){0};
    if (pdf_named(space, "Pattern") || pdf_named(name, "Pattern"))
    {
        return (PdfSpace){.kind = PDF_SPACE_PATTERN,
                          .function = pdf_named(name, "Pattern") ? pdf_item(document, space, 1u) : (PdfValue){0}};
    }
    if (pdf_named(name, "Indexed") || pdf_named(name, "I"))
    {
        // the space under a table of colors is no Pattern space and no other table (ISO 32000-1, 8.6.6.3)
        const PdfSpace base =
            space_inked(document, resources, space_value(document, resources, pdf_item(document, space, 1u)));
        return space_indexed(document, space, &base);
    }
    return space_inked(document, resources, space);
}

void pdf_space_begun(const PdfSpace *space, float *value)
{
    memor.set(&(MemoriaCfg){.dst = value, .val = 0, .bytes = PDF_COMPONENTS * EMBED_SIZEOF(float)});
    // the first color of CMYK is black, and that of a tint is its full inks
    value[3] = (space->kind == PDF_SPACE_CMYK) ? 1.0f : 0.0f;
    for (unsigned int ink = 0u; (space->kind == PDF_SPACE_TINT) && (ink < space->components); ink += 1u)
    {
        value[ink] = 1.0f;
    }
}

// `value`, 0 to 1, as a byte
static unsigned int color_byte(float value)
{
    // the clamp keeps a byte
    return (unsigned int)((arith_clamp_f32(value, 0.0f, 1.0f) * 255.0f) + 0.5f);
}

// the color of a space of the kind `kind` with nothing under it
static Color color_plain(unsigned int kind, const float *value, const PdfSpace *space)
{
    if (kind == PDF_SPACE_RGB)
    {
        return FORMATS_RGB(color_byte(value[0]), color_byte(value[1]), color_byte(value[2]));
    }
    if (kind == PDF_SPACE_CMYK)
    {
        const float light = 1.0f - arith_clamp_f32(value[3], 0.0f, 1.0f);
        return FORMATS_RGB(color_byte((1.0f - arith_clamp_f32(value[0], 0.0f, 1.0f)) * light),
                           color_byte((1.0f - arith_clamp_f32(value[1], 0.0f, 1.0f)) * light),
                           color_byte((1.0f - arith_clamp_f32(value[2], 0.0f, 1.0f)) * light));
    }
    if (kind == PDF_SPACE_LAB)
    {
        // the light of CIE L*a*b* over the white of the space, then the primaries and the curve of sRGB
        static const float s_red[3][3] = {
            {3.2406f, -1.5372f, -0.4986f}, {-0.9689f, 1.8758f, 0.0415f}, {0.0557f, -0.2040f, 1.0570f}};
        static const float s_day[3] = {0.9505f, 1.0f, 1.089f};
        const float middle = (value[0] + 16.0f) / 116.0f;
        const float part[3] = {middle + (value[1] / 500.0f), middle, middle - (value[2] / 200.0f)};
        float light[3];
        for (unsigned int axis = 0u; axis < 3u; axis += 1u)
        {
            const float one = (part[axis] >= (6.0f / 29.0f)) ? part[axis] * part[axis] * part[axis]
                                                             : (108.0f / 841.0f) * (part[axis] - (4.0f / 29.0f));
            // the white of the space takes the place of that of daylight
            light[axis] = one * ((space->white[axis] > 0.0f) ? s_day[axis] : 0.0f);
        }
        unsigned int byte[3];
        for (unsigned int row = 0u; row < 3u; row += 1u)
        {
            const float line = (s_red[row][0] * light[0]) + (s_red[row][1] * light[1]) + (s_red[row][2] * light[2]);
            byte[row] =
                color_byte((line <= 0.0031308f) ? 12.92f * line : (1.055f * arith_pow_f32(line, 1.0f / 2.4f)) - 0.055f);
        }
        return FORMATS_RGB(byte[0], byte[1], byte[2]);
    }
    return FORMATS_RGB(color_byte(value[0]), color_byte(value[0]), color_byte(value[0]));
}

Color pdf_color(PdfDocument *document, const PdfSpace *space, const float *value)
{
    float under[PDF_COMPONENTS] = {0.0f};
    if (space->kind == PDF_SPACE_TINT)
    {
        return (pdf_function(document, space->function, value, space->components, under, PDF_COMPONENTS) != 0u)
                   ? color_plain(space->base, under, space)
                   : color_plain(PDF_SPACE_GRAY, under, space);
    }
    if (space->kind == PDF_SPACE_INDEXED)
    {
        const float place = arith_clamp_f32(value[0], 0.0f, (float)space->high);
        // the clamp keeps the place in the table
        const unsigned long long at = (unsigned long long)((unsigned int)place) * space->base_components;
        for (unsigned int part = 0u; part < space->base_components; part += 1u)
        {
            under[part] = ((at + part) < space->table_size) ? (float)space->table[at + part] / 255.0f : 0.0f;
        }
        if (space->base == PDF_SPACE_LAB)
        {
            under[0] *= 100.0f;
            under[1] = (under[1] * 200.0f) - 100.0f;
            under[2] = (under[2] * 200.0f) - 100.0f;
        }
        if (space->base == PDF_SPACE_TINT)
        {
            float tint[PDF_COMPONENTS] = {0.0f};
            const unsigned int count =
                pdf_function(document, space->function, under, space->base_components, tint, PDF_COMPONENTS);
            return color_plain((count == 4u) ? PDF_SPACE_CMYK : ((count == 3u) ? PDF_SPACE_RGB : PDF_SPACE_GRAY), tint,
                               space);
        }
        return color_plain(space->base, under, space);
    }
    return color_plain(space->kind, value, space);
}
