#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "am_object.h"
#include "am_allocator.h"
#include "am_map.h"
#include "am_list.h"
#include "am_wstring.h"
#include "am_heap.h"

// 全局把柄计数器，保证同一进程内不同 AST 堆的把柄不冲突。
// 后续若需要严格的进程隔离，可将此计数器移入 am_heap_t 并通过模块 ID 哈希生成前缀。
static am_handle_t g_heap_handle_counter = 1;

// ===============================================================================
// 内部辅助函数：在 map 中查找 key 所在槽位（与 src/map.c 一致）
// ===============================================================================

/* 安全销毁 deep_dump 临时堆表：先把所有 value 置空，
 * 避免 am_map_destroy 把偏移量或原堆指针误当对象释放。 */
static void am_heap_temp_table_destroy(am_allocator_t *alloc, am_map_t *table) {
    if (!table) return;
    for (size_t i = 0; i < table->capacity; i++) {
        table->slots[i].value = AM_VALUE_NULL;
    }
    am_map_destroy(alloc, table);
}

static int32_t am_heap_find_slot(const am_map_t *m, am_value_t key, size_t *out_insert_idx) {
    size_t idx = am_value_hash(key) & m->mask;
    size_t insert_idx = UINT32_MAX;

    while (1) {
        am_value_t k = m->slots[idx].key;
        if (k == AM_MAP_KEY_EMPTY) {
            if (insert_idx == UINT32_MAX) insert_idx = idx;
            *out_insert_idx = insert_idx;
            return -1;
        }
        if (k == AM_MAP_KEY_TOMBSTONE) {
            if (insert_idx == UINT32_MAX) insert_idx = idx;
        } else if (am_value_equal(k, key)) {
            *out_insert_idx = idx;
            return 0;
        }
        idx = (idx + 1) & m->mask;
    }
}


// ===============================================================================
// 构造函数
// ===============================================================================

am_heap_t *am_heap_create(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, size_t capacity) {
    (void)obj_alloc;
    if (capacity < 16) capacity = 16;

    am_heap_t *heap = (am_heap_t *)am_malloc(container_alloc, sizeof(am_heap_t));
    if (!heap) return NULL;

    heap->capacity = capacity;
    heap->table = am_map_create(container_alloc, capacity);
    // metadata 目前没有任何写入路径（set/get_metadata 为 TODO）。延迟到真正
    // 需要时再创建，避免每个 heap 都白分配一张与 table 同容量的 map。
    heap->metadata = NULL;
    heap->handle_counter = g_heap_handle_counter;

    if (!heap->table) {
        am_free(container_alloc, heap);
        return NULL;
    }

    return heap;
}


// ===============================================================================
// 析构
// ===============================================================================

int32_t am_heap_destroy(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap) {
    if (!heap) return 0;

    if (heap->table) {
        // 释放所有指针对象，并清空槽位 value，避免 am_map_delete 重复释放
        size_t count = am_map_length(container_alloc, heap->table);
        am_value_t *keys = am_map_keys(container_alloc, heap->table);
        for (size_t i = 0; i < count; i++) {
            am_value_t v = am_map_get(container_alloc, heap->table, keys[i]);
            if (am_value_is_ptr(v)) {
                am_free(obj_alloc, am_value_to_ptr(v));
                // 将槽位 value 置空，避免 map_delete 再用 container_alloc 释放对象
                size_t idx;
                if (am_heap_find_slot(heap->table, keys[i], &idx) >= 0) {
                    heap->table->slots[idx].value = AM_VALUE_NULL;
                }
            }
            am_map_delete(container_alloc, heap->table, keys[i]);
        }
        am_free(container_alloc, keys);
        am_map_destroy(container_alloc, heap->table);
    }

    if (heap->metadata) {
        am_map_destroy(container_alloc, heap->metadata);
    }

    am_free(container_alloc, heap);
    return 0;
}


// ===============================================================================
// 拷贝
// ===============================================================================

am_heap_t *am_heap_copy(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap) {
    (void)obj_alloc;
    if (!heap) return NULL;

    am_heap_t *copy = (am_heap_t *)am_malloc(container_alloc, sizeof(am_heap_t));
    if (!copy) return NULL;

    copy->handle_counter = heap->handle_counter;
    copy->table = heap->table ? am_map_copy(container_alloc, heap->table) : NULL;
    copy->metadata = heap->metadata ? am_map_copy(container_alloc, heap->metadata) : NULL;
    copy->capacity = copy->table ? copy->table->capacity : heap->capacity;

    if ((heap->table && !copy->table) || (heap->metadata && !copy->metadata)) {
        // copy 与源堆共享指针对象，失败时只释放 map 容器本身，不得释放对象
        if (copy->table) {
            for (size_t i = 0; i < copy->table->capacity; i++) {
                copy->table->slots[i].value = AM_VALUE_NULL;
            }
            am_map_destroy(container_alloc, copy->table);
        }
        if (copy->metadata) {
            for (size_t i = 0; i < copy->metadata->capacity; i++) {
                copy->metadata->slots[i].value = AM_VALUE_NULL;
            }
            am_map_destroy(container_alloc, copy->metadata);
        }
        am_free(container_alloc, copy);
        return NULL;
    }

    return copy;
}


// ===============================================================================
// 遍历
// ===============================================================================

typedef struct {
    am_heap_iter_callback_t cb;
    void *user_data;
} am_heap_iter_wrapper_t;

static void am_heap_iter_map_cb(am_value_t key, am_value_t value, void *user_data) {
    am_heap_iter_wrapper_t *ctx = (am_heap_iter_wrapper_t *)user_data;
    am_handle_t handle = am_value_to_handle(key);
    ctx->cb(handle, value, ctx->user_data);
}


void am_heap_iter(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_heap_iter_callback_t cb, void *user_data) {
    (void)obj_alloc;
    if (!heap || !heap->table || !cb) return;
    am_heap_iter_wrapper_t ctx = { cb, user_data };
    am_map_iter(container_alloc, heap->table, am_heap_iter_map_cb, &ctx);
}


// ===============================================================================
// 对象二进制转储
// ===============================================================================

// 辅助：对heap的entry按handle升序排序（用于deep_dump时保证顺序稳定）。
typedef struct {
    am_value_t key;
    am_value_t value;
    am_map_entry_t *slot;
} am_heap_entry_t;

static int am_heap_entry_compare(const void *a, const void *b) {
    const am_heap_entry_t *ea = (const am_heap_entry_t *)a;
    const am_heap_entry_t *eb = (const am_heap_entry_t *)b;
    am_handle_t ha = am_value_to_handle(ea->key);
    am_handle_t hb = am_value_to_handle(eb->key);
    if (ha < hb) return -1;
    if (ha > hb) return 1;
    return 0;
}

// 功能说明：将am_heap_t对象序列化成二进制序列，并转储到buffer[offset]
// 实现说明：offset是写入buffer的起点offset。成功则返回向buffer新增字节数，失败则返回SIZE_MAX。
// 注意：若buffer设为NULL，或者offset设为SIZE_MAX，则仅计算转储后的二进制序列的字节数，不实际写入buffer。
//       压缩底层map对象，将table和metadata的capacity压缩到跟length一致，删除多余分配的空闲部分。
// 磁盘格式（平台无关固定宽度，小端；详见 include/object.h）：
//   [uvarint] handle_counter
//   [uvarint] table_dump_size
//   [table_dump_size bytes] table 的 map 转储
//   [uvarint] metadata_dump_size（0 表示无 metadata）
//   [metadata_dump_size bytes] metadata 的 map 转储
//   说明：table/metadata 指针不再以原生指针宽度落盘，改为自描述的顺序布局；
//         capacity 可由 table 重建，不落盘。
size_t am_heap_dump(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, uint8_t *buffer, size_t offset) {
    (void)obj_alloc;
    if (!heap) return SIZE_MAX;

    size_t table_dump_size = heap->table ? am_map_dump(container_alloc, heap->table, NULL, 0) : 0;
    size_t metadata_dump_size = heap->metadata ? am_map_dump(container_alloc, heap->metadata, NULL, 0) : 0;

    if ((heap->table && table_dump_size == SIZE_MAX) ||
        (heap->metadata && metadata_dump_size == SIZE_MAX)) {
        return SIZE_MAX;
    }

    size_t pos = offset;
    pos += am_disk_write_uvarint(buffer, pos, (uint64_t)heap->handle_counter);
    pos += am_disk_write_uvarint(buffer, pos, (uint64_t)table_dump_size);

    if (heap->table) {
        size_t written = am_map_dump(container_alloc, heap->table, buffer, pos);
        if (written != table_dump_size) return SIZE_MAX;
        pos += written;
    }

    pos += am_disk_write_uvarint(buffer, pos, (uint64_t)metadata_dump_size);
    if (heap->metadata) {
        size_t written = am_map_dump(container_alloc, heap->metadata, buffer, pos);
        if (written != metadata_dump_size) return SIZE_MAX;
        pos += written;
    }

    return pos - offset;
}


// 功能说明：am_heap_dump的逆操作。从二进制字节序列buffer[offset]开始，读取转储的heap对象，构造heap并返回其指针。
// 实现说明：成功则返回加载后am_heap_t对象的指针，失败则返回NULL。
am_heap_t *am_heap_load(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, uint8_t *buffer, size_t offset) {
    (void)obj_alloc;
    if (!container_alloc || !buffer) return NULL;

    size_t pos = offset;
    uint64_t handle_counter = 0, table_size = 0, metadata_size = 0;
    size_t n;
    if (!(n = am_disk_read_uvarint(buffer, pos, &handle_counter))) return NULL;
    pos += n;
    if (handle_counter > (uint64_t)AM_HANDLE_NULL) return NULL;
    if (!(n = am_disk_read_uvarint(buffer, pos, &table_size))) return NULL;
    pos += n;

    am_heap_t *heap = (am_heap_t *)am_malloc(container_alloc, sizeof(am_heap_t));
    if (!heap) return NULL;

    heap->handle_counter = (am_handle_t)handle_counter;

    heap->table = am_map_load(container_alloc, buffer, pos);
    if (!heap->table) {
        am_free(container_alloc, heap);
        return NULL;
    }
    heap->capacity = heap->table->capacity;
    pos += (size_t)table_size;

    if (!(n = am_disk_read_uvarint(buffer, pos, &metadata_size))) {
        am_map_destroy(container_alloc, heap->table);
        am_free(container_alloc, heap);
        return NULL;
    }
    pos += n;

    if (metadata_size != 0) {
        heap->metadata = am_map_load(container_alloc, buffer, pos);
        if (!heap->metadata) {
            am_map_destroy(container_alloc, heap->table);
            am_free(container_alloc, heap);
            return NULL;
        }
    } else {
        heap->metadata = NULL;
    }

    return heap;
}


// 功能说明：深度转储整个heap及其指向的对象
// 实现说明：offset是写入buffer的起点offset。成功则返回向buffer新增字节数，失败则返回SIZE_MAX。
// 注意：若buffer设为NULL，或者offset设为SIZE_MAX，则仅计算转储后的二进制序列的字节数，不实际写入buffer。
//       仅处理value为ptr且指向AM_OBJECT_TYPE_LIST或AM_OBJECT_TYPE_WSTRING类型对象的情况。
//       词法作用域对象（AM_OBJECT_TYPE_SCOPE）仅用于编译期，不参与持久化转储。
size_t am_heap_deep_dump(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, uint8_t *buffer, size_t offset) {
    if (!container_alloc || !heap || !heap->table) return SIZE_MAX;

    // 收集需要转储的有效条目，跳过编译期作用域对象。
    // 分两遍：先计数，再一次性分配并填充。旧实现每收集一条就 realloc 一次，
    // 叠加 VM 分配器“扫描空闲链表选最高地址块”的策略会退化为 O(n²)。
    size_t capacity = heap->table->capacity;
    size_t count = 0;
    for (size_t i = 0; i < capacity; i++) {
        am_value_t k = heap->table->slots[i].key;
        if (k == AM_MAP_KEY_EMPTY || k == AM_MAP_KEY_TOMBSTONE) continue;

        am_value_t v = heap->table->slots[i].value;
        if (!am_value_is_ptr(v)) continue;

        am_object_t *obj = am_value_to_ptr(v);
        if (obj->type == AM_OBJECT_TYPE_SCOPE) continue;

        count++;
    }

    am_heap_entry_t *entries = NULL;
    if (count > 0) {
        entries = (am_heap_entry_t *)am_malloc(container_alloc,
                                               count * sizeof(am_heap_entry_t));
        if (!entries) return SIZE_MAX;

        size_t write = 0;
        for (size_t i = 0; i < capacity; i++) {
            am_value_t k = heap->table->slots[i].key;
            if (k == AM_MAP_KEY_EMPTY || k == AM_MAP_KEY_TOMBSTONE) continue;

            am_value_t v = heap->table->slots[i].value;
            if (!am_value_is_ptr(v)) continue;

            am_object_t *obj = am_value_to_ptr(v);
            if (obj->type == AM_OBJECT_TYPE_SCOPE) continue;

            entries[write].key = k;
            entries[write].value = v;
            entries[write].slot = &heap->table->slots[i];
            write++;
        }
        count = write;
    }

    if (count > 1) {
        qsort(entries, count, sizeof(am_heap_entry_t), am_heap_entry_compare);
    }

    // 构造临时heap，仅包含需要转储的条目，避免修改原始heap
    am_heap_t temp_heap;
    temp_heap.capacity = heap->capacity;
    temp_heap.handle_counter = heap->handle_counter;
    temp_heap.table = am_map_create(container_alloc, count > 0 ? count : 1);
    if (!temp_heap.table) {
        am_free(container_alloc, entries);
        return SIZE_MAX;
    }
    temp_heap.metadata = NULL;

    for (size_t i = 0; i < count; i++) {
        am_map_t *m = am_map_set(container_alloc, temp_heap.table, entries[i].key, entries[i].value);
        if (!m) {
            am_heap_temp_table_destroy(container_alloc, temp_heap.table);
            am_free(container_alloc, entries);
            return SIZE_MAX;
        }
        temp_heap.table = m;
    }
    temp_heap.capacity = temp_heap.table->capacity;

    // 深度转储磁盘格式（平台无关固定宽度，小端）：
    //   [u32] total_size（区域总字节数，含本头部）
    //   [u32] heap_size（heap map 转储字节数）
    //   [heap_size bytes] heap 转储（table 中的 value 为对象相对区域起点的偏移量，以 PTR TPV 编码）
    //   [对象转储...] 按 handle 升序排列；每个对象起点与区域起点的距离保持偶数（必要时填充1字节），
    //                 以维持 PTR TPV 最低位为 0 的不变量。

    // 先计算每个对象的转储字节数（与偏移量无关）
    size_t *obj_sizes = (size_t *)am_malloc(container_alloc, (count > 0 ? count : 1) * sizeof(size_t));
    if (!obj_sizes) {
        am_heap_temp_table_destroy(container_alloc, temp_heap.table);
        am_free(container_alloc, entries);
        return SIZE_MAX;
    }
    for (size_t i = 0; i < count; i++) {
        am_object_t *obj = am_value_to_ptr(entries[i].value);
        switch (obj->type) {
            case AM_OBJECT_TYPE_LIST:
                obj_sizes[i] = am_list_dump(obj_alloc, (am_list_t *)obj, NULL, 0);
                break;
            case AM_OBJECT_TYPE_WSTRING:
                obj_sizes[i] = am_wstring_dump(obj_alloc, (am_wstring_t *)obj, NULL, 0);
                break;
            default:
                obj_sizes[i] = SIZE_MAX;
                break;
        }
        if (obj_sizes[i] == SIZE_MAX) {
            am_free(container_alloc, obj_sizes);
            am_heap_temp_table_destroy(container_alloc, temp_heap.table);
            am_free(container_alloc, entries);
            return SIZE_MAX;
        }
    }

    // 计算heap对象本身的dump大小
    // 注意（变长编码特有的不动点问题）：对象偏移量的取值依赖于 heap dump 的字节数，
    // 而 heap dump 的字节数又取决于 table 中偏移量变长编码的长度。
    // 此处先以原始指针（其编码长度是偏移量编码的上界）估算，再迭代至不动点；
    // 由于偏移量随 heap_map_size 减小而单调不增，迭代必然收敛。
    size_t heap_map_size = am_heap_dump(container_alloc, obj_alloc, &temp_heap, NULL, 0);
    if (heap_map_size == SIZE_MAX) {
        am_free(container_alloc, obj_sizes);
        am_heap_temp_table_destroy(container_alloc, temp_heap.table);
        am_free(container_alloc, entries);
        return SIZE_MAX;
    }

    size_t final_total = 0;
    for (;;) {
        size_t obj_offset = offset + 8 + heap_map_size;
        for (size_t i = 0; i < count; i++) {
            // 对象偏移量保持偶数（PTR TPV 标签位要求）
            if ((obj_offset - offset) & 1) obj_offset++;

            // 对象偏移量以deep_dump区域起点为基准，便于整体自描述与重定位
            am_value_t offset_value = am_make_value_of_ptr((am_object_t *)(uintptr_t)(obj_offset - offset));
            size_t idx;
            if (am_heap_find_slot(temp_heap.table, entries[i].key, &idx) >= 0) {
                temp_heap.table->slots[idx].value = offset_value;
            }
            obj_offset += obj_sizes[i];
        }

        size_t new_size = am_heap_dump(container_alloc, obj_alloc, &temp_heap, NULL, 0);
        if (new_size == SIZE_MAX) {
            am_free(container_alloc, obj_sizes);
            am_heap_temp_table_destroy(container_alloc, temp_heap.table);
            am_free(container_alloc, entries);
            return SIZE_MAX;
        }
        if (new_size == heap_map_size) {
            final_total = obj_offset - offset;
            break;
        }
        heap_map_size = new_size;
    }

    if (buffer != NULL && offset != SIZE_MAX) {
        // 将临时heap对象dump到buffer[offset+8]
        size_t written = am_heap_dump(container_alloc, obj_alloc, &temp_heap, buffer, offset + 8);
        if (written != heap_map_size) {
            am_free(container_alloc, obj_sizes);
            am_heap_temp_table_destroy(container_alloc, temp_heap.table);
            am_free(container_alloc, entries);
            return SIZE_MAX;
        }

        // 依次写入各对象
        size_t obj_offset = offset + 8 + heap_map_size;
        for (size_t i = 0; i < count; i++) {
            am_object_t *obj = am_value_to_ptr(entries[i].value);

            if ((obj_offset - offset) & 1) {
                buffer[obj_offset] = 0;
                obj_offset++;
            }

            size_t obj_size;
            if (obj->type == AM_OBJECT_TYPE_LIST) {
                obj_size = am_list_dump(obj_alloc, (am_list_t *)obj, buffer, obj_offset);
            } else {
                obj_size = am_wstring_dump(obj_alloc, (am_wstring_t *)obj, buffer, obj_offset);
            }
            if (obj_size != obj_sizes[i]) {
                am_free(container_alloc, obj_sizes);
                am_heap_temp_table_destroy(container_alloc, temp_heap.table);
                am_free(container_alloc, entries);
                return SIZE_MAX;
            }
            obj_offset += obj_size;
        }

        // 写入总字节长度和heap dump长度
        am_disk_write_u32(buffer, offset, (uint32_t)(obj_offset - offset));
        am_disk_write_u32(buffer, offset + 4, (uint32_t)heap_map_size);
    }

    am_free(container_alloc, obj_sizes);
    am_heap_temp_table_destroy(container_alloc, temp_heap.table);
    am_free(container_alloc, entries);

    return final_total;
}


// 功能说明：am_heap_deep_dump的逆操作。从二进制字节序列buffer[offset]开始，读取转储的heap及其指向的对象，构造heap并返回其指针。
// 实现说明：成功则返回加载后am_heap_t对象的指针，失败则返回NULL。
// 注意：仅处理value为ptr且指向AM_OBJECT_TYPE_LIST或AM_OBJECT_TYPE_WSTRING类型对象的情况。
am_heap_t *am_heap_deep_load(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, uint8_t *buffer, size_t offset) {
    if (!container_alloc || !obj_alloc || !buffer) return NULL;

    uint32_t total_size = am_disk_read_u32(buffer, offset);
    uint32_t heap_size = am_disk_read_u32(buffer, offset + 4);
    (void)total_size;
    (void)heap_size;

    am_heap_t *heap = am_heap_load(container_alloc, obj_alloc, buffer, offset + 8);
    if (!heap) return NULL;

    size_t count = am_map_length(container_alloc, heap->table);
    am_object_t **loaded = NULL;
    if (count > 0) {
        loaded = (am_object_t **)am_calloc(container_alloc, count * sizeof(am_object_t *));
        if (!loaded) {
            am_heap_destroy(container_alloc, obj_alloc, heap);
            return NULL;
        }
    }

    size_t idx = 0;
    for (size_t i = 0; i < heap->table->capacity; i++) {
        am_value_t k = heap->table->slots[i].key;
        if (k == AM_MAP_KEY_EMPTY || k == AM_MAP_KEY_TOMBSTONE) continue;

        am_value_t v = heap->table->slots[i].value;
        if (!am_value_is_ptr(v)) continue;

        size_t obj_rel_offset = (size_t)am_value_to_ptr(v);
        // 按字节读取对象类型（对象在转储区中仅保证偶数对齐，不能直接强制转换）
        int32_t obj_type = (int32_t)am_disk_read_u32(buffer, offset + obj_rel_offset + 12);
        am_object_t *obj = NULL;

        if (obj_type == AM_OBJECT_TYPE_LIST) {
            obj = (am_object_t *)am_list_load(obj_alloc, buffer, offset + obj_rel_offset);
        } else if (obj_type == AM_OBJECT_TYPE_WSTRING) {
            obj = (am_object_t *)am_wstring_load(obj_alloc, buffer, offset + obj_rel_offset);
        } else {
            // 不支持的类型：清理已加载对象
            for (size_t j = 0; j < idx; j++) {
                am_free(obj_alloc, loaded[j]);
            }
            am_free(container_alloc, loaded);
            // 将table中的偏移量值清空，避免am_heap_destroy误释放
            for (size_t j = 0; j < heap->table->capacity; j++) {
                heap->table->slots[j].value = AM_VALUE_NULL;
            }
            am_heap_destroy(container_alloc, obj_alloc, heap);
            return NULL;
        }

        if (!obj) {
            for (size_t j = 0; j < idx; j++) {
                am_free(obj_alloc, loaded[j]);
            }
            am_free(container_alloc, loaded);
            for (size_t j = 0; j < heap->table->capacity; j++) {
                heap->table->slots[j].value = AM_VALUE_NULL;
            }
            am_heap_destroy(container_alloc, obj_alloc, heap);
            return NULL;
        }

        heap->table->slots[i].value = am_make_value_of_ptr(obj);
        loaded[idx++] = obj;
    }

    am_free(container_alloc, loaded);
    return heap;
}


// ===============================================================================
// 把柄操作
// ===============================================================================

int32_t am_heap_has_handle(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle) {
    (void)obj_alloc;
    if (!heap || !heap->table) return -1;
    return am_map_contains(container_alloc, heap->table, am_make_value_of_handle(handle));
}


am_handle_t am_heap_alloc_with_value(am_allocator_t *container_alloc, am_allocator_t *obj_alloc,
                                      am_heap_t *heap, am_value_t value) {
    (void)obj_alloc;
    if (!heap || !heap->table) return AM_HANDLE_NULL;

    am_handle_t handle = heap->handle_counter++;
    g_heap_handle_counter = heap->handle_counter;
    am_value_t handle_val = am_make_value_of_handle(handle);

    am_map_t *new_table = am_map_set(container_alloc, heap->table, handle_val, value);
    if (!new_table) return AM_HANDLE_NULL;
    heap->table = new_table;
    heap->capacity = new_table->capacity;

    return handle;
}


am_handle_t am_heap_alloc_handle(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap) {
    return am_heap_alloc_with_value(container_alloc, obj_alloc, heap, AM_VALUE_NULL);
}


int32_t am_heap_free_handle(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle) {
    if (!heap || !heap->table) return -1;

    am_value_t handle_val = am_make_value_of_handle(handle);

    size_t idx;
    if (am_heap_find_slot(heap->table, handle_val, &idx) < 0) return -1;

    am_value_t old_val = heap->table->slots[idx].value;
    am_value_t old_ptr = AM_VALUE_NULL;
    if (am_value_is_ptr(old_val)) {
        old_ptr = old_val;
        // 清空槽位 value，避免 am_map_delete 用 container_alloc 释放对象
        heap->table->slots[idx].value = AM_VALUE_NULL;
    }

    int32_t ret = am_map_delete(container_alloc, heap->table, handle_val);
    if (ret < 0 && am_value_is_ptr(old_ptr)) {
        // 删除失败（极少发生），恢复旧值，不释放对象
        size_t idx2;
        if (am_heap_find_slot(heap->table, handle_val, &idx2) >= 0) {
            heap->table->slots[idx2].value = old_ptr;
        }
        return -1;
    }

    if (am_value_is_ptr(old_ptr)) {
        am_free(obj_alloc, am_value_to_ptr(old_ptr));
    }
    return ret;
}


int32_t am_heap_set_metadata(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle, am_uint_t property) {
    (void)container_alloc;
    (void)obj_alloc;
    (void)heap;
    (void)handle;
    (void)property;
    return 0;
}


am_uint_t am_heap_get_metadata(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle) {
    (void)container_alloc;
    (void)obj_alloc;
    (void)heap;
    (void)handle;
    return 0;
}


// ===============================================================================
// 值操作
// ===============================================================================

am_value_t am_heap_get(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle) {
    (void)obj_alloc;
    if (!heap || !heap->table) return AM_VALUE_UNDEFINED;
    return am_map_get(container_alloc, heap->table, am_make_value_of_handle(handle));
}


static int32_t am_heap_set_impl(am_allocator_t *container_alloc, am_allocator_t *obj_alloc,
                                 am_heap_t *heap, am_handle_t handle, am_value_t value,
                                 int free_old) {
    (void)container_alloc;
    if (!heap || !heap->table) return -1;

    // 把柄必须遵循先申请后使用的原则：先定位槽位，不存在则拒绝。
    // 把柄已存在时只需原地替换 value，不需要 contains + find + set_stable 三次查找。
    am_value_t handle_val = am_make_value_of_handle(handle);
    size_t idx;
    if (am_heap_find_slot(heap->table, handle_val, &idx) < 0) {
        return -1;
    }

    am_value_t old = heap->table->slots[idx].value;
    heap->table->slots[idx].value = value;

    // 旧值若为对象指针，由 obj_alloc 释放（容器 alloc 与对象 alloc 语义不同）。
    if (free_old && am_value_is_ptr(old) && old != value) {
        am_free(obj_alloc, am_value_to_ptr(old));
    }
    return 0;
}

int32_t am_heap_set(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle, am_value_t value) {
    return am_heap_set_impl(container_alloc, obj_alloc, heap, handle, value, 1);
}

int32_t am_heap_set_no_free(am_allocator_t *container_alloc, am_allocator_t *obj_alloc, am_heap_t *heap, am_handle_t handle, am_value_t value) {
    return am_heap_set_impl(container_alloc, obj_alloc, heap, handle, value, 0);
}
