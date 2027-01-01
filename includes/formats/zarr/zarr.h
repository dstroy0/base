// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
#ifndef ZARR_H
#define ZARR_H

#include "base/ingest/ingest.h"
#include "codecs/zstd/zstd_libzstd.h"

#ifdef __cplusplus
extern "C"
{
#endif

#define ZARR_ERROR (-1LL)

#define ZARR_CODECS 4u

    typedef enum
    {
        ZARR_FORMAT_V2 = 2,
        ZARR_FORMAT_V3 = 3,
        ZARR_FORMAT_N5 = 5
    } ZarrFormat;

    // A chain of codecs. A zstd codec keeps the level and checksum flag of its configuration. A bridge codes each chunk
    // again under them. libzstd's frame comes back byte for byte only under the settings that wrote it. A blosc codec
    // keeps the codec its configuration names for the streams inside it
    typedef struct
    {
        unsigned int count;
        EngineCodec codec[ZARR_CODECS];
        unsigned int crc32c;
        int zstd_level;
        unsigned int zstd_checksum;
        EngineCodec blosc_inner;
        unsigned int blosc_acceleration;
    } ZarrChain;

    typedef struct
    {
        ZarrFormat format;
        EngineArrayExtent extent;
        unsigned long long chunk[ENGINE_ARRAY_RANK];
        char separator;
        unsigned int prefixed;
        unsigned int big_endian;
        unsigned int order[ENGINE_ARRAY_RANK];
        ZarrChain chain;
        unsigned int sharded;
        unsigned long long inner[ENGINE_ARRAY_RANK];
        ZarrChain inner_chain;
        ZarrChain index_chain;
        unsigned int index_big_endian;
        unsigned int index_at_start;
        unsigned char fill[8];
    } ZarrLayout;

    typedef struct
    {
        const char *root;
        const ZarrLayout *layout;
        const EngineIngestTools *tools;
        unsigned long long first;
        unsigned long long end;
        unsigned char *out;
        unsigned long long out_capacity;
        // A box of the array, or EMBED_NULL. Where not EMBED_NULL, `low` and `high` give the first place of the box and
        // its end on each axis, and the read ignores `first` and `end`. The box's elements fill `out` in the array's
        // order
        const unsigned long long *low;
        const unsigned long long *high;
    } ZarrReadRequest;

    long long zarr_read(const ZarrReadRequest *request);

    // A read of boxes of one chunk that keeps the chunk's decode open between them. It holds the chunk file's path and
    // bytes, its zstd stream, and the count of the content's bytes that the stream gave
    typedef struct
    {
        char path[ENGINE_PATH_CAPACITY];
        unsigned long long file_bytes;
        ZstdStream stream;
        unsigned long long at;
        int open;
    } ZarrCursor;

    // The box of `request` into its `out`, as zarr_read gives it. Some boxes read through the cursor: a box inside
    // one chunk that is one run of its bytes. The chunk must be zstd with no checksum, and lie whole in its array. A
    // box at or past the cursor's place in the same chunk reads on from that place. A chunk's runs in order thus
    // decode it once.
    //
    // Each other box goes to zarr_read. The bytes of the box, or ZARR_ERROR
    long long zarr_cursor_read(ZarrCursor *cursor, const ZarrReadRequest *request);

    // The cursor open on the chunk of the box of `request`, as zarr_cursor_read opens it, with no byte read. A caller
    // opens it before it takes the cells of the box's read, and so the cursor's cells lie under them
    void zarr_cursor_opened(ZarrCursor *cursor, const ZarrReadRequest *request);

    // The cursor's cells back to the pool
    void zarr_cursor_released(ZarrCursor *cursor);

    // A shard of a zarr store holds a crystal for each image and the store's files as the members of its
    // construction set. An image is one array of the store at one channel. A chunk member's side bytes hold its record,
    // from which the writer codes the chunk again out of its image's elements. The side bytes of every other member
    // are its file's bytes.
    //
    // A record is little-endian 64-bit words. The first is the kind, then the zstd level as a two's complement word.
    // The checksum flag follows, with the release of libzstd that wrote the chunks in its bit 1 (zstd.h). Its bit 8
    // marks the block of an N5 dataset, whose file starts with a header.
    //
    // The word's bits 16 to 31 hold the version of the records of a shard, ZARR_SHARD_VERSION. A writer takes its own
    // version alone, since each version cuts an image into crystals by its own rule.
    //
    // The block holds the elements inside the array alone (N5, "Chunk storage"). Its bit 9 marks a block that holds
    // the whole chunk, as zarr-python writes one at the array's edge. Then come the big-endian flag, the image and the
    // bytes of an element. The fill value's bits, the rank and the c axis come last, or the rank where the array has no
    // c axis.
    //
    // Each axis then gives four words. They are its size, its chunk's size, the chunk's first place on it and the size
    // of a tile of the image on it. A blosc chunk's
    // record then holds the chunk's parse (blosc.h), from which the writer writes the chunk again out of its elements.
    // A zlib or gzip chunk's record holds a parse too: its form, 1 for zlib and 2 for gzip, then zlib's four settings
    // (deflate.h). A gzip chunk's parse ends with the bytes of its header, and the writer reckons its trailer.
    //
    // A chunk that no coder here writes again keeps its file as a part of the shard (KSH_PART_FILE in ksh.h). Its
    // record is of version 2. Its level is 0, and so are its checksum, its release and its N5 bits.
    //
    // ZARR_SHARD_WHOLE_WORDS words follow those of its axes. The first is the number of the file among the files of the
    // shard, from 0 in the order of the members. Four words hold the signum of the file's bytes. The last holds the
    // kind that the chunk decodes by, 1 to 4, with the N5 bits of its block.
    //
    // The tile is 0 on every axis where the image goes whole. Else each axis but the c axis has a tile. The image
    // then goes as the tiles of its grid that a chunk meets, in the array's order, the last axis the fastest. A tile
    // that no chunk meets has no crystal, and an image with no chunk has none
#define ZARR_SHARD_RAW 1ULL
#define ZARR_SHARD_ZSTD 2ULL
#define ZARR_SHARD_BLOSC 3ULL
#define ZARR_SHARD_DEFLATE 4ULL
#define ZARR_SHARD_WHOLE 5ULL
#define ZARR_SHARD_FLAG_N5 (1ULL << 8u)
#define ZARR_SHARD_FLAG_N5_WHOLE (1ULL << 9u)
#define ZARR_SHARD_VERSION 1ULL
#define ZARR_SHARD_VERSION_WHOLE 2ULL
#define ZARR_SHARD_WHOLE_WORDS 6u
#define ZARR_SHARD_VERSION_AT 16u
#define ZARR_SHARD_VERSION_MASK (0xFFFFULL << ZARR_SHARD_VERSION_AT)
#define ZARR_SHARD_HEAD_WORDS 9u
#define ZARR_SHARD_AXIS_WORDS 4u

    // 1 where zlib 1.3.1 writes the first chunk of a zlib or gzip array again from its elements. 1 also where the
    // array has no such chunk file. `array_root` is the array's folder. A store whose writer was another library,
    // zlib-ng among them, then goes with no bridge. A later chunk that zlib 1.3.1 does not write ends the shard's side
    int zarr_shard_deflate_tested(const ZarrLayout *layout, const char *array_root);

    // One of the store's arrays as a shard takes it. It holds its path under the store's root, empty at the root. It
    // also holds its layout, its first image and its c axis, or -1. Each channel of the c axis is an image, in order.
    // `tile` holds the size of a tile of its images on each axis, or 0 on each axis where they go whole
    typedef struct
    {
        const char *path;
        const ZarrLayout *layout;
        unsigned long long image;
        int channel_axis;
        unsigned long long tile[ENGINE_ARRAY_RANK];
    } ZarrShardArray;

    typedef struct
    {
        const char *root;
        const ZarrShardArray *arrays;
        unsigned int count;
        EngineSideBytes *side;
        EngineError *error;
    } ZarrShardRequest;

    // The construction set of the store at `root` into `side`: each file under the root a member, in the order of the
    // bytes of their names. A file whose name is the key of a chunk of an array takes a record, and every other file
    // its bytes. A chunk that does not decode is an error, and a note names it. A note also counts the chunks of each
    // array that go whole. 0, or -1 with the error set
    long zarr_shard_side(const ZarrShardRequest *request);

    // The bytes of member `member` of the store, whole, as a writer gives them: 1 to go on, 0 to stop with the error
    // the callee set
    typedef int (*ZarrShardSink)(void *context, unsigned long long member, const unsigned char *bytes,
                                 unsigned long long count);

    // The files that a shard of `side` holds as parts of their own: the chunks whose records are of ZARR_SHARD_WHOLE
    unsigned long long zarr_shard_files(const EngineSideBytes *side);

    // One file of a shard: its member, its number among the files, its bytes and its path. `next` is the member where
    // the search for the file after it starts
    typedef struct
    {
        unsigned long long next;
        unsigned long long member;
        unsigned long long number;
        unsigned long long bytes;
        char path[ENGINE_PATH_CAPACITY];
    } ZarrShardFile;

    // The next file of the shard of `side` into `file`, its path under `root`. A caller clears `file` before the first
    // call. 1, or 0 past the last file or where a path does not fit
    int zarr_shard_file_next(const EngineSideBytes *side, const char *root, ZarrShardFile *file);

    // 1 where the `count` bytes at `bytes` are the file that the record of member `member` names. Its count, its CRC-32
    // and its signum must agree. Else 0 with the error set, and a note names the file
    int zarr_shard_file_same(const EngineSideBytes *side, unsigned long long member, const unsigned char *bytes,
                             unsigned long long count, EngineError *error);

    // The `count` bytes of the file `number` of the shard, that of member `member`, into `into`: 1, or 0 where they do
    // not come
    typedef int (*ZarrShardFetch)(void *context, unsigned long long member, unsigned long long number,
                                  unsigned char *into, unsigned long long count);

    // The files that a writer gets its whole chunks from: their fetch with its context, and their count in the shard
    typedef struct
    {
        ZarrShardFetch fetch;
        void *context;
        unsigned long long count;
    } ZarrShardFiles;

    // The tile size of each array of `arrays` put in the records of its chunks in `side`. 0, or -1 with the error set
    long zarr_shard_tiled(EngineSideBytes *side, const ZarrShardArray *arrays, unsigned int count, EngineError *error);

    // The most bytes that the streamed chunks of a tiled image hold at one time. Each chunk holds its frame, its
    // coder's stream and the stream of its read. A slab's row meets each chunk across the axes after its cut. Each
    // of those chunks thus streams at one time.
    //
    // A side with whole chunks counts more. It counts the elements of the chunks that wait for their last tile. Then it
    // adds the file and the content of one whole chunk, as the writer compares one at a time. 0 where no chunk of the
    // side streams and none goes whole
    unsigned long long zarr_shard_working(const EngineSideBytes *side);

    // The chunks that the tiles of one image keep open at one time: their count, and the bytes of their elements or of
    // their streams. Of all the images, it takes that whose open chunks hold the most bytes. `tile_elements` and
    // `element_bytes` are of a tile of that image
    typedef struct
    {
        unsigned long long chunks;
        unsigned long long bytes;
        unsigned long long tile_elements;
        unsigned long long element_bytes;
    } ZarrShardHeld;

    // The most that the open chunks of a tiled image hold. Each count is 0 where every image goes whole. A chunk that
    // streams holds its frame and its streams, and each other chunk its elements. `bytes` also has the file and the
    // content of one whole chunk, where the side has one
    ZarrShardHeld zarr_shard_open_held(const EngineSideBytes *side);

    // A chunk that the writer fills from the tiles of its image: its member, and the count of its elements that the
    // tiles gave. A chunk whose tiles come as runs of its bytes in order goes to its coder as they come, and `frame`
    // takes its coded bytes. Each other chunk holds its elements in `raw` until the last of them comes
    typedef struct
    {
        unsigned long long member;
        unsigned char *raw;
        unsigned long long held;
        unsigned char *frame;
        ZstdLibzstdStream stream;
    } ZarrShardOpen;

    // A crystal of the shard: its image, and the place of its tile on each axis of the grid, counted in tiles. Each
    // place is 0 where the image goes whole, and on the c axis
    typedef struct
    {
        unsigned long long image;
        unsigned long long place[ENGINE_ARRAY_RANK];
    } ZarrShardCrystal;

    // The grid of the writer's image, from the record of its first chunk. It holds the image, its rank, c axis and
    // channel, and the bytes of an element. It also holds the size and the tile of each axis. `tiles` counts
    // the tiles that a chunk meets, 0 where the image goes whole
    typedef struct
    {
        unsigned long long image;
        unsigned int found;
        unsigned int rank;
        unsigned int channel_axis;
        unsigned long long channel;
        unsigned long long element_bytes;
        unsigned long long size[ENGINE_ARRAY_RANK];
        unsigned long long tile[ENGINE_ARRAY_RANK];
        unsigned long long tiles;
    } ZarrShardGrid;

    // A writer of a store from its construction set and its images in order. `chunks` counts the chunk members it
    // gave, and `bytes` the bytes of every member it gave. `tile` is the next tile of a tiled image, and `open` holds
    // the `opened` chunks that its tiles fill. The table has room for `open_most`, the most that the grids of the side
    // keep open at one time. `crystals` holds the `crystal_count` crystals of the shard in order, and `first` is the
    // first of the writer's image. Both tables are cells of the writer's own, which zarr_shard_released gives back
    typedef struct
    {
        const EngineSideBytes *side;
        ZarrShardSink sink;
        void *context;
        ZarrShardFiles files;
        unsigned long long image;
        unsigned long long chunks;
        unsigned long long bytes;
        ZarrShardGrid grid;
        unsigned long long tile;
        ZarrShardOpen *open;
        unsigned long long open_most;
        unsigned long long opened;
        ZarrShardCrystal *crystals;
        unsigned long long crystal_count;
        unsigned long long first;
    } ZarrShardWriter;

    // The writer begun over `side` with `sink` and its `context`, or EMBED_NULL where the writer only checks. The
    // writer's image is the first that has a chunk, and each next image is the next that has one. 0, or -1 with the
    // error set. A chunk whose record does not read is an error, and a note names the version of a record that is
    // not of the writer's. A begin that failed holds no table.
    //
    // `files` gives the files of the shard, or is EMBED_NULL for a shard with none. The records must name each file of
    // its count once, in the order of the members
    long zarr_shard_begun(ZarrShardWriter *writer, const EngineSideBytes *side, ZarrShardSink sink, void *context,
                          const ZarrShardFiles *files, EngineError *error);

    // The next image from its elements, the `count` bytes of its array at its channel. They lie in the array's order
    // with the c axis 1 long, each element least byte first. The writer codes each chunk of the image again. It checks
    // the chunk against its member's CRC-32 and bytes before the sink takes it. A whole chunk comes from its file,
    // whose content must be the elements of the image. 0, or -1 with the error set
    long zarr_shard_image(ZarrShardWriter *writer, const unsigned char *elements, unsigned long long count,
                          EngineError *error);

    // The tiles of the writer's next image, or 0 where it goes whole
    unsigned long long zarr_shard_tiles(ZarrShardWriter *writer);

    // The crystals of the shard that `writer` begun over: each tile that a chunk meets, and 1 for an image that goes
    // whole. An image with no chunk has none
    unsigned long long zarr_shard_crystals(const ZarrShardWriter *writer);

    // The box of the tile `ahead` tiles after the writer's next tile, in the array's places. Its first place on each
    // axis goes into `low`, and its end into `high`. On the c axis the box holds the image's channel alone. The grid
    // comes from zarr_shard_tiles for the image
    void zarr_shard_tile_box(const ZarrShardWriter *writer, unsigned long long ahead, unsigned long long *low,
                             unsigned long long *high);

    // The cells of each chunk that streams from the writer's next tile, taken before that tile. A chunk's cells last
    // for all of its tiles. Taken first, they lie under the cells that its tiles take and give back, and so leave no
    // hole in the pool. 0, or -1 with the error set
    long zarr_shard_ahead_opened(ZarrShardWriter *writer, EngineError *error);

    // The tiles from the writer's next tile up to the next tile that starts a chunk that streams. A batch of these
    // tiles takes no chunk's cells while it holds its own. 0 where the image has no tile left
    unsigned long long zarr_shard_tiles_open(ZarrShardWriter *writer);

    // The next tile of the writer's image from its elements, the `count` bytes of its box (zarr_shard_tile_box) in the
    // array's order with the c axis 1 long. Each chunk that the tile meets takes its part. A chunk that its tiles fill
    // whole goes as zarr_shard_image writes a chunk. The image ends with its last tile. 0, or -1 with the error set
    long zarr_shard_tile(ZarrShardWriter *writer, const unsigned char *elements, unsigned long long count,
                         EngineError *error);

    // The members outside the chunks checked and written, and each chunk found written. The bytes of every member, or
    // -1 with the error set
    long long zarr_shard_ended(ZarrShardWriter *writer, EngineError *error);

    // Each chunk that the writer still fills goes back to its pool, and then the writer's table, ended or not
    void zarr_shard_released(ZarrShardWriter *writer);

#ifdef __cplusplus
}
#endif

#endif
