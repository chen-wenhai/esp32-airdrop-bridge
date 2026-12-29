#include "airdrop_forward_queue.h"

#include <string.h>

static bool entry_is_in_progress(const airdrop_forward_file_t *file)
{
    return file->state == AIRDROP_FORWARD_FILE_AWAITING ||
           file->state == AIRDROP_FORWARD_FILE_RECEIVING;
}

void airdrop_forward_file_table_init(airdrop_forward_file_table_t *table)
{
    if (table == NULL) {
        return;
    }
    memset(table, 0, sizeof(*table));
    table->next_id = 1;
}

void airdrop_forward_file_table_reset_upload(airdrop_forward_file_table_t *table)
{
    if (table == NULL) {
        return;
    }
    const uint32_t next_id = table->next_id == 0 ? 1U : table->next_id;
    memset(table->files, 0, sizeof(table->files));
    table->count = 0;
    table->next_id = next_id;
}

airdrop_forward_file_t *airdrop_forward_file_table_add(
    airdrop_forward_file_table_t *table, const char *name, uint32_t size)
{
    if (table == NULL || name == NULL || name[0] == '\0' ||
        table->count >= AIRDROP_FORWARD_MAX_FILES) {
        return NULL;
    }
    size_t name_length = 0;
    while (name_length < AIRDROP_FORWARD_FILE_NAME_BYTES &&
           name[name_length] != '\0') {
        ++name_length;
    }
    if (name_length == 0 || name_length >= AIRDROP_FORWARD_FILE_NAME_BYTES) {
        return NULL;
    }
    airdrop_forward_file_t *file = &table->files[table->count];
    memset(file, 0, sizeof(*file));
    uint32_t id = table->next_id == 0 ? 1U : table->next_id;
    file->id = id;
    ++table->count;
    table->next_id = id == UINT32_MAX ? 1U : id + 1U;
    file->index = (uint16_t)table->count;
    memcpy(file->name, name, name_length + 1U);
    file->size = size;
    file->state = AIRDROP_FORWARD_FILE_AWAITING;
    return file;
}

airdrop_forward_file_t *airdrop_forward_file_table_find_by_id(
    airdrop_forward_file_table_t *table, uint32_t id)
{
    if (table == NULL || id == 0) {
        return NULL;
    }
    for (size_t i = 0; i < table->count; ++i) {
        if (table->files[i].id == id) {
            return &table->files[i];
        }
    }
    return NULL;
}

airdrop_forward_file_t *airdrop_forward_file_table_find_by_index(
    airdrop_forward_file_table_t *table, size_t index)
{
    if (table == NULL || index >= table->count) {
        return NULL;
    }
    return &table->files[index];
}

airdrop_forward_file_t *airdrop_forward_file_table_find_awaiting(
    airdrop_forward_file_table_t *table)
{
    if (table == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < table->count; ++i) {
        if (table->files[i].state == AIRDROP_FORWARD_FILE_AWAITING) {
            return &table->files[i];
        }
    }
    return NULL;
}

airdrop_forward_file_t *airdrop_forward_file_table_find_receiving(
    airdrop_forward_file_table_t *table)
{
    if (table == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < table->count; ++i) {
        if (table->files[i].state == AIRDROP_FORWARD_FILE_RECEIVING) {
            return &table->files[i];
        }
    }
    return NULL;
}

bool airdrop_forward_file_table_begin_receiving(airdrop_forward_file_table_t *table,
                                                uint32_t id)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_AWAITING) {
        return false;
    }
    file->state = AIRDROP_FORWARD_FILE_RECEIVING;
    return true;
}

bool airdrop_forward_file_table_add_received(airdrop_forward_file_table_t *table,
                                             uint32_t id, size_t bytes)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_RECEIVING ||
        bytes > (size_t)((uint64_t)file->size - file->received)) {
        return false;
    }
    file->received += bytes;
    return true;
}

bool airdrop_forward_file_table_add_delivered(airdrop_forward_file_table_t *table,
                                              uint32_t id, size_t bytes)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_RECEIVING ||
        bytes > (size_t)(file->received - file->delivered)) {
        return false;
    }
    file->delivered += bytes;
    return true;
}

bool airdrop_forward_file_table_complete(airdrop_forward_file_table_t *table, uint32_t id)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_RECEIVING ||
        file->received != (uint64_t)file->size || file->delivered != (uint64_t)file->size) {
        return false;
    }
    file->state = AIRDROP_FORWARD_FILE_COMPLETE;
    return true;
}

bool airdrop_forward_file_table_decline(airdrop_forward_file_table_t *table,
                                        uint32_t id)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || file->state != AIRDROP_FORWARD_FILE_AWAITING) {
        return false;
    }
    file->state = AIRDROP_FORWARD_FILE_DECLINED;
    return true;
}

bool airdrop_forward_file_table_abort(airdrop_forward_file_table_t *table, uint32_t id)
{
    airdrop_forward_file_t *file = airdrop_forward_file_table_find_by_id(table, id);
    if (file == NULL || !entry_is_in_progress(file)) {
        return false;
    }
    file->state = AIRDROP_FORWARD_FILE_ABORTED;
    return true;
}

size_t airdrop_forward_file_table_abort_incomplete(
    airdrop_forward_file_table_t *table)
{
    if (table == NULL) {
        return 0;
    }
    size_t aborted = 0;
    for (size_t i = 0; i < table->count; ++i) {
        if (entry_is_in_progress(&table->files[i])) {
            table->files[i].state = AIRDROP_FORWARD_FILE_ABORTED;
            ++aborted;
        }
    }
    return aborted;
}

const char *airdrop_forward_file_state_name(airdrop_forward_file_state_t state)
{
    switch (state) {
    case AIRDROP_FORWARD_FILE_AWAITING:
        return "awaiting";
    case AIRDROP_FORWARD_FILE_RECEIVING:
        return "receiving";
    case AIRDROP_FORWARD_FILE_COMPLETE:
        return "complete";
    case AIRDROP_FORWARD_FILE_DECLINED:
        return "declined";
    case AIRDROP_FORWARD_FILE_ABORTED:
        return "aborted";
    default:
        return "unknown";
    }
}
