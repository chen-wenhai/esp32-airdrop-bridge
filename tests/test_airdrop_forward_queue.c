#include "airdrop_forward_queue.h"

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

static void test_metadata_ids_and_limits(void)
{
    airdrop_forward_file_table_t table;
    airdrop_forward_file_table_init(&table);
    CHECK(table.count == 0 && table.next_id == 1);

    airdrop_forward_file_t *first = airdrop_forward_file_table_add(&table, "alpha.txt", 5);
    CHECK(first != NULL && first->id == 1 && first->index == 1);
    CHECK(strcmp(first->name, "alpha.txt") == 0 && first->size == 5);
    CHECK(first->state == AIRDROP_FORWARD_FILE_AWAITING);
    CHECK(first->received == 0 && first->delivered == 0);

    // Duplicate names are valid and distinguished by id/index.
    airdrop_forward_file_t *duplicate = airdrop_forward_file_table_add(&table, "alpha.txt", 7);
    CHECK(duplicate != NULL && duplicate->id == 2 && duplicate->index == 2);
    airdrop_forward_file_t *empty = airdrop_forward_file_table_add(&table, "empty.bin", 0);
    CHECK(empty != NULL && empty->id == 3 && empty->size == 0);
    airdrop_forward_file_t *largest =
        airdrop_forward_file_table_add(&table, "largest.bin", UINT32_MAX);
    CHECK(largest != NULL && largest->id == 4 && largest->size == UINT32_MAX);

    // Invalid metadata and a full table are rejected.
    CHECK(airdrop_forward_file_table_add(NULL, "x", 1) == NULL);
    CHECK(airdrop_forward_file_table_add(&table, NULL, 1) == NULL);
    CHECK(airdrop_forward_file_table_add(&table, "", 1) == NULL);
    char too_long[AIRDROP_FORWARD_FILE_NAME_BYTES + 1];
    memset(too_long, 'n', AIRDROP_FORWARD_FILE_NAME_BYTES);
    too_long[AIRDROP_FORWARD_FILE_NAME_BYTES] = '\0';
    CHECK(airdrop_forward_file_table_add(&table, too_long, 1) == NULL);
    while (table.count < AIRDROP_FORWARD_MAX_FILES) {
        char name[32];
        snprintf(name, sizeof(name), "f%u.bin", (unsigned)table.count);
        CHECK(airdrop_forward_file_table_add(&table, name, (uint32_t)table.count) != NULL);
    }
    CHECK(table.count == AIRDROP_FORWARD_MAX_FILES);
    CHECK(airdrop_forward_file_table_add(&table, "overflow.bin", 1) == NULL);

    // Finder helpers reject mismatches.
    CHECK(airdrop_forward_file_table_find_by_id(&table, 0) == NULL);
    CHECK(airdrop_forward_file_table_find_by_id(&table, 9999) == NULL);
    CHECK(airdrop_forward_file_table_find_by_id(&table, 2) == duplicate);
    CHECK(airdrop_forward_file_table_find_by_index(&table, table.count) == NULL);
    CHECK(airdrop_forward_file_table_find_by_index(&table, 2) == empty);

    // A new upload clears entries but retains the monotonically increasing id.
    const uint32_t next_id_before = table.next_id;
    airdrop_forward_file_table_reset_upload(&table);
    CHECK(table.count == 0 && table.next_id == next_id_before);
    airdrop_forward_file_t *fresh = airdrop_forward_file_table_add(&table, "next.bin", 1);
    CHECK(fresh != NULL && fresh->id == next_id_before && fresh->index == 1);
    CHECK(airdrop_forward_file_table_find_by_id(&table, 2) == NULL);
}

static void test_states_and_byte_bounds(void)
{
    airdrop_forward_file_table_t table;
    airdrop_forward_file_table_init(&table);
    airdrop_forward_file_t *file = airdrop_forward_file_table_add(&table, "photo.jpg", 10);
    CHECK(file != NULL);
    const uint32_t id = file->id;

    CHECK(airdrop_forward_file_table_find_awaiting(&table) == file);
    CHECK(airdrop_forward_file_table_find_receiving(&table) == NULL);
    // No byte accounting or completion before the consumer attaches.
    CHECK(!airdrop_forward_file_table_add_received(&table, id, 1));
    CHECK(!airdrop_forward_file_table_add_delivered(&table, id, 1));
    CHECK(!airdrop_forward_file_table_complete(&table, id));

    CHECK(airdrop_forward_file_table_begin_receiving(&table, id));
    CHECK(file->state == AIRDROP_FORWARD_FILE_RECEIVING);
    CHECK(airdrop_forward_file_table_find_awaiting(&table) == NULL);
    CHECK(airdrop_forward_file_table_find_receiving(&table) == file);
    CHECK(!airdrop_forward_file_table_begin_receiving(&table, id));

    CHECK(airdrop_forward_file_table_add_received(&table, id, 4));
    CHECK(file->received == 4 && file->delivered == 0);
    CHECK(airdrop_forward_file_table_add_delivered(&table, id, 3));
    CHECK(file->delivered == 3);
    // Delivered may not run ahead of received, and received may not exceed size.
    CHECK(!airdrop_forward_file_table_add_delivered(&table, id, 2));
    CHECK(!airdrop_forward_file_table_add_received(&table, id, 7));
    CHECK(file->received == 4 && file->delivered == 3);
    CHECK(airdrop_forward_file_table_add_received(&table, id, 6));
    CHECK(airdrop_forward_file_table_add_delivered(&table, id, 7));
    CHECK(file->received == 10 && file->delivered == 10);
    CHECK(airdrop_forward_file_table_complete(&table, id));
    CHECK(file->state == AIRDROP_FORWARD_FILE_COMPLETE);
    CHECK(!airdrop_forward_file_table_add_received(&table, id, 0));
    CHECK(!airdrop_forward_file_table_add_delivered(&table, id, 0));
    CHECK(!airdrop_forward_file_table_complete(&table, id));
    CHECK(!airdrop_forward_file_table_decline(&table, id));
    CHECK(!airdrop_forward_file_table_abort(&table, id));
    CHECK(airdrop_forward_file_state_name(file->state)[0] == 'c');

    // Zero-byte file still requires consumer attach and complete with 0/0.
    airdrop_forward_file_t *empty = airdrop_forward_file_table_add(&table, "empty.bin", 0);
    CHECK(empty != NULL);
    const uint32_t empty_id = empty->id;
    CHECK(!airdrop_forward_file_table_complete(&table, empty_id));
    CHECK(!airdrop_forward_file_table_add_received(&table, empty_id, 1));
    CHECK(airdrop_forward_file_table_begin_receiving(&table, empty_id));
    CHECK(airdrop_forward_file_table_complete(&table, empty_id));
    CHECK(empty->state == AIRDROP_FORWARD_FILE_COMPLETE);
}

static void test_decline_abort_and_archive_abort(void)
{
    airdrop_forward_file_table_t table;
    airdrop_forward_file_table_init(&table);
    airdrop_forward_file_t *first = airdrop_forward_file_table_add(&table, "one.bin", 3);
    CHECK(first != NULL);
    const uint32_t first_id = first->id;
    CHECK(airdrop_forward_file_table_begin_receiving(&table, first_id));
    CHECK(airdrop_forward_file_table_add_received(&table, first_id, 3));
    CHECK(airdrop_forward_file_table_add_delivered(&table, first_id, 3));
    CHECK(airdrop_forward_file_table_complete(&table, first_id));

    airdrop_forward_file_t *second = airdrop_forward_file_table_add(&table, "two.bin", 4);
    CHECK(second != NULL);
    const uint32_t second_id = second->id;
    CHECK(airdrop_forward_file_table_decline(&table, second_id));
    CHECK(second->state == AIRDROP_FORWARD_FILE_DECLINED);
    CHECK(!airdrop_forward_file_table_decline(&table, second_id));
    CHECK(!airdrop_forward_file_table_begin_receiving(&table, second_id));
    CHECK(!airdrop_forward_file_table_abort(&table, second_id));

    airdrop_forward_file_t *third = airdrop_forward_file_table_add(&table, "three.bin", 4);
    CHECK(third != NULL);
    const uint32_t third_id = third->id;
    CHECK(airdrop_forward_file_table_begin_receiving(&table, third_id));
    CHECK(airdrop_forward_file_table_add_received(&table, third_id, 2));

    // Abort incomplete preserves completed and declined terminal entries.
    CHECK(airdrop_forward_file_table_abort_incomplete(&table) == 1);
    CHECK(first->state == AIRDROP_FORWARD_FILE_COMPLETE);
    CHECK(second->state == AIRDROP_FORWARD_FILE_DECLINED);
    CHECK(third->state == AIRDROP_FORWARD_FILE_ABORTED);
    CHECK(airdrop_forward_file_table_abort_incomplete(&table) == 0);
    CHECK(!airdrop_forward_file_table_complete(&table, third_id));

    airdrop_forward_file_t *fourth = airdrop_forward_file_table_add(&table, "four.bin", 2);
    CHECK(fourth != NULL);
    const uint32_t fourth_id = fourth->id;
    CHECK(airdrop_forward_file_table_abort(&table, fourth_id));
    CHECK(fourth->state == AIRDROP_FORWARD_FILE_ABORTED);
    CHECK(!airdrop_forward_file_table_abort(&table, fourth_id));

    CHECK(airdrop_forward_file_state_name(AIRDROP_FORWARD_FILE_AWAITING) != NULL);
    CHECK(strcmp(airdrop_forward_file_state_name(AIRDROP_FORWARD_FILE_RECEIVING),
                 "receiving") == 0);
    CHECK(strcmp(airdrop_forward_file_state_name(AIRDROP_FORWARD_FILE_DECLINED),
                 "declined") == 0);
    CHECK(strcmp(airdrop_forward_file_state_name(AIRDROP_FORWARD_FILE_ABORTED),
                 "aborted") == 0);
    CHECK(strcmp(airdrop_forward_file_state_name((airdrop_forward_file_state_t)99),
                 "unknown") == 0);
}

static void test_id_wraparound(void)
{
    airdrop_forward_file_table_t table;
    airdrop_forward_file_table_init(&table);
    table.next_id = UINT32_MAX;
    airdrop_forward_file_t *last = airdrop_forward_file_table_add(&table, "last.bin", 1);
    CHECK(last != NULL && last->id == UINT32_MAX);
    CHECK(table.next_id == 1);
    airdrop_forward_file_t *wrapped = airdrop_forward_file_table_add(&table, "wrap.bin", 1);
    CHECK(wrapped != NULL && wrapped->id == 1 && wrapped->index == 2);
}

int main(void)
{
    test_metadata_ids_and_limits();
    test_states_and_byte_bounds();
    test_decline_abort_and_archive_abort();
    test_id_wraparound();
    if (failures != 0) {
        printf("airdrop_forward_queue: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_forward_queue: all checks passed\n");
    return 0;
}
