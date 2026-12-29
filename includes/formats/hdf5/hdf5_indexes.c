// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// hdf5_indexes.c: the chunk indexes of a dataset that can grow: the extensible array, for one unlimited axis, and the
// version 2 B-tree, for more than one
//
// Each index gives the chunks that the file holds, and hdf5_chunk_place reads each of them, as for the other indexes.
// A chunk outside the read's rows, or one with no address, goes past. The extensible array keeps its first elements
// in its index block. Its later elements lie in data blocks, which the index block or its super blocks address. Each
// data block of a super block that is larger than a page lies in pages, and a bit of the super block marks each page
// that the file holds
#include "embed_types.h"
#include "hdf5_internal.h"
#include "memoria_operor/memoria_operor.h"
#include "platform/platform.h"

// the record types of the version 2 B-tree of chunks, without filters and with them
#define HDF5_TREE2_CHUNKS 10u
#define HDF5_TREE2_FILTERED_CHUNKS 11u

// the bytes of a signature, a version and a client number, the start of each block of the extensible array
#define HDF5_ARRAY_HEAD 6u

// the most super blocks that an array of 64 bits of elements can have
#define HDF5_ARRAY_SUPER_BLOCKS 65u

// The extensible array's sizes from its header and the place of each part of its index block
typedef struct
{
    Hdf5Gather *gather;
    int filtered;
    unsigned int element_bytes;
    unsigned int size_bytes;
    unsigned int offset_bytes;
    // the bytes of the offset of a block's first element, which each super block and data block holds
    unsigned int place_bytes;
    unsigned long long index_elements;
    unsigned long long block_least;
    unsigned long long page_elements;
    unsigned long long max_index;
    unsigned int super_blocks;
    unsigned int index_supers;
    unsigned long long index_blocks;
    // the axes in the order that the array counts them: the unlimited axis first, then the others in their order
    unsigned int order[ENGINE_ARRAY_RANK];
    unsigned long long down[ENGINE_ARRAY_RANK];
} Hdf5Array;

// One element of a chunk index read: the chunk's address, and its stored bytes and filter mask where it has filters
static void hdf5_index_element(const Hdf5Gather *gather, const unsigned char *element, int filtered,
                               unsigned int size_bytes, unsigned long long *address, unsigned long long *stored,
                               unsigned int *mask)
{
    const unsigned int offset_bytes = gather->file->offset_bytes;
    *address = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = element, .width = (mmgr_endian_width)offset_bytes);
    *stored = gather->chunk_bytes;
    *mask = 0u;
    if (filtered)
    {
        *stored = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &element[offset_bytes],
                             .width = (mmgr_endian_width)size_bytes);
        *mask = (unsigned int)EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &element[offset_bytes + size_bytes],
                                         .width = MMGR_ENDIAN_32);
    }
}

// The chunk at each axis's place `scaled`, in chunks, put through hdf5_chunk_place
static int hdf5_index_place(Hdf5Gather *gather, const unsigned long long *scaled, unsigned long long address,
                            unsigned long long stored, unsigned int mask)
{
    const Hdf5Object *const object = gather->object;
    unsigned long long origin[ENGINE_ARRAY_RANK];
    for (unsigned int axis = 0u; axis < object->rank; axis += 1u)
    {
        if (scaled[axis] > (~0ULL / object->chunk[axis]))
        {
            return hdf5_error(gather->file, "a chunk index entry past any place in the dataset");
        }
        origin[axis] = scaled[axis] * object->chunk[axis];
    }
    return hdf5_chunk_place(gather, origin, address, stored, mask);
}

static Hdf5Walk hdf5_tree2_chunk(Hdf5File *file, void *state, const unsigned char *record, embed_word record_bytes)
{
    Hdf5Gather *const gather = (Hdf5Gather *)state;
    const Hdf5Object *const object = gather->object;
    const int filtered = object->filter_count > 0u;
    const embed_word scaled_bytes = 8u * object->rank;
    const embed_word fixed_bytes = file->offset_bytes + scaled_bytes + (filtered ? 4u : 0u);
    const embed_word size_bytes = (record_bytes > fixed_bytes) ? (record_bytes - fixed_bytes) : 0u;
    if (filtered ? ((size_bytes < 1u) || (size_bytes > 8u)) : (record_bytes != fixed_bytes))
    {
        return hdf5_walk_error(file, "a chunk record of the version 2 B-tree whose size does not fit the dataset");
    }
    unsigned long long address = 0ULL;
    unsigned long long stored = 0ULL;
    unsigned int mask = 0u;
    hdf5_index_element(gather, record, filtered, (unsigned int)size_bytes, &address, &stored, &mask);
    const unsigned char *const offsets = &record[record_bytes - scaled_bytes];
    unsigned long long scaled[ENGINE_ARRAY_RANK];
    for (unsigned int axis = 0u; axis < object->rank; axis += 1u)
    {
        scaled[axis] = EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &offsets[8u * axis], .width = MMGR_ENDIAN_64);
    }
    return hdf5_index_place(gather, scaled, address, stored, mask) ? HDF5_WALK_ON : HDF5_WALK_FAILED;
}

int hdf5_chunk_tree2(Hdf5Gather *gather)
{
    const Hdf5Object *const object = gather->object;
    const unsigned int type = (object->filter_count > 0u) ? HDF5_TREE2_FILTERED_CHUNKS : HDF5_TREE2_CHUNKS;
    return hdf5_tree2_walk(gather->file, object->data_address, type, hdf5_tree2_chunk, gather, 0, 0u) !=
           HDF5_WALK_FAILED;
}

// The chunk of the array's element `linear` put through hdf5_chunk_place. The array counts its elements over the
// axes in its own order, the unlimited axis first
static int hdf5_array_element(Hdf5Array *array, unsigned long long linear, const unsigned char *element)
{
    const unsigned int rank = array->gather->object->rank;
    unsigned long long scaled[ENGINE_ARRAY_RANK];
    unsigned long long left = linear;
    for (unsigned int place = rank - 1u; place > 0u; place -= 1u)
    {
        const unsigned long long count = array->down[place - 1u] / array->down[place];
        scaled[array->order[place]] = left % count;
        left /= count;
    }
    scaled[array->order[0u]] = left;
    unsigned long long address = 0ULL;
    unsigned long long stored = 0ULL;
    unsigned int mask = 0u;
    hdf5_index_element(array->gather, element, array->filtered, array->size_bytes, &address, &stored, &mask);
    return hdf5_index_place(array->gather, scaled, address, stored, mask);
}

// The `count` elements at `elements`, the first of them element `linear`, each put through hdf5_array_element. The
// elements from the array's largest set index on go past
static int hdf5_array_elements(Hdf5Array *array, unsigned long long linear, const unsigned char *elements,
                               unsigned long long count)
{
    int ok = 1;
    for (unsigned long long element = 0ULL; ok && (element < count) && ((linear + element) < array->max_index);
         element += 1ULL)
    {
        ok = hdf5_array_element(array, linear + element, &elements[element * array->element_bytes]);
    }
    return ok;
}

// The head of a block of the array: its signature, version 0, the array's client, and the address of its header
static int hdf5_array_head(const Hdf5Array *array, const unsigned char *block, const char *signature)
{
    const Hdf5Object *const object = array->gather->object;
    return (EMBED_CALL(memor.cmp, MemoriaCfg, .src = block, .other = signature, .bytes = 4u) == 0) &&
           (block[4u] == 0u) && (block[5u] == (array->filtered ? 1u : 0u)) &&
           (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &block[HDF5_ARRAY_HEAD],
                       .width = (mmgr_endian_width)array->offset_bytes) == object->data_address);
}

// The data block at `address` of `elements` elements, its first one at `block_offset` past the index block's
// elements. `stated` is the offset that the block holds. `pages` holds a bit for each page of a paged block, high bit
// first, and EMBED_NULL marks each page as held
static int hdf5_array_data_block(Hdf5Array *array, unsigned long long address, unsigned long long block_offset,
                                 unsigned long long stated, unsigned long long elements, const unsigned char *pages)
{
    Hdf5File *const file = array->gather->file;
    const unsigned long long linear = array->index_elements + block_offset;
    if (hdf5_undefined(file, address) || (linear >= array->max_index))
    {
        return 1;
    }
    const embed_word head = HDF5_ARRAY_HEAD + array->offset_bytes + array->place_bytes;
    const int paged = elements > array->page_elements;
    // a paged block holds its head and its checksum, and its pages follow it, each with a checksum of its own
    const unsigned long long element_bytes = elements * array->element_bytes;
    const unsigned long long block_bytes = head + (paged ? 0ULL : element_bytes) + HDF5_SEAL_BYTES;
    unsigned char *const block = hdf5_load(file, address, block_bytes);
    if (block == EMBED_NULL)
    {
        return 0;
    }
    const int sound = hdf5_sealed(block, (embed_word)block_bytes) && hdf5_array_head(array, block, "EADB") &&
                      (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &block[HDF5_ARRAY_HEAD + array->offset_bytes],
                                  .width = (mmgr_endian_width)array->place_bytes) == stated);
    int ok = sound || hdf5_error(file, "an extensible array data block whose signature, offset or checksum is wrong");
    if (ok && !paged)
    {
        ok = hdf5_array_elements(array, linear, &block[head], elements);
    }
    platform_cell_released(block, platform_place_g_program_owner);
    const unsigned long long page_bytes = (array->page_elements * array->element_bytes) + HDF5_SEAL_BYTES;
    const unsigned long long page_count = paged ? (elements / array->page_elements) : 0ULL;
    for (unsigned long long page = 0ULL; ok && (page < page_count); page += 1ULL)
    {
        const unsigned long long first = linear + (page * array->page_elements);
        const int held = (pages == EMBED_NULL) || ((pages[page / 8ULL] & (0x80u >> (unsigned int)(page % 8ULL))) != 0u);
        if (!held || (first >= array->max_index))
        {
            continue;
        }
        unsigned char *const loaded = hdf5_load(file, address + block_bytes + (page * page_bytes), page_bytes);
        ok = (loaded != EMBED_NULL);
        ok = ok && (hdf5_sealed(loaded, (embed_word)page_bytes) ||
                    hdf5_error(file, "an extensible array data block page whose checksum does not match"));
        ok = ok && hdf5_array_elements(array, first, loaded, array->page_elements);
        platform_cell_released(loaded, platform_place_g_program_owner);
    }
    return ok;
}

// The super block `super` of the array at `address`, and each data block that it addresses
static int hdf5_array_super_block(Hdf5Array *array, unsigned long long address, unsigned int super,
                                  unsigned long long block_offset)
{
    Hdf5File *const file = array->gather->file;
    if (hdf5_undefined(file, address) || ((array->index_elements + block_offset) >= array->max_index))
    {
        return 1;
    }
    const unsigned long long blocks = 1ULL << (super / 2u);
    const unsigned long long elements = (1ULL << ((super + 1u) / 2u)) * array->block_least;
    const unsigned long long page_count = (elements > array->page_elements) ? (elements / array->page_elements) : 0ULL;
    const unsigned long long bits_bytes = (page_count + 7ULL) / 8ULL;
    const embed_word head = HDF5_ARRAY_HEAD + array->offset_bytes + array->place_bytes;
    const unsigned long long block_bytes =
        head + (blocks * bits_bytes) + (blocks * array->offset_bytes) + HDF5_SEAL_BYTES;
    unsigned char *const block = hdf5_load(file, address, block_bytes);
    if (block == EMBED_NULL)
    {
        return 0;
    }
    const int sound = hdf5_sealed(block, (embed_word)block_bytes) && hdf5_array_head(array, block, "EASB") &&
                      (EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &block[HDF5_ARRAY_HEAD + array->offset_bytes],
                                  .width = (mmgr_endian_width)array->place_bytes) == block_offset);
    int ok = sound || hdf5_error(file, "an extensible array super block whose signature, offset or checksum is wrong");
    const unsigned char *const addresses = &block[head + (blocks * bits_bytes)];
    for (unsigned long long data = 0ULL; ok && (data < blocks); data += 1ULL)
    {
        const unsigned long long data_address =
            EMBED_CALL(parva_extremitas.rd, EndianCfg, .src = &addresses[data * array->offset_bytes],
                       .width = (mmgr_endian_width)array->offset_bytes);
        const unsigned char *const pages = (page_count != 0ULL) ? &block[head + (data * bits_bytes)] : EMBED_NULL;
        const unsigned long long offset = block_offset + (data * elements);
        ok = hdf5_array_data_block(array, data_address, offset, offset, elements, pages);
    }
    platform_cell_released(block, platform_place_g_program_owner);
    return ok;
}

// The array's header at the dataset's index address read into `array`, with its axes in the array's order. 1, or 0
// with the reason set
static int hdf5_array_header(Hdf5Gather *gather, Hdf5Array *array, unsigned long long *index_address)
{
    Hdf5File *const file = gather->file;
    const Hdf5Object *const object = gather->object;
    const unsigned long long total = 12ULL + (6ULL * file->length_bytes) + file->offset_bytes + HDF5_SEAL_BYTES;
    unsigned char *const header = hdf5_load(file, object->data_address, total);
    if (header == EMBED_NULL)
    {
        return 0;
    }
    Hdf5Cursor cursor = {header, (embed_word)total, 4u, 0};
    const unsigned int version = (unsigned int)hdf5_take(&cursor, 1u);
    const unsigned int client = (unsigned int)hdf5_take(&cursor, 1u);
    array->element_bytes = (unsigned int)hdf5_take(&cursor, 1u);
    const unsigned int count_bits = (unsigned int)hdf5_take(&cursor, 1u);
    array->index_elements = hdf5_take(&cursor, 1u);
    array->block_least = hdf5_take(&cursor, 1u);
    const unsigned long long super_least = hdf5_take(&cursor, 1u);
    const unsigned int page_bits = (unsigned int)hdf5_take(&cursor, 1u);
    for (unsigned int skipped = 0u; skipped < 4u; skipped += 1u)
    {
        (void)hdf5_take(&cursor, file->length_bytes);
    }
    array->max_index = hdf5_take(&cursor, file->length_bytes);
    (void)hdf5_take(&cursor, file->length_bytes);
    *index_address = hdf5_take(&cursor, file->offset_bytes);
    const int sound = !cursor.broken &&
                      (EMBED_CALL(memor.cmp, MemoriaCfg, .src = header, .other = "EAHD", .bytes = 4u) == 0) &&
                      (version == 0u) && hdf5_sealed(header, (embed_word)total);
    platform_cell_released(header, platform_place_g_program_owner);
    if (!sound)
    {
        return hdf5_error(file, "an extensible array header whose signature or checksum does not match");
    }
    array->gather = gather;
    array->filtered = object->filter_count > 0u;
    array->offset_bytes = file->offset_bytes;
    array->place_bytes = (count_bits + 7u) / 8u;
    array->size_bytes = array->filtered ? (array->element_bytes - file->offset_bytes - 4u) : 0u;
    const unsigned int least_bits = hdf5_log2(array->block_least);
    const int sized = array->filtered ? ((array->element_bytes > (file->offset_bytes + 4u)) &&
                                         (array->element_bytes <= (file->offset_bytes + 12u)))
                                      : (array->element_bytes == file->offset_bytes);
    const int shaped = sized && (client == (array->filtered ? 1u : 0u)) && (count_bits >= 1u) && (count_bits <= 64u) &&
                       hdf5_power_of_two(array->block_least) && hdf5_power_of_two(super_least) &&
                       (super_least >= 2ULL) && (least_bits <= count_bits) && (page_bits < 32u) &&
                       (array->max_index <= file->file_bytes);
    if (!shaped)
    {
        return hdf5_error(file, "an extensible array header that does not fit the dataset");
    }
    array->page_elements = 1ULL << page_bits;
    array->super_blocks = 1u + (count_bits - least_bits);
    array->index_supers = 2u * hdf5_log2(super_least);
    array->index_blocks = 2ULL * (super_least - 1ULL);
    if ((array->super_blocks > HDF5_ARRAY_SUPER_BLOCKS) || (array->index_supers > array->super_blocks))
    {
        return hdf5_error(file, "an extensible array of more super blocks than its count of elements allows");
    }
    // The array counts the unlimited axis first and the other axes after it in their order, each axis over the
    // chunks of its largest size
    const unsigned int rank = object->rank;
    unsigned int unlimited = rank;
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        unlimited =
            ((unlimited == rank) && (object->max[axis] == hdf5_all_ones(file->length_bytes))) ? axis : unlimited;
    }
    if (unlimited == rank)
    {
        return hdf5_error(file, "an extensible array chunk index on a dataset with no unlimited axis");
    }
    array->order[0u] = unlimited;
    unsigned int place = 1u;
    for (unsigned int axis = 0u; axis < rank; axis += 1u)
    {
        if (axis != unlimited)
        {
            array->order[place] = axis;
            place += 1u;
        }
    }
    // down[place] is the count of chunks of one step on the axis at `place`
    array->down[rank - 1u] = 1ULL;
    for (unsigned int at = rank - 1u; at > 0u; at -= 1u)
    {
        const unsigned long long count = gather->range[array->order[at]];
        if ((count == 0ULL) || (array->down[at] > (~0ULL / count)))
        {
            return hdf5_error(file, "an extensible array whose chunk grid overflows");
        }
        array->down[at - 1u] = array->down[at] * count;
    }
    return 1;
}

int hdf5_chunk_extensible(Hdf5Gather *gather)
{
    Hdf5File *const file = gather->file;
    const Hdf5Object *const object = gather->object;
    if (hdf5_undefined(file, object->data_address))
    {
        return 1;
    }
    Hdf5Array array;
    EMBED_CALL(memor.set, MemoriaCfg, .dst = &array, .bytes = EMBED_SIZEOF(array), .val = 0);
    unsigned long long index_address = 0ULL;
    if (!hdf5_array_header(gather, &array, &index_address))
    {
        return 0;
    }
    if (hdf5_undefined(file, index_address))
    {
        return 1;
    }
    const unsigned long long super_addresses = array.super_blocks - array.index_supers;
    const unsigned long long elements_at = HDF5_ARRAY_HEAD + array.offset_bytes;
    const unsigned long long blocks_at = elements_at + (array.index_elements * array.element_bytes);
    const unsigned long long supers_at = blocks_at + (array.index_blocks * array.offset_bytes);
    const unsigned long long index_bytes = supers_at + (super_addresses * array.offset_bytes) + HDF5_SEAL_BYTES;
    // the index block ends with this call: a cell of the temporary tier
    unsigned char *const index = hdf5_load(file, index_address, index_bytes);
    if (index == EMBED_NULL)
    {
        return 0;
    }
    int ok = (hdf5_sealed(index, (embed_word)index_bytes) && hdf5_array_head(&array, index, "EAIB")) ||
             hdf5_error(file, "an extensible array index block whose signature or checksum does not match");
    ok = ok && hdf5_array_elements(&array, 0ULL, &index[elements_at], array.index_elements);
    // Each super block holds 2 to the power of half its number of data blocks, each of 2 to the power of half its
    // number plus one times the least elements of a block. The index block addresses the data blocks of its first
    // super blocks itself
    unsigned long long block_offset = 0ULL;
    unsigned long long data = 0ULL;
    for (unsigned int super = 0u; ok && (super < array.super_blocks); super += 1u)
    {
        const unsigned long long blocks = 1ULL << (super / 2u);
        const unsigned long long elements = (1ULL << ((super + 1u) / 2u)) * array.block_least;
        if (super < array.index_supers)
        {
            for (unsigned long long block = 0ULL; ok && (block < blocks); block += 1ULL)
            {
                const unsigned long long data_address = EMBED_CALL(
                    parva_extremitas.rd, EndianCfg, .src = &index[blocks_at + ((data + block) * array.offset_bytes)],
                    .width = (mmgr_endian_width)array.offset_bytes);
                // libhdf5 states the offset of such a block as the super block's first element plus the number of
                // the block among all those of the index block times its elements
                ok = (data + block) < array.index_blocks;
                ok = ok && hdf5_array_data_block(&array, data_address, block_offset + (block * elements),
                                                 block_offset + ((data + block) * elements), elements, EMBED_NULL);
            }
            data += blocks;
        }
        else
        {
            const unsigned long long super_address =
                EMBED_CALL(parva_extremitas.rd, EndianCfg,
                           .src = &index[supers_at + ((super - array.index_supers) * array.offset_bytes)],
                           .width = (mmgr_endian_width)array.offset_bytes);
            ok = hdf5_array_super_block(&array, super_address, super, block_offset);
        }
        // the elements of this super block, past which the count stops where it passes the largest set index
        if (blocks > ((~0ULL - block_offset) / elements))
        {
            break;
        }
        block_offset += blocks * elements;
        if ((array.index_elements + block_offset) >= array.max_index)
        {
            break;
        }
    }
    platform_cell_released(index, platform_place_g_program_owner);
    return ok;
}
