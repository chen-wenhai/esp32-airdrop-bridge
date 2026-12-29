#include "airdrop_bplist.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static bool dict_lookup(const airdrop_bplist_view_t *view, airdrop_bplist_ref_t dict,
                        const char *wanted, airdrop_bplist_ref_t *value)
{
    uint32_t count = 0;
    if (!airdrop_bplist_get_dict(view, dict, &count)) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        airdrop_bplist_ref_t key_ref = 0;
        airdrop_bplist_ref_t value_ref = 0;
        if (!airdrop_bplist_get_dict_item(view, dict, i, &key_ref, &value_ref)) {
            return false;
        }
        char key[64] = "";
        size_t key_length = 0;
        if (!airdrop_bplist_get_string(view, key_ref, key, sizeof(key), &key_length)) {
            return false;
        }
        if (strcmp(key, wanted) == 0) {
            if (value != NULL) {
                *value = value_ref;
            }
            return true;
        }
    }
    return false;
}

static void test_roundtrip_all_types(void)
{
    static const uint8_t blob[] = {0x00, 0x01, 0x7f, 0x80, 0xff, 0x10, 0x20};
    static const char unicode[] =
        "\xE6\xB5\x8B\xE8\xAF\x95\xE6\x96\x87\xE4\xBB\xB6\xF0\x9F\x93\x84.txt";
    static uint8_t output[2048];
    airdrop_bplist_writer_t writer;
    airdrop_bplist_writer_init(&writer, output, sizeof(output));

    const airdrop_bplist_ref_t key_bool = airdrop_bplist_writer_add_string(&writer, "enabled");
    const airdrop_bplist_ref_t val_bool = airdrop_bplist_writer_add_bool(&writer, true);
    const airdrop_bplist_ref_t key_false = airdrop_bplist_writer_add_string(&writer, "disabled");
    const airdrop_bplist_ref_t val_false = airdrop_bplist_writer_add_bool(&writer, false);
    const airdrop_bplist_ref_t key_u8 = airdrop_bplist_writer_add_string(&writer, "u8");
    const airdrop_bplist_ref_t val_u8 = airdrop_bplist_writer_add_uint(&writer, 255);
    const airdrop_bplist_ref_t key_u16 = airdrop_bplist_writer_add_string(&writer, "u16");
    const airdrop_bplist_ref_t val_u16 = airdrop_bplist_writer_add_uint(&writer, 65535);
    const airdrop_bplist_ref_t key_u32 = airdrop_bplist_writer_add_string(&writer, "u32");
    const airdrop_bplist_ref_t val_u32 = airdrop_bplist_writer_add_uint(&writer, 4294967295U);
    const airdrop_bplist_ref_t key_u64 = airdrop_bplist_writer_add_string(&writer, "u64");
    const airdrop_bplist_ref_t val_u64 =
        airdrop_bplist_writer_add_uint(&writer, UINT64_C(0x1122334455667788));
    const airdrop_bplist_ref_t key_text = airdrop_bplist_writer_add_string(&writer, "text");
    const airdrop_bplist_ref_t val_text =
        airdrop_bplist_writer_add_string(&writer, unicode);
    const airdrop_bplist_ref_t key_blob = airdrop_bplist_writer_add_string(&writer, "blob");
    const airdrop_bplist_ref_t val_blob =
        airdrop_bplist_writer_add_data(&writer, blob, sizeof(blob));
    const airdrop_bplist_ref_t key_items = airdrop_bplist_writer_add_string(&writer, "items");
    const airdrop_bplist_ref_t item_uint = airdrop_bplist_writer_add_uint(&writer, 7);
    const airdrop_bplist_ref_t item_text =
        airdrop_bplist_writer_add_string(&writer, "\xE4\xB8\xAD\xE6\x96\x87");
    const airdrop_bplist_ref_t item_bool = airdrop_bplist_writer_add_bool(&writer, false);
    const airdrop_bplist_ref_t items[3] = {item_uint, item_text, item_bool};
    const airdrop_bplist_ref_t val_items =
        airdrop_bplist_writer_add_array(&writer, items, 3);
    const airdrop_bplist_ref_t key_nested = airdrop_bplist_writer_add_string(&writer, "nested");
    const airdrop_bplist_ref_t nested_key = airdrop_bplist_writer_add_string(&writer, "k");
    const airdrop_bplist_ref_t nested_val = airdrop_bplist_writer_add_string(&writer, "v");
    const airdrop_bplist_ref_t val_nested =
        airdrop_bplist_writer_add_dict(&writer, &nested_key, &nested_val, 1);

    const airdrop_bplist_ref_t keys[10] = {
        key_bool, key_false, key_u8, key_u16, key_u32,
        key_u64, key_text, key_blob, key_items, key_nested};
    const airdrop_bplist_ref_t values[10] = {
        val_bool, val_false, val_u8, val_u16, val_u32,
        val_u64, val_text, val_blob, val_items, val_nested};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, keys, values, 10);
    const size_t length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(length > 200 && length < sizeof(output));
    CHECK(memcmp(output, "bplist00", 8) == 0);

    airdrop_bplist_view_t view;
    CHECK(airdrop_bplist_parse(output, length, &view));
    airdrop_bplist_ref_t parsed_root = AIRDROP_BPLIST_INVALID_REF;
    CHECK(airdrop_bplist_root_ref(&view, &parsed_root));
    CHECK(parsed_root == root);
    uint32_t count = 0;
    CHECK(airdrop_bplist_get_dict(&view, parsed_root, &count) && count == 10);

    airdrop_bplist_ref_t value = AIRDROP_BPLIST_INVALID_REF;
    bool flag = false;
    uint64_t number = 0;
    char text[128] = "";
    size_t text_length = 0;
    CHECK(dict_lookup(&view, parsed_root, "enabled", &value));
    CHECK(airdrop_bplist_get_bool(&view, value, &flag) && flag);
    CHECK(dict_lookup(&view, parsed_root, "disabled", &value));
    CHECK(airdrop_bplist_get_bool(&view, value, &flag) && !flag);
    CHECK(dict_lookup(&view, parsed_root, "u8", &value));
    CHECK(airdrop_bplist_get_uint(&view, value, &number) && number == 255);
    CHECK(dict_lookup(&view, parsed_root, "u16", &value));
    CHECK(airdrop_bplist_get_uint(&view, value, &number) && number == 65535);
    CHECK(dict_lookup(&view, parsed_root, "u32", &value));
    CHECK(airdrop_bplist_get_uint(&view, value, &number) && number == 4294967295U);
    CHECK(dict_lookup(&view, parsed_root, "u64", &value));
    CHECK(airdrop_bplist_get_uint(&view, value, &number) &&
          number == UINT64_C(0x1122334455667788));
    CHECK(dict_lookup(&view, parsed_root, "text", &value));
    CHECK(airdrop_bplist_get_string(&view, value, text, sizeof(text), &text_length));
    CHECK(strcmp(text, unicode) == 0 && text_length == strlen(unicode));
    CHECK(dict_lookup(&view, parsed_root, "blob", &value));
    const uint8_t *data = NULL;
    size_t data_length = 0;
    CHECK(airdrop_bplist_get_data(&view, value, &data, &data_length));
    CHECK(data_length == sizeof(blob) && memcmp(data, blob, sizeof(blob)) == 0);
    // Type mismatch getters reject.
    CHECK(!airdrop_bplist_get_string(&view, val_u64, text, sizeof(text), &text_length));
    CHECK(!airdrop_bplist_get_uint(&view, val_text, &number));
    CHECK(!airdrop_bplist_get_bool(&view, val_u8, &flag));
    CHECK(!airdrop_bplist_get_data(&view, val_items, &data, &data_length));

    CHECK(dict_lookup(&view, parsed_root, "items", &value));
    uint32_t item_count = 0;
    CHECK(airdrop_bplist_get_array(&view, value, &item_count) && item_count == 3);
    airdrop_bplist_ref_t item = AIRDROP_BPLIST_INVALID_REF;
    CHECK(airdrop_bplist_get_array_item(&view, value, 0, &item));
    CHECK(airdrop_bplist_get_uint(&view, item, &number) && number == 7);
    CHECK(airdrop_bplist_get_array_item(&view, value, 1, &item));
    CHECK(airdrop_bplist_get_string(&view, item, text, sizeof(text), &text_length));
    CHECK(strcmp(text, "\xE4\xB8\xAD\xE6\x96\x87") == 0);
    CHECK(airdrop_bplist_get_array_item(&view, value, 2, &item));
    CHECK(airdrop_bplist_get_bool(&view, item, &flag) && !flag);
    CHECK(!airdrop_bplist_get_array_item(&view, value, 3, &item));
    CHECK(dict_lookup(&view, parsed_root, "nested", &value));
    uint32_t nested_count = 0;
    CHECK(airdrop_bplist_get_dict(&view, value, &nested_count) && nested_count == 1);
    airdrop_bplist_ref_t nested_value = AIRDROP_BPLIST_INVALID_REF;
    CHECK(dict_lookup(&view, value, "k", &nested_value));
    CHECK(airdrop_bplist_get_string(&view, nested_value, text, sizeof(text), &text_length));
    CHECK(strcmp(text, "v") == 0);
    CHECK(!dict_lookup(&view, value, "missing", NULL));
}

static void test_string_boundaries(void)
{
    static uint8_t output[4096];
    airdrop_bplist_writer_t writer;
    // UTF-16 length encoding boundaries: inline, 8-bit and 16-bit lengths.
    char text8[8 + 1];
    memset(text8, 'a', 8);
    text8[8] = '\0';
    char greek_units16[33]; // 16 two-byte UTF-8 characters -> 16 UTF-16 units.
    size_t position = 0;
    for (unsigned i = 0; i < 16; ++i) {
        memcpy(greek_units16 + position, "\xCE\xB1", 2);
        position += 2;
    }
    greek_units16[position] = '\0';
    static const char long_ascii[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    const airdrop_bplist_ref_t k1 = airdrop_bplist_writer_add_string(&writer, "inline");
    const airdrop_bplist_ref_t v1 = airdrop_bplist_writer_add_string(&writer, text8);
    const airdrop_bplist_ref_t k2 = airdrop_bplist_writer_add_string(&writer, "utf16");
    const airdrop_bplist_ref_t v2 = airdrop_bplist_writer_add_string(&writer, greek_units16);
    const airdrop_bplist_ref_t k3 = airdrop_bplist_writer_add_string(&writer, "long");
    const airdrop_bplist_ref_t v3 = airdrop_bplist_writer_add_string(&writer, long_ascii);
    const airdrop_bplist_ref_t keys[3] = {k1, k2, k3};
    const airdrop_bplist_ref_t values[3] = {v1, v2, v3};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, keys, values, 3);
    const size_t length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(length > 300 && length < sizeof(output));
    airdrop_bplist_view_t view;
    CHECK(airdrop_bplist_parse(output, length, &view));
    airdrop_bplist_ref_t value = AIRDROP_BPLIST_INVALID_REF;
    char text[512] = "";
    size_t text_length = 0;
    CHECK(dict_lookup(&view, root, "inline", &value));
    CHECK(airdrop_bplist_get_string(&view, value, text, sizeof(text), &text_length));
    CHECK(strcmp(text, text8) == 0);
    CHECK(dict_lookup(&view, root, "utf16", &value));
    CHECK(airdrop_bplist_get_string(&view, value, text, sizeof(text), &text_length));
    CHECK(strcmp(text, greek_units16) == 0);
    CHECK(dict_lookup(&view, root, "long", &value));
    CHECK(airdrop_bplist_get_string(&view, value, text, sizeof(text), &text_length));
    CHECK(strcmp(text, long_ascii) == 0 && text_length == strlen(long_ascii));

    // Truncation by caller buffer stops at a complete UTF-8 codepoint.
    CHECK(dict_lookup(&view, root, "utf16", &value));
    char small[6];
    CHECK(airdrop_bplist_get_string(&view, value, small, sizeof(small), &text_length));
    CHECK(text_length == 4 && memcmp(small, "\xCE\xB1\xCE\xB1\0", 5) == 0);
    char tiny[1];
    CHECK(airdrop_bplist_get_string(&view, value, tiny, sizeof(tiny), &text_length));
    CHECK(tiny[0] == '\0' && text_length == 0);
    CHECK(!airdrop_bplist_get_string(&view, value, NULL, 8, &text_length));
    CHECK(!airdrop_bplist_get_string(&view, value, text, 0, &text_length));
}

static void test_collection_and_writer_limits(void)
{
    static uint8_t output[8192];
    airdrop_bplist_writer_t writer;
    airdrop_bplist_writer_init(&writer, output, sizeof(output));

    airdrop_bplist_ref_t items[20];
    for (unsigned i = 0; i < 20; ++i) {
        items[i] = airdrop_bplist_writer_add_uint(&writer, i * 3U);
    }
    const airdrop_bplist_ref_t array =
        airdrop_bplist_writer_add_array(&writer, items, 20);
    const size_t length = airdrop_bplist_writer_finish(&writer, array);
    CHECK(length > 60 && length < sizeof(output));
    airdrop_bplist_view_t view;
    CHECK(airdrop_bplist_parse(output, length, &view));
    uint32_t count = 0;
    CHECK(airdrop_bplist_get_array(&view, array, &count) && count == 20);
    for (unsigned i = 0; i < 20; ++i) {
        airdrop_bplist_ref_t item = AIRDROP_BPLIST_INVALID_REF;
        uint64_t number = 0;
        CHECK(airdrop_bplist_get_array_item(&view, array, i, &item));
        CHECK(airdrop_bplist_get_uint(&view, item, &number) && number == i * 3U);
    }

    // Empty data, empty string, and empty collections are valid.
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    const airdrop_bplist_ref_t key_s = airdrop_bplist_writer_add_string(&writer, "s");
    const airdrop_bplist_ref_t val_s = airdrop_bplist_writer_add_string(&writer, "");
    const airdrop_bplist_ref_t key_d = airdrop_bplist_writer_add_string(&writer, "d");
    const airdrop_bplist_ref_t val_d = airdrop_bplist_writer_add_data(&writer, NULL, 0);
    const airdrop_bplist_ref_t key_a = airdrop_bplist_writer_add_string(&writer, "a");
    const airdrop_bplist_ref_t val_a = airdrop_bplist_writer_add_array(&writer, NULL, 0);
    const airdrop_bplist_ref_t key_o = airdrop_bplist_writer_add_string(&writer, "o");
    const airdrop_bplist_ref_t val_o =
        airdrop_bplist_writer_add_dict(&writer, NULL, NULL, 0);
    const airdrop_bplist_ref_t keys[4] = {key_s, key_d, key_a, key_o};
    const airdrop_bplist_ref_t values[4] = {val_s, val_d, val_a, val_o};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, keys, values, 4);
    const size_t empty_length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(empty_length > 40 && empty_length < sizeof(output));
    CHECK(airdrop_bplist_parse(output, empty_length, &view));
    airdrop_bplist_ref_t value = AIRDROP_BPLIST_INVALID_REF;
    char text[8] = "";
    size_t text_length = 0;
    CHECK(dict_lookup(&view, root, "s", &value));
    CHECK(airdrop_bplist_get_string(&view, value, text, sizeof(text), &text_length));
    CHECK(text[0] == '\0' && text_length == 0);
    CHECK(dict_lookup(&view, root, "d", &value));
    const uint8_t *empty_data = NULL;
    CHECK(airdrop_bplist_get_data(&view, value, &empty_data, &text_length));
    CHECK(text_length == 0);
    CHECK(dict_lookup(&view, root, "a", &value));
    CHECK(airdrop_bplist_get_array(&view, value, &count) && count == 0);
    CHECK(dict_lookup(&view, root, "o", &value));
    CHECK(airdrop_bplist_get_dict(&view, value, &count) && count == 0);

    // Invalid writer arguments and object/reference limits.
    airdrop_bplist_writer_init(&writer, output, 4);
    CHECK(airdrop_bplist_writer_add_bool(&writer, true) == AIRDROP_BPLIST_INVALID_REF);
    CHECK(airdrop_bplist_writer_finish(&writer, 0) == 0);

    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    CHECK(airdrop_bplist_writer_add_string(&writer, NULL) == AIRDROP_BPLIST_INVALID_REF);
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    CHECK(airdrop_bplist_writer_add_string(&writer, "bad\xff") ==
          AIRDROP_BPLIST_INVALID_REF);
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    CHECK(airdrop_bplist_writer_add_data(&writer, NULL, 1) == AIRDROP_BPLIST_INVALID_REF);
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    const airdrop_bplist_ref_t bad_refs[1] = {99};
    CHECK(airdrop_bplist_writer_add_array(&writer, bad_refs, 1) ==
          AIRDROP_BPLIST_INVALID_REF);
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    const airdrop_bplist_ref_t key_valid = airdrop_bplist_writer_add_string(&writer, "a");
    const airdrop_bplist_ref_t bad_value = 99;
    CHECK(airdrop_bplist_writer_add_dict(&writer, &key_valid, &bad_value, 1) ==
          AIRDROP_BPLIST_INVALID_REF);

    // More than 128 writer objects fails with INVALID_REF.
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    airdrop_bplist_ref_t last = 0;
    for (unsigned i = 0; i < AIRDROP_BPLIST_MAX_WRITE_OBJECTS; ++i) {
        last = airdrop_bplist_writer_add_bool(&writer, true);
        CHECK(last != AIRDROP_BPLIST_INVALID_REF);
    }
    CHECK(airdrop_bplist_writer_add_bool(&writer, true) == AIRDROP_BPLIST_INVALID_REF);
    CHECK(airdrop_bplist_writer_finish(&writer, last) == 0);

    // Exact-capacity success and one-byte-short failure.
    static uint8_t small[256];
    airdrop_bplist_writer_init(&writer, small, sizeof(small));
    const airdrop_bplist_ref_t key = airdrop_bplist_writer_add_string(&writer, "key");
    const airdrop_bplist_ref_t val = airdrop_bplist_writer_add_string(&writer, "value");
    const airdrop_bplist_ref_t small_root =
        airdrop_bplist_writer_add_dict(&writer, &key, &val, 1);
    const size_t exact = airdrop_bplist_writer_finish(&writer, small_root);
    CHECK(exact > 40 && exact < sizeof(small));
    static uint8_t exact_copy[256];
    airdrop_bplist_writer_init(&writer, exact_copy, exact);
    const airdrop_bplist_ref_t key2 = airdrop_bplist_writer_add_string(&writer, "key");
    const airdrop_bplist_ref_t val2 = airdrop_bplist_writer_add_string(&writer, "value");
    const airdrop_bplist_ref_t root2 =
        airdrop_bplist_writer_add_dict(&writer, &key2, &val2, 1);
    CHECK(airdrop_bplist_writer_finish(&writer, root2) == exact);
    CHECK(memcmp(small, exact_copy, exact) == 0);
    airdrop_bplist_writer_init(&writer, exact_copy, exact - 1);
    const airdrop_bplist_ref_t key3 = airdrop_bplist_writer_add_string(&writer, "key");
    const airdrop_bplist_ref_t val3 = airdrop_bplist_writer_add_string(&writer, "value");
    const airdrop_bplist_ref_t root3 =
        airdrop_bplist_writer_add_dict(&writer, &key3, &val3, 1);
    CHECK(airdrop_bplist_writer_finish(&writer, root3) == 0);
}

static void test_parse_malformed(void)
{
    static uint8_t sample[256];
    airdrop_bplist_writer_t writer;
    airdrop_bplist_writer_init(&writer, sample, sizeof(sample));
    const airdrop_bplist_ref_t key = airdrop_bplist_writer_add_string(&writer, "k");
    const airdrop_bplist_ref_t value = airdrop_bplist_writer_add_uint(&writer, 1);
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, &key, &value, 1);
    const size_t length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(length > 40 && length < sizeof(sample));

    airdrop_bplist_view_t view;
    CHECK(airdrop_bplist_parse(sample, length, &view));
    CHECK(view.top_object == root && view.object_count == 3);
    CHECK(view.offset_size == 1 && view.ref_size == 1);

    // Every truncated prefix is rejected.
    for (size_t cut = 0; cut < length; ++cut) {
        airdrop_bplist_view_t cut_view;
        CHECK(!airdrop_bplist_parse(sample, cut, &cut_view));
    }
    CHECK(!airdrop_bplist_parse(NULL, length, &view));
    CHECK(!airdrop_bplist_parse(sample, length, NULL));
    airdrop_bplist_view_t invalid_view;
    uint8_t mutated[256];

    memcpy(mutated, sample, length);
    mutated[0] = 'x';
    CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));

    static const size_t trailer_fields[] = {6, 7, 8, 16, 24};
    for (size_t i = 0; i < sizeof(trailer_fields) / sizeof(trailer_fields[0]); ++i) {
        memcpy(mutated, sample, length);
        if (trailer_fields[i] == 6) {
            mutated[length - 32 + 6] = 0;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
            mutated[length - 32 + 6] = 9;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
        } else if (trailer_fields[i] == 7) {
            mutated[length - 32 + 7] = 0;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
            mutated[length - 32 + 7] = 9;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
        } else if (trailer_fields[i] == 8) {
            memset(mutated + length - 32 + 8, 0, 8);
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
            memset(mutated + length - 32 + 8, 0, 8);
            mutated[length - 32 + 15] = 1;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view)); // >4096
        } else if (trailer_fields[i] == 16) {
            memset(mutated + length - 32 + 16, 0, 8);
            mutated[length - 32 + 23] = (uint8_t)view.object_count;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
        } else {
            memset(mutated + length - 32 + 24, 0, 8);
            mutated[length - 32 + 31] = 7;
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
            memset(mutated + length - 32 + 24, 0, 8);
            mutated[length - 32 + 31] = (uint8_t)(view.offset_table + 1);
            CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));
        }
    }

    // Root offset outside the object area is rejected during parse.
    const size_t root_offset = sample[view.offset_table + root * view.offset_size];
    memcpy(mutated, sample, length);
    mutated[view.offset_table + root * view.offset_size] = (uint8_t)view.offset_table;
    CHECK(!airdrop_bplist_parse(mutated, length, &invalid_view));

    // Root type mismatch and out-of-range/non-string dict refs are rejected by
    // getters (parse itself only checks structure).
    CHECK(airdrop_bplist_parse(sample, length, &invalid_view));
    airdrop_bplist_ref_t parsed_root = AIRDROP_BPLIST_INVALID_REF;
    CHECK(airdrop_bplist_root_ref(&invalid_view, &parsed_root));
    airdrop_bplist_ref_t key_ref = AIRDROP_BPLIST_INVALID_REF;
    airdrop_bplist_ref_t value_ref = AIRDROP_BPLIST_INVALID_REF;
    CHECK(airdrop_bplist_get_dict_item(&invalid_view, parsed_root, 0, &key_ref, &value_ref));
    CHECK(!airdrop_bplist_get_dict_item(&invalid_view, parsed_root, 1, &key_ref, &value_ref));
    uint64_t number = 0;
    CHECK(!airdrop_bplist_get_uint(&invalid_view, parsed_root, &number));

    memcpy(mutated, sample, length);
    mutated[root_offset + 1] = (uint8_t)view.object_count; // key ref out of range
    CHECK(airdrop_bplist_parse(mutated, length, &invalid_view));
    CHECK(airdrop_bplist_root_ref(&invalid_view, &parsed_root));
    CHECK(!airdrop_bplist_get_dict_item(&invalid_view, parsed_root, 0, &key_ref, &value_ref));

    memcpy(mutated, sample, length);
    mutated[root_offset + 1 + 1] = (uint8_t)view.object_count; // value ref out of range
    CHECK(airdrop_bplist_parse(mutated, length, &invalid_view));
    CHECK(airdrop_bplist_root_ref(&invalid_view, &parsed_root));
    CHECK(!airdrop_bplist_get_dict_item(&invalid_view, parsed_root, 0, &key_ref, &value_ref));

    memcpy(mutated, sample, length);
    mutated[root_offset + 1] = (uint8_t)value; // key points to an integer object
    CHECK(airdrop_bplist_parse(mutated, length, &invalid_view));
    CHECK(airdrop_bplist_root_ref(&invalid_view, &parsed_root));
    CHECK(airdrop_bplist_get_dict_item(&invalid_view, parsed_root, 0, &key_ref, &value_ref));
    char key_text[8] = "";
    size_t key_length = 0;
    CHECK(!airdrop_bplist_get_string(&invalid_view, key_ref, key_text, sizeof(key_text),
                                     &key_length));

    uint32_t dict_count = 0;
    CHECK(!airdrop_bplist_root_ref(NULL, &parsed_root));
    CHECK(!airdrop_bplist_root_ref(&invalid_view, NULL));
    CHECK(!airdrop_bplist_get_dict(NULL, parsed_root, &dict_count));
    CHECK(!airdrop_bplist_get_array(&invalid_view, parsed_root, NULL));
}

static void test_python_crosscheck_sample(void)
{
    static const uint8_t blob[] = {0x00, 0x01, 0x02, 0xfe, 0xff};
    static const char title[] = "\xE6\xB5\x8B\xE8\xAF\x95\xF0\x9F\x93\x84";
    static uint8_t output[1024];
    airdrop_bplist_writer_t writer;
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    const airdrop_bplist_ref_t key_title = airdrop_bplist_writer_add_string(&writer, "title");
    const airdrop_bplist_ref_t val_title = airdrop_bplist_writer_add_string(&writer, title);
    const airdrop_bplist_ref_t key_count = airdrop_bplist_writer_add_string(&writer, "count");
    const airdrop_bplist_ref_t val_count =
        airdrop_bplist_writer_add_uint(&writer, UINT64_C(4294967296));
    const airdrop_bplist_ref_t key_enabled = airdrop_bplist_writer_add_string(&writer, "enabled");
    const airdrop_bplist_ref_t val_enabled = airdrop_bplist_writer_add_bool(&writer, true);
    const airdrop_bplist_ref_t key_blob = airdrop_bplist_writer_add_string(&writer, "blob");
    const airdrop_bplist_ref_t val_blob =
        airdrop_bplist_writer_add_data(&writer, blob, sizeof(blob));
    const airdrop_bplist_ref_t key_items = airdrop_bplist_writer_add_string(&writer, "items");
    const airdrop_bplist_ref_t item1 = airdrop_bplist_writer_add_uint(&writer, 1);
    const airdrop_bplist_ref_t item2 = airdrop_bplist_writer_add_string(&writer, "two");
    const airdrop_bplist_ref_t item3 = airdrop_bplist_writer_add_bool(&writer, false);
    const airdrop_bplist_ref_t items[3] = {item1, item2, item3};
    const airdrop_bplist_ref_t val_items =
        airdrop_bplist_writer_add_array(&writer, items, 3);
    const airdrop_bplist_ref_t key_nested = airdrop_bplist_writer_add_string(&writer, "nested");
    const airdrop_bplist_ref_t nested_key = airdrop_bplist_writer_add_string(&writer, "k");
    const airdrop_bplist_ref_t nested_val = airdrop_bplist_writer_add_string(&writer, "v");
    const airdrop_bplist_ref_t val_nested =
        airdrop_bplist_writer_add_dict(&writer, &nested_key, &nested_val, 1);
    const airdrop_bplist_ref_t keys[6] = {
        key_title, key_count, key_enabled, key_blob, key_items, key_nested};
    const airdrop_bplist_ref_t values[6] = {
        val_title, val_count, val_enabled, val_blob, val_items, val_nested};
    const airdrop_bplist_ref_t root =
        airdrop_bplist_writer_add_dict(&writer, keys, values, 6);
    const size_t length = airdrop_bplist_writer_finish(&writer, root);
    CHECK(length > 100 && length < sizeof(output));
    FILE *dump = fopen("bplist_generic_sample.bin", "wb");
    CHECK(dump != NULL);
    if (dump != NULL) {
        CHECK(fwrite(output, 1, length, dump) == length);
        fclose(dump);
    }
    // Invalid UTF-8 string rejected.
    airdrop_bplist_writer_init(&writer, output, sizeof(output));
    CHECK(airdrop_bplist_writer_add_string(&writer, "\xed\xa0\x80") ==
          AIRDROP_BPLIST_INVALID_REF);
}

int main(void)
{
    test_roundtrip_all_types();
    test_string_boundaries();
    test_collection_and_writer_limits();
    test_parse_malformed();
    test_python_crosscheck_sample();
    if (failures != 0) {
        printf("airdrop_bplist: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_bplist: all checks passed\n");
    return 0;
}
