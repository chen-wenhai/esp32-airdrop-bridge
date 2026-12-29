#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Bounded, ESP-IDF-independent binary plist (bplist00) reader/writer.
// Supported reader types: Boolean, Integer, Data, ASCII String, UTF-16BE
// String, Array and Dictionary. Writer supports the same types; strings with
// valid non-ASCII UTF-8 are emitted as UTF-16BE and decoded back to UTF-8 by
// the reader. The module does not allocate memory; all output/capacity bounds
// are supplied by the caller. Limits are intentionally small (128 writer
// objects, 4096 parsed objects, no recursive traversal) to keep remote data
// from driving unbounded work.

#define AIRDROP_BPLIST_MAX_WRITE_OBJECTS 128U
#define AIRDROP_BPLIST_MAX_PARSE_OBJECTS 4096U
#define AIRDROP_BPLIST_INVALID_REF UINT32_MAX

typedef uint32_t airdrop_bplist_ref_t;

typedef struct {
    uint8_t *output;
    size_t capacity;
    size_t length;
    size_t offsets[AIRDROP_BPLIST_MAX_WRITE_OBJECTS];
    uint32_t count;
    bool failed;
} airdrop_bplist_writer_t;

typedef struct {
    const uint8_t *data;
    size_t length;
    size_t offset_table;
    size_t object_data_end;
    uint8_t offset_size;
    uint8_t ref_size;
    uint32_t object_count;
    uint32_t top_object;
} airdrop_bplist_view_t;

// Writer. add_* returns AIRDROP_BPLIST_INVALID_REF when the object cannot be
// encoded (invalid argument, capacity exhausted, object/reference limits).
// finish() appends the offset table/trailer and returns the total byte count,
// or 0 if the writer previously failed or root is invalid.
void airdrop_bplist_writer_init(airdrop_bplist_writer_t *writer, uint8_t *output,
                               size_t capacity);
airdrop_bplist_ref_t airdrop_bplist_writer_add_string(airdrop_bplist_writer_t *writer,
                                                      const char *utf8);
airdrop_bplist_ref_t airdrop_bplist_writer_add_uint(airdrop_bplist_writer_t *writer,
                                                     uint64_t value);
airdrop_bplist_ref_t airdrop_bplist_writer_add_bool(airdrop_bplist_writer_t *writer,
                                                    bool value);
airdrop_bplist_ref_t airdrop_bplist_writer_add_data(airdrop_bplist_writer_t *writer,
                                                    const uint8_t *data, size_t length);
airdrop_bplist_ref_t airdrop_bplist_writer_add_array(airdrop_bplist_writer_t *writer,
                                                     const airdrop_bplist_ref_t *items,
                                                     size_t count);
airdrop_bplist_ref_t airdrop_bplist_writer_add_dict(airdrop_bplist_writer_t *writer,
                                                    const airdrop_bplist_ref_t *keys,
                                                    const airdrop_bplist_ref_t *values,
                                                    size_t count);
size_t airdrop_bplist_writer_finish(airdrop_bplist_writer_t *writer,
                                    airdrop_bplist_ref_t root);

// Reader. parse() validates the magic, trailer, offset table and root object
// range. Getters validate the requested object's bounds before reading; a
// malformed/truncated object or out-of-range reference returns false.
// get_string() decodes ASCII or UTF-16BE (including surrogate pairs) to UTF-8,
// NUL-terminates, and truncates only at a complete UTF-8 codepoint when the
// caller buffer is too small. out_length receives the written byte count.
bool airdrop_bplist_parse(const uint8_t *data, size_t length,
                          airdrop_bplist_view_t *view);
bool airdrop_bplist_root_ref(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t *root);
bool airdrop_bplist_get_string(const airdrop_bplist_view_t *view,
                               airdrop_bplist_ref_t object, char *out,
                               size_t out_capacity, size_t *out_length);
bool airdrop_bplist_get_uint(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, uint64_t *value);
bool airdrop_bplist_get_bool(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, bool *value);
bool airdrop_bplist_get_data(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, const uint8_t **data,
                             size_t *length);
bool airdrop_bplist_get_array(const airdrop_bplist_view_t *view,
                              airdrop_bplist_ref_t object, uint32_t *count);
bool airdrop_bplist_get_array_item(const airdrop_bplist_view_t *view,
                                   airdrop_bplist_ref_t object, uint32_t index,
                                   airdrop_bplist_ref_t *item);
bool airdrop_bplist_get_dict(const airdrop_bplist_view_t *view,
                             airdrop_bplist_ref_t object, uint32_t *count);
bool airdrop_bplist_get_dict_item(const airdrop_bplist_view_t *view,
                                  airdrop_bplist_ref_t object, uint32_t index,
                                  airdrop_bplist_ref_t *key,
                                  airdrop_bplist_ref_t *value);
