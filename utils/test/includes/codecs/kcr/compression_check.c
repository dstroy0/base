// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// compression_check.c: each way to the code of a crystal gives one stream (compression_context.c).
//
// The plain encode of a lattice on the host gives the stream that the others must give. They are an encode by rows and
// one that counts its bytes alone. Another gives its large floors to a job, and the last leaves them in slots. The job and the
// slots of a device stand here as calls that answer with the strips of the plain stream. Each decode gives the lattice
// back.
//
// In each way, each cell of the pool and each crossing of a slot then fails in turn. A stream with a changed byte gives
// a refusal or another lattice, and the decode stays inside its cells. The byte form takes inputs of no byte, of one
// block and of more.
//
//     compression_check [threads]      with `threads`, the plain code alone, over the processors of the environment
#include "codecs/kcr/compression.h"
#include "codecs/kcr/kcr_strip.h"
#include "fault_calls.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// A floor of 65,536 values goes in strips: 300 x 300 has 67,500 on its finest floor, and 600 x 600 on its second too
#define CHECK_SIDE 300u
#define CHECK_PLANE (CHECK_SIDE * CHECK_SIDE)
#define CHECK_PLANES 2u
#define CHECK_LARGE (4u * CHECK_PLANE)
#define CHECK_STREAM_BYTES (8u * CHECK_LARGE)
#define CHECK_STRIPS 1024u

static unsigned int s_passed;
static unsigned int s_failed;
static int s_values[CHECK_LARGE];
static int s_back[CHECK_LARGE];
static int s_before[CHECK_LARGE];
// the plain stream of the lattice, and the stream of each plane alone
static unsigned char s_expected[CHECK_STREAM_BYTES];
static unsigned long long s_expected_bytes;
static unsigned char s_alone[CHECK_PLANES][CHECK_STREAM_BYTES];
static unsigned long long s_alone_bytes[CHECK_PLANES];
static unsigned char s_stream[CHECK_STREAM_BYTES];
static unsigned int s_limbs[CHECK_STREAM_BYTES / 4u];
static CompressionCells s_cells;
static unsigned long long s_state = 0x9E3779B97F4A7C15ULL;

static void check_line(const char *name, const char *what, int passed)
{
    s_passed += passed ? 1u : 0u;
    s_failed += passed ? 0u : 1u;
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, passed ? "  pass  " : "  FAIL  ");
    mmgr_line_put(out, name);
    mmgr_line_put(out, ": ");
    mmgr_line_put(out, what);
    mmgr_line_ch(out, '\n');
    platform_line_out_ended();
}

static int check_same(const void *one, const void *other, unsigned long long bytes)
{
    return (bytes == 0ULL) ||
           (EMBED_CALL(memor.cmp, MemoriaCfg, .src = one, .other = other, .bytes = (embed_word)bytes) == 0);
}

// a value in [-span, span]
static int check_draw(long long span)
{
    s_state ^= s_state << 13u;
    s_state ^= s_state >> 7u;
    s_state ^= s_state << 17u;
    return (int)((long long)(s_state % ((2ULL * (unsigned long long)span) + 1ULL)) - span);
}

// What a case codes: its extent and planes, 1 in `flat` for one band, and the job. `previous` joins the contexts where
// it is not EMBED_NULL
typedef struct
{
    const char *name;
    unsigned long long extent[4];
    unsigned int planes;
    unsigned int flat;
    const int *previous;
} CheckCase;

static unsigned long long check_lanes(const CheckCase *one)
{
    return one->extent[0] * one->extent[1] * one->extent[2] * one->extent[3];
}

// the encode request of a case, with its answers in `answer`
typedef struct
{
    unsigned long long chunks;
    unsigned long long bits;
    const unsigned long long *offsets;
    const unsigned int *stream;
    EngineError error;
} CheckAnswer;

static CompressionContextEncodeRequest check_encode_request(const CheckCase *one, CheckAnswer *answer)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = answer, .bytes = EMBED_SIZEOF(*answer), .val = 0);
    CompressionContextEncodeRequest request;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &request, .bytes = EMBED_SIZEOF(request), .val = 0);
    request.coefficients = s_values;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request.extent, .src = one->extent, .bytes = EMBED_SIZEOF(one->extent));
    request.chunks = &answer->chunks;
    request.bits = &answer->bits;
    request.offsets = &answer->offsets;
    request.stream = &answer->stream;
    request.error = &answer->error;
    request.planes = one->planes;
    request.cells = &s_cells;
    request.flat = one->flat;
    request.previous = one->previous;
    return request;
}

// the decode request of a case over the plain stream
static CompressionContextDecodeRequest check_decode_request(const CheckCase *one, EngineError *error)
{
    EMBED_CALL(memor.set, MemoriaCfg, .dst = error, .bytes = EMBED_SIZEOF(*error), .val = 0);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = s_limbs, .src = s_expected, .bytes = (embed_word)s_expected_bytes);
    CompressionContextDecodeRequest request;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &request, .bytes = EMBED_SIZEOF(request), .val = 0);
    request.stream = s_limbs;
    request.bits = 8ULL * s_expected_bytes;
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request.extent, .src = one->extent, .bytes = EMBED_SIZEOF(one->extent));
    request.coefficients = s_back;
    request.error = error;
    request.planes = one->planes;
    request.flat = one->flat;
    request.previous = one->previous;
    return request;
}

// the result of an encode that answered `given`, against the plain stream
static int check_stream_is(long given, const CheckAnswer *answer)
{
    if (given != 0L)
    {
        return FAULT_REFUSED;
    }
    const unsigned long long bytes = answer->bits / 8ULL;
    if (bytes != s_expected_bytes)
    {
        return FAULT_WRONG;
    }
    compression_stream_taken(answer->stream, bytes, s_stream);
    return check_same(s_stream, s_expected, bytes) ? FAULT_RIGHT : FAULT_WRONG;
}

static int check_lattice_is(long given, const CheckCase *one)
{
    return (given != 0L)
               ? FAULT_REFUSED
               : (check_same(s_back, s_values, check_lanes(one) * EMBED_SIZEOF(int)) ? FAULT_RIGHT : FAULT_WRONG);
}

// The plain stream of the case into s_expected, and that of each plane alone into s_alone. 1 where the host gives them
static int check_expected(const CheckCase *one)
{
    CheckAnswer answer;
    const CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    int ok = compression_context_encode(&request) == 0L;
    s_expected_bytes = ok ? (answer.bits / 8ULL) : 0ULL;
    ok = ok && (s_expected_bytes <= CHECK_STREAM_BYTES);
    if (ok)
    {
        compression_stream_taken(answer.stream, s_expected_bytes, s_expected);
    }
    for (unsigned int plane = 0u; ok && (plane < one->planes); plane += 1u)
    {
        CheckCase alone = *one;
        alone.extent[0] /= one->planes;
        alone.planes = 1u;
        const unsigned long long from = plane * check_lanes(&alone);
        alone.previous = (one->previous != EMBED_NULL) ? (one->previous + from) : EMBED_NULL;
        CompressionContextEncodeRequest part = check_encode_request(&alone, &answer);
        part.coefficients = s_values + from;
        ok = (compression_context_encode(&part) == 0L) && ((answer.bits / 8ULL) <= CHECK_STREAM_BYTES);
        s_alone_bytes[plane] = ok ? (answer.bits / 8ULL) : 0ULL;
        if (ok)
        {
            compression_stream_taken(answer.stream, s_alone_bytes[plane], s_alone[plane]);
        }
    }
    return ok;
}

// ---- the job and the slots of a device, which answer with the strips of the plain stream ----

// What the device answers. `job` and `fill` are answers in place of the work of the job and of a fill. `overflows` is 1
// where each strip passes its room
typedef struct
{
    long job;
    int fill;
    int overflows;
    unsigned int held;
} CheckDevice;

static CheckDevice s_device = {0L, 1, 0, 0u};

// The place and the bytes of each strip in the stream of a plane alone, in the plan's order of the strips. The stream
// has a length for each segment but the last. Its head comes first, then the strips of each floor, the coarse floor
// first
static int check_strips(const KcrFloorsJobRequest *request, unsigned int plane, unsigned long long *at,
                        unsigned long long *length)
{
    static unsigned long long s_lengths[CHECK_STRIPS + 1u];
    const unsigned char *const bytes = s_alone[plane];
    const unsigned int segments = request->strip_count + 1u;
    unsigned long long place = 0ULL;
    unsigned long long sum = 0ULL;
    if (request->strip_count > CHECK_STRIPS)
    {
        return 0;
    }
    for (unsigned int segment = 0u; (segment + 1u) < segments; segment += 1u)
    {
        unsigned long long value = 0ULL;
        unsigned int shift = 0u;
        while ((bytes[place] & 0x80u) != 0u)
        {
            value |= (unsigned long long)(bytes[place] & 0x7Fu) << shift;
            shift += 7u;
            place += 1ULL;
        }
        s_lengths[segment] = value | ((unsigned long long)bytes[place] << shift);
        place += 1ULL;
        sum += s_lengths[segment];
    }
    s_lengths[segments - 1u] = s_alone_bytes[plane] - place - sum;
    place += s_lengths[0];
    unsigned int segment = 1u;
    for (unsigned int level = request->cut; level >= 1u; level -= 1u)
    {
        for (unsigned int strip = 0u; strip < request->level_count[level]; strip += 1u)
        {
            at[request->level_first[level] + strip] = place;
            length[request->level_first[level] + strip] = s_lengths[segment];
            place += s_lengths[segment];
            segment += 1u;
        }
    }
    return place == s_alone_bytes[plane];
}

static unsigned long long check_request_lanes(const KcrFloorsJobRequest *request)
{
    return request->plane[0] * request->plane[1] * request->plane[2] * request->plane[3];
}

// The work of the device on plane `plane`. An encode gets the bytes of each strip, and a decode checks them and gets
// the values of the plane
static int check_floors(const KcrFloorsJobRequest *request, unsigned int plane)
{
    static unsigned long long s_at[CHECK_STRIPS];
    static unsigned long long s_length[CHECK_STRIPS];
    int ok = check_strips(request, plane, s_at, s_length);
    for (unsigned int strip = 0u; ok && (strip < request->strip_count); strip += 1u)
    {
        unsigned char *const into = request->bytes + request->segment_at[strip];
        const unsigned char *const from = s_alone[plane] + s_at[strip];
        if (request->role == KCR_ROLE_DECODE)
        {
            ok = (request->segment_room[strip] == s_length[strip]) && check_same(into, from, s_length[strip]);
            continue;
        }
        const int fits = (s_device.overflows == 0) && (s_length[strip] <= request->segment_room[strip]);
        request->segment_overflow[strip] = fits ? 0 : 1;
        request->segment_length[strip] = fits ? s_length[strip] : 0ULL;
        if (fits)
        {
            EMBED_CALL(memor.cpy, MemoriaCfg, .dst = into, .src = from, .bytes = (embed_word)s_length[strip]);
        }
    }
    if (ok && (request->role == KCR_ROLE_DECODE))
    {
        const unsigned long long lanes = check_request_lanes(request);
        EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request->values, .src = s_values + (plane * lanes),
                   .bytes = (embed_word)(lanes * EMBED_SIZEOF(int)));
    }
    return ok;
}

// the plane whose values the request has: its place in the lattice of its role
static unsigned int check_plane(const KcrFloorsJobRequest *request)
{
    const int *const base = (request->role == KCR_ROLE_ENCODE) ? s_values : s_back;
    return (unsigned int)((unsigned long long)(request->values - base) / check_request_lanes(request));
}

static long check_job(const struct KcrFloorsJobRequest *request)
{
    if ((s_device.job != 0L) || fault_read_comes())
    {
        return (s_device.job != 0L) ? s_device.job : COMPRESSION_ERROR;
    }
    return check_floors(request, check_plane(request)) ? 0L : COMPRESSION_ERROR;
}

typedef struct
{
    unsigned int plane;
} CheckSlot;

static int check_slot_filled(const struct KcrFloorsJobRequest *request, void *slot)
{
    if ((s_device.fill != 1) || fault_read_comes())
    {
        return (s_device.fill != 1) ? s_device.fill : 0;
    }
    ((CheckSlot *)slot)->plane = check_plane(request);
    s_device.held += 1u;
    return 1;
}

static int check_slots_ran(void *const *slots, unsigned int count)
{
    return (slots != EMBED_NULL) && (count != 0u);
}

static int check_slot_emptied(const struct KcrFloorsJobRequest *request, void *slot)
{
    // a decode checked its bytes at the fill, and its request has none of them here
    const unsigned int plane = ((const CheckSlot *)slot)->plane;
    if (fault_read_comes())
    {
        return 0;
    }
    if (request->role == KCR_ROLE_ENCODE)
    {
        return check_floors(request, plane);
    }
    const unsigned long long lanes = check_request_lanes(request);
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = request->values, .src = s_values + (plane * lanes),
               .bytes = (embed_word)(lanes * EMBED_SIZEOF(int)));
    return 1;
}

static int check_slot_values(void *slot, int *values, unsigned long long count)
{
    if (fault_read_comes())
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = values, .src = s_values + (((const CheckSlot *)slot)->plane * count),
               .bytes = (embed_word)(count * EMBED_SIZEOF(int)));
    return 1;
}

static void check_slot_given(void *slot)
{
    (void)slot;
    s_device.held -= 1u;
}

static const CompressionFloorsSlots s_slots = {check_slot_filled, check_slots_ran,  check_slot_emptied,
                                               check_slot_values, check_slot_given, EMBED_SIZEOF(CheckSlot)};

// ---- each way to the stream ----

static int run_plain(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    CheckAnswer answer;
    const CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    const int result = check_stream_is(compression_context_encode(&request), &answer);
    if (result != FAULT_RIGHT)
    {
        return result;
    }
    EngineError error;
    const CompressionContextDecodeRequest back = check_decode_request(one, &error);
    return check_lattice_is(compression_context_decode(&back), one);
}

static int run_job(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    CheckAnswer answer;
    CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    request.floors = check_job;
    const int result = check_stream_is(compression_context_encode(&request), &answer);
    if (result != FAULT_RIGHT)
    {
        return result;
    }
    EngineError error;
    CompressionContextDecodeRequest back = check_decode_request(one, &error);
    back.floors = check_job;
    return check_lattice_is(compression_context_decode(&back), one);
}

// the rows of the lattice, each plane with 1 along t and along z
static int check_rows(void *user, unsigned int plane, unsigned long long row, unsigned long long column,
                      unsigned long long count, int *out)
{
    const CheckCase *const one = (const CheckCase *)user;
    const unsigned long long width = one->extent[3];
    if (fault_read_comes())
    {
        return 0;
    }
    EMBED_CALL(memor.cpy, MemoriaCfg, .dst = out,
               .src = s_values + (plane * one->extent[2] * width) + (row * width) + column,
               .bytes = (embed_word)(count * EMBED_SIZEOF(int)));
    return 1;
}

static int run_rows(void *context)
{
    CheckCase *const one = (CheckCase *)context;
    CheckAnswer answer;
    CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    request.coefficients = EMBED_NULL;
    request.rows_read = check_rows;
    request.rows_user = one;
    return check_stream_is(compression_context_encode(&request), &answer);
}

static int run_counted(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    CheckAnswer answer;
    CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    request.counted = 1u;
    request.cells = EMBED_NULL;
    if (compression_context_encode(&request) != 0L)
    {
        return FAULT_REFUSED;
    }
    const unsigned long long chunks =
        ((8ULL * s_expected_bytes) + COMPRESSION_CONTEXT_CHUNK_BITS - 1ULL) / COMPRESSION_CONTEXT_CHUNK_BITS;
    return ((answer.bits == (8ULL * s_expected_bytes)) && (answer.chunks == chunks)) ? FAULT_RIGHT : FAULT_WRONG;
}

// an encode and a decode whose floors wait in slots
static int run_pending(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    CheckAnswer answer;
    CompressionContextEncodeRequest request = check_encode_request(one, &answer);
    CompressionPending pending = {EMBED_NULL};
    void *slots[CHECK_PLANES + 1u];
    long given = compression_context_encode_begun(&request, &s_slots, &pending);
    const unsigned int count = compression_pending_slots(&pending, slots, 0u, CHECK_PLANES + 1u);
    int result = (given == 0L) ? (((count == one->planes) && s_slots.ran(slots, count)) ? FAULT_RIGHT : FAULT_WRONG)
                               : FAULT_REFUSED;
    if (result == FAULT_RIGHT)
    {
        request.coefficients = EMBED_NULL;
        result = check_stream_is(compression_context_encode_ended(&request, &pending), &answer);
    }
    compression_pending_released(&pending);
    if (result != FAULT_RIGHT)
    {
        return result;
    }
    EngineError error;
    const CompressionContextDecodeRequest back = check_decode_request(one, &error);
    given = compression_context_decode_begun(&back, &s_slots, &pending);
    result = (given == 0L) ? check_lattice_is(compression_context_decode_ended(&back, &pending), one) : FAULT_REFUSED;
    compression_pending_released(&pending);
    return result;
}

typedef struct
{
    const char *name;
    FaultRun run;
} CheckWay;

static const CheckWay s_ways[5] = {
    {"plain", run_plain}, {"job", run_job}, {"rows", run_rows}, {"counted", run_counted}, {"slots", run_pending}};

// The values of the lattice: a ramp with noise of `span`. Where `fine` is 1, the finest floor alone takes the noise of
// `span`, and the rest noise of 3
static void check_drawn(const CheckCase *one, long long span, int fine)
{
    const unsigned long long width = one->extent[3];
    const unsigned long long height = one->extent[2];
    for (unsigned long long at = 0ULL; at < check_lanes(one); at += 1ULL)
    {
        const unsigned long long x = at % width;
        const unsigned long long y = (at / width) % height;
        const int finest = ((2ULL * x) >= width) || ((2ULL * y) >= height);
        s_values[at] = (int)((x + y) % 5ULL) + check_draw((fine && !finest) ? 3LL : span);
        s_before[at] = s_values[at] + check_draw(1LL);
    }
}

// Every way over one case, then every way with each call that fails. The cells of an answer grow once, and the first
// plain encode takes them
static void check_case(const CheckCase *one, long long span, int fine, int faults)
{
    check_drawn(one, span, fine);
    check_line(one->name, "the host gives the plain stream", check_expected(one));
    for (unsigned int way = 0u; way < 5u; way += 1u)
    {
        // the rows of a window have no lattice coded before
        if ((s_ways[way].run == run_rows) && (one->previous != EMBED_NULL))
        {
            continue;
        }
        // the walk of a run reads the case and changes nothing in it
        CheckCase own = *one;
        FaultWalk walk;
        const int right = faults ? (fault_walked(FAULT_EVERY, s_ways[way].run, &own, &walk) && (walk.calls != 0ULL))
                                 : (s_ways[way].run(&own) == FAULT_RIGHT);
        check_line(one->name, s_ways[way].name, right && (s_device.held == 0u));
    }
}

static void check_cases(void)
{
    const CheckCase planes = {"two planes", {2ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 2u, 0u, EMBED_NULL};
    const CheckCase previous = {"a lattice before", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 0u, s_before};
    const CheckCase flat = {"one band", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 1u, EMBED_NULL};
    const CheckCase floors = {
        "two large floors", {1ULL, 1ULL, 2ULL * CHECK_SIDE, 2ULL * CHECK_SIDE}, 1u, 0u, EMBED_NULL};
    const CheckCase wide = {"a wide finest floor", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 0u, EMBED_NULL};
    check_case(&planes, 20LL, 0, 1);
    check_case(&previous, 20LL, 0, 0);
    check_case(&flat, 3LL, 0, 0);
    check_case(&floors, 20LL, 0, 0);
    // values that pass the first room, on the finest floor alone. The slots then give the values back to the host
    check_case(&wide, 1LL << 27u, 1, 1);
}

// The answers of a device that lacks the room or fails, and a lattice that no slot takes
static void check_device_answers(void)
{
    CheckCase one = {"device", {2ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 2u, 0u, EMBED_NULL};
    check_drawn(&one, 20LL, 0);
    int ok = check_expected(&one);
    s_device.job = 1L;
    check_line("device", "the host codes the floors where the device lacks the room",
               ok && (run_job(&one) == FAULT_RIGHT));
    s_device.job = COMPRESSION_ERROR;
    check_line("device", "a job that fails is a refusal", run_job(&one) == FAULT_REFUSED);
    s_device.job = 0L;
    CheckAnswer answer;
    EngineError error;
    CompressionPending pending = {EMBED_NULL};
    const CompressionContextEncodeRequest request = check_encode_request(&one, &answer);
    const CompressionContextDecodeRequest back = check_decode_request(&one, &error);
    s_device.fill = 2;
    check_line(
        "device", "a code with no room for its slots goes back to the caller",
        (compression_context_encode_begun(&request, &s_slots, &pending) == 1L) && (pending.state == EMBED_NULL) &&
            (compression_context_decode_begun(&back, &s_slots, &pending) == 1L) && (pending.state == EMBED_NULL));
    s_device.fill = 1;
    CheckCase small = {"small", {1ULL, 1ULL, 20ULL, 20ULL}, 1u, 0u, EMBED_NULL};
    check_drawn(&small, 20LL, 0);
    ok = check_expected(&small);
    const CompressionContextEncodeRequest small_request = check_encode_request(&small, &answer);
    const CompressionContextDecodeRequest small_back = check_decode_request(&small, &error);
    check_line("device", "a lattice with no large floor goes back to the caller",
               ok && (compression_context_encode_begun(&small_request, &s_slots, &pending) == 1L) &&
                   (compression_context_decode_begun(&small_back, &s_slots, &pending) == 1L) &&
                   (run_job(&small) == FAULT_RIGHT));
    // the head has wide values too, and passes its room
    CheckCase wide = {"wide", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 0u, EMBED_NULL};
    check_drawn(&wide, 1LL << 27u, 0);
    const CompressionContextEncodeRequest wide_request = check_encode_request(&wide, &answer);
    check_line("device", "a head past its room goes back to the caller",
               (compression_context_encode_begun(&wide_request, &s_slots, &pending) == 1L) && (s_device.held == 0u));
}

// ---- streams that no encode writes ----

// the decode of s_expected as it is now: 1 in the result where it gives the lattice
static int run_changed(void *context)
{
    const CheckCase *const one = (const CheckCase *)context;
    EngineError error;
    const CompressionContextDecodeRequest back = check_decode_request(one, &error);
    return check_lattice_is(compression_context_decode(&back), one);
}

static void check_streams(void)
{
    CheckCase one = {"stream", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 0u, EMBED_NULL};
    check_drawn(&one, 20LL, 0);
    check_line("stream", "the host gives the plain stream", check_expected(&one));
    const unsigned long long whole = s_expected_bytes;
    FaultWalk walk;
    check_line("stream", "a changed stream stays inside its cells",
               fault_altered(s_expected, whole, &s_expected_bytes, 48ULL, 0, run_changed, &one, &walk));
    // the first two lengths are 2^63 each, and their sum in 64 bits is 0. The lengths after them are 0
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_expected, .bytes = 4096u, .val = 0);
    for (unsigned int length = 0u; length < 2u; length += 1u)
    {
        EMBED_CALL(memor.set, MemoriaCfg, .dst = s_expected + (10u * length), .bytes = 9u, .val = 0x80);
        s_expected[(10u * length) + 9u] = 0x01u;
    }
    CompressionPending pending = {EMBED_NULL};
    EngineError error;
    const CompressionContextDecodeRequest back = check_decode_request(&one, &error);
    check_line("stream", "lengths whose sum wraps are refused",
               (run_changed(&one) == FAULT_REFUSED) &&
                   (compression_context_decode_begun(&back, &s_slots, &pending) == COMPRESSION_ERROR) &&
                   (pending.state == EMBED_NULL));
    // a length of more bytes than one takes
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_expected, .bytes = 4096u, .val = 0xFF);
    const CompressionContextDecodeRequest endless = check_decode_request(&one, &error);
    check_line("stream", "a length with no end is refused",
               (run_changed(&one) == FAULT_REFUSED) &&
                   (compression_context_decode_begun(&endless, &s_slots, &pending) == COMPRESSION_ERROR));
    // each length is right alone, and the first passes the stream
    EMBED_CALL(memor.set, MemoriaCfg, .dst = s_expected, .bytes = 4096u, .val = 0);
    s_expected_bytes = 300ULL;
    s_expected[0] = 0xACu;
    s_expected[1] = 0x02u;
    const CompressionContextDecodeRequest short_one = check_decode_request(&one, &error);
    check_line("stream", "a length past the stream is refused",
               (run_changed(&one) == FAULT_REFUSED) &&
                   (compression_context_decode_begun(&short_one, &s_slots, &pending) == COMPRESSION_ERROR));
    s_expected_bytes = whole;
}

// the calls with a part of the request that is not there or not right
static void check_requests(void)
{
    CheckCase one = {"request", {2ULL, 1ULL, 20ULL, 20ULL}, 2u, 0u, EMBED_NULL};
    check_drawn(&one, 20LL, 0);
    check_line("request", "the host gives the plain stream", check_expected(&one));
    CheckAnswer answer;
    CompressionPending pending = {EMBED_NULL};
    CompressionContextEncodeRequest good = check_encode_request(&one, &answer);
    int ok = (compression_context_encode(EMBED_NULL) != 0L) &&
             (compression_context_encode_begun(EMBED_NULL, &s_slots, &pending) != 0L) &&
             (compression_context_encode_ended(EMBED_NULL, &pending) != 0L) &&
             (compression_context_encode_ended(&good, &pending) == COMPRESSION_ERROR) &&
             (compression_context_encode_ended(&good, EMBED_NULL) == COMPRESSION_ERROR) &&
             (compression_context_encode_begun(&good, &s_slots, EMBED_NULL) == COMPRESSION_ERROR) &&
             (compression_context_encode_begun(&good, EMBED_NULL, &pending) == COMPRESSION_ERROR);
    for (unsigned int part = 0u; part < 11u; part += 1u)
    {
        CompressionContextEncodeRequest bad = good;
        bad.coefficients = (part == 0u) ? EMBED_NULL : bad.coefficients;
        bad.chunks = (part == 1u) ? EMBED_NULL : bad.chunks;
        bad.bits = (part == 2u) ? EMBED_NULL : bad.bits;
        bad.offsets = (part == 3u) ? EMBED_NULL : bad.offsets;
        bad.stream = (part == 4u) ? EMBED_NULL : bad.stream;
        bad.cells = (part == 5u) ? EMBED_NULL : bad.cells;
        bad.error = (part == 6u) ? EMBED_NULL : bad.error;
        bad.planes = (part == 7u) ? 0u : ((part == 8u) ? 3u : bad.planes);
        bad.extent[3] = (part == 9u) ? 0ULL : bad.extent[3];
        bad.extent[2] = (part == 10u) ? (1ULL << 63u) : bad.extent[2];
        ok = ok && (compression_context_encode(&bad) == COMPRESSION_ERROR);
    }
    // an encode by rows takes no plane of more than 1 along t or z, and no lattice before
    for (unsigned int part = 0u; part < 3u; part += 1u)
    {
        CompressionContextEncodeRequest bad = good;
        bad.coefficients = EMBED_NULL;
        bad.rows_read = check_rows;
        bad.rows_user = &one;
        bad.planes = (part == 0u) ? 1u : 2u;
        bad.extent[1] = (part == 1u) ? 2ULL : 1ULL;
        bad.previous = (part == 2u) ? s_before : EMBED_NULL;
        ok = ok && (compression_context_encode(&bad) == COMPRESSION_ERROR);
    }
    check_line("request", "an encode with a wrong part is refused", ok);
    EngineError error;
    const CompressionContextDecodeRequest back = check_decode_request(&one, &error);
    ok = (compression_context_decode(EMBED_NULL) != 0L) &&
         (compression_context_decode_begun(EMBED_NULL, &s_slots, &pending) != 0L) &&
         (compression_context_decode_begun(&back, &s_slots, EMBED_NULL) != 0L) &&
         (compression_context_decode_begun(&back, EMBED_NULL, &pending) == COMPRESSION_ERROR) &&
         (compression_context_decode_ended(EMBED_NULL, &pending) != 0L) &&
         (compression_context_decode_ended(&back, EMBED_NULL) == COMPRESSION_ERROR) &&
         (compression_context_decode_ended(&back, &pending) == COMPRESSION_ERROR);
    for (unsigned int part = 0u; part < 6u; part += 1u)
    {
        CompressionContextDecodeRequest bad = back;
        bad.coefficients = (part == 0u) ? EMBED_NULL : bad.coefficients;
        bad.stream = (part == 1u) ? EMBED_NULL : bad.stream;
        bad.bits += (part == 2u) ? 1ULL : 0ULL;
        bad.extent[0] = (part == 3u) ? 0ULL : bad.extent[0];
        bad.planes = (part == 4u) ? 3u : bad.planes;
        bad.error = (part == 5u) ? EMBED_NULL : bad.error;
        ok = ok && (compression_context_decode(&bad) == COMPRESSION_ERROR) &&
             (compression_context_decode_begun(&bad, &s_slots, &pending) == COMPRESSION_ERROR);
    }
    void *slots[1];
    compression_pending_released(EMBED_NULL);
    compression_pending_released(&pending);
    ok = ok && (compression_pending_slots(EMBED_NULL, slots, 0u, 1u) == 0u) &&
         (compression_pending_slots(&pending, EMBED_NULL, 0u, 1u) == 0u);
    check_line("request", "a decode with a wrong part is refused", ok);
}

// ---- the byte form ----

#define CHECK_BYTES_MOST ((2ULL * COMPRESSION_BYTES_BLOCK) + 1234ULL)
static unsigned char s_bytes[CHECK_BYTES_MOST];
static unsigned char s_bytes_back[CHECK_BYTES_MOST];

// the byte form of `count` bytes written, counted alone and read back
static int check_bytes_of(unsigned long long count)
{
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    const unsigned long long bound = compression_bytes_bound(count);
    unsigned char *const code =
        (unsigned char *)platform_cell_taken(bound + 1ULL, platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
    const unsigned long long length =
        (code != EMBED_NULL) ? compression_bytes_encode(s_bytes, count, code, bound, &error) : ~0ULL;
    const unsigned long long counted =
        (length != ~0ULL) ? compression_bytes_encode(s_bytes, count, EMBED_NULL, 0ULL, &error) : ~0ULL;
    int result = FAULT_REFUSED;
    if (counted != ~0ULL)
    {
        result = (counted != length) ? FAULT_WRONG
                                     : (!compression_bytes_decode(code, length, s_bytes_back, count, &error)
                                            ? FAULT_REFUSED
                                            : (check_same(s_bytes_back, s_bytes, count) ? FAULT_RIGHT : FAULT_WRONG));
    }
    platform_cell_released(code, platform_place_g_program_owner);
    return result;
}

static int run_bytes(void *context)
{
    return check_bytes_of(*(const unsigned long long *)context);
}

// three inputs at once beside the work of the caller: one of no byte, one of two blocks and a short one
static int run_bytes_beside(void *context)
{
    (void)context;
    static const unsigned long long s_counts[3] = {0ULL, COMPRESSION_BYTES_BLOCK + 99ULL, 500ULL};
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    CompressionBytesInput inputs[3];
    int ok = 1;
    for (unsigned int at = 0u; at < 3u; at += 1u)
    {
        inputs[at].in = s_bytes + (7u * at);
        inputs[at].count = s_counts[at];
        inputs[at].out = (unsigned char *)platform_cell_taken(compression_bytes_bound(s_counts[at]),
                                                              platform_place_g_program_owner, PLATFORM_TIER_TEMPORARY);
        inputs[at].length = 0ULL;
        ok = ok && (inputs[at].out != EMBED_NULL);
    }
    CompressionBytesPending pending = {EMBED_NULL};
    ok = ok && compression_bytes_begun(inputs, 3u, &pending, &error);
    ok = compression_bytes_ended(&pending, &error) && ok;
    int right = 1;
    for (unsigned int at = 0u; ok && right && (at < 3u); at += 1u)
    {
        ok = compression_bytes_decode(inputs[at].out, inputs[at].length, s_bytes_back, s_counts[at], &error);
        right = !ok || check_same(s_bytes_back, inputs[at].in, s_counts[at]);
    }
    for (unsigned int at = 3u; at > 0u; at -= 1u)
    {
        platform_cell_released(inputs[at - 1u].out, platform_place_g_program_owner);
    }
    return !right ? FAULT_WRONG : (ok ? FAULT_RIGHT : FAULT_REFUSED);
}

static void check_bytes(void)
{
    for (unsigned long long at = 0ULL; at < CHECK_BYTES_MOST; at += 1ULL)
    {
        s_bytes[at] = (unsigned char)(((at % 97ULL) < 90ULL) ? (at % 23ULL) : (unsigned int)check_draw(127LL));
    }
    check_line("bytes", "inputs of no byte, of one block and of more read back",
               (check_bytes_of(0ULL) == FAULT_RIGHT) && (check_bytes_of(1ULL) == FAULT_RIGHT) &&
                   (check_bytes_of(COMPRESSION_BYTES_BLOCK) == FAULT_RIGHT) &&
                   (check_bytes_of(CHECK_BYTES_MOST) == FAULT_RIGHT));
    FaultWalk walk;
    unsigned long long count = 3000ULL;
    check_line("bytes", "each cell that fails is a refusal",
               fault_walked(FAULT_EVERY, run_bytes, &count, &walk) && (walk.calls != 0ULL));
    check_line("bytes", "inputs that code beside the caller read back, and each cell that fails is a refusal",
               fault_walked(FAULT_EVERY, run_bytes_beside, EMBED_NULL, &walk) && (walk.calls != 0ULL));
    EngineError error;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &error, .bytes = EMBED_SIZEOF(error), .val = 0);
    CompressionBytesPending pending = {EMBED_NULL};
    unsigned char code[32];
    EMBED_CALL(memor.set, MemoriaCfg, .dst = code, .bytes = EMBED_SIZEOF(code), .val = 0xFF);
    int ok = compression_bytes_begun(EMBED_NULL, 0u, &pending, &error) && compression_bytes_ended(&pending, &error) &&
             (compression_bytes_encode(s_bytes, 100ULL, code, 1ULL, &error) == ~0ULL) &&
             !compression_bytes_decode(code, EMBED_SIZEOF(code), s_bytes_back, CHECK_BYTES_MOST, &error) &&
             !compression_bytes_decode(code, 0ULL, s_bytes_back, CHECK_BYTES_MOST, &error);
    // two lengths of blocks, the first past the code
    code[0] = 0x7Fu;
    code[1] = 0x01u;
    ok = ok && !compression_bytes_decode(code, EMBED_SIZEOF(code), s_bytes_back, CHECK_BYTES_MOST, &error) &&
         !compression_bytes_decode(code, 1ULL, s_bytes_back, 100ULL, &error);
    check_line("bytes", "a room too small, no input and a code that is not one", ok);
}

int program_main(int count, char **words)
{
    (void)words;
    if (count > 1)
    {
        CheckCase one = {"threads", {1ULL, 1ULL, CHECK_SIDE, CHECK_SIDE}, 1u, 0u, EMBED_NULL};
        check_drawn(&one, 20LL, 0);
        check_line("threads", "the code and the byte form go over the processors of the environment",
                   check_expected(&one) && (run_plain(&one) == FAULT_RIGHT) &&
                       (check_bytes_of(1000ULL) == FAULT_RIGHT));
    }
    else
    {
        check_cases();
        check_device_answers();
        check_streams();
        check_requests();
        check_bytes();
    }
    compression_cells_release(&s_cells);
    check_line("cells", "every cell went back", fault_cells() == 0ULL);
    VerbaLinea *const out = platform_line_out();
    mmgr_line_put(out, "  compression_check: ");
    mmgr_line_decimal(out, s_passed + s_failed, 1u);
    mmgr_line_put(out, " checks, ");
    mmgr_line_decimal(out, s_failed, 1u);
    mmgr_line_put(out, " failed\n");
    platform_line_out_ended();
    return (s_failed == 0u) ? 0 : 1;
}
