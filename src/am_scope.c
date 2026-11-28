#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "am_object.h"
#include "am_allocator.h"
#include "am_scope.h"


// ===============================================================================
// 变量绑定索引（大表优化）
// 说明：小规模 scope 保持原来的线性查找；长度达到阈值后才建立开放寻址索引，
//       避免为大量小作用域引入额外的内存分配开销。
// ===============================================================================

#define AM_SCOPE_INDEX_THRESHOLD (16)

typedef struct am_scope_index_t {
    size_t cap;    // 物理槽位数（2 的幂）
    size_t length;
    size_t *slots; // 槽位值为 bindings 下标 + 1；0 表示空
} am_scope_index_t;

static size_t am_scope_index_hash(am_varid_t v) {
    uint64_t x = (uint64_t)v + 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return (size_t)(x ^ (x >> 31));
}

static am_scope_index_t *am_scope_index_create(am_allocator_t *alloc, size_t expected) {
    if (expected > (SIZE_MAX / 2)) return NULL;

    am_scope_index_t *idx = (am_scope_index_t *)am_malloc(alloc, sizeof(am_scope_index_t));
    if (!idx) return NULL;

    size_t cap = 16;
    while (cap < expected * 2) cap <<= 1;

    idx->slots = (size_t *)am_malloc(alloc, cap * sizeof(size_t));
    if (!idx->slots) {
        am_free(alloc, idx);
        return NULL;
    }
    memset(idx->slots, 0, cap * sizeof(size_t));
    idx->cap = cap;
    idx->length = 0;
    return idx;
}

static void am_scope_index_destroy(am_allocator_t *alloc, am_scope_index_t *idx) {
    if (!idx) return;
    if (idx->slots) am_free(alloc, idx->slots);
    am_free(alloc, idx);
}

static int32_t am_scope_index_rehash(am_allocator_t *alloc, am_scope_index_t *idx,
                                     am_scope_t *scope) {
    if (idx->cap > SIZE_MAX / 2) return -1;
    size_t new_cap = idx->cap * 2;
    size_t *new_slots = (size_t *)am_malloc(alloc, new_cap * sizeof(size_t));
    if (!new_slots) return -1;
    memset(new_slots, 0, new_cap * sizeof(size_t));

    size_t mask = new_cap - 1;
    size_t count = 0;
    for (size_t i = 0; i < idx->cap; i++) {
        size_t entry = idx->slots[i];
        if (entry == 0) continue;
        am_varid_t v = scope->bindings[entry - 1].varid;
        size_t pos = am_scope_index_hash(v) & mask;
        while (new_slots[pos] != 0) pos = (pos + 1) & mask;
        new_slots[pos] = entry;
        count++;
    }

    am_free(alloc, idx->slots);
    idx->slots = new_slots;
    idx->cap = new_cap;
    idx->length = count;
    return 0;
}

// 插入一个 binding 下标。返回 0 表示新插入，1 表示已存在，-1 表示内存分配失败（索引保持原状）。
static int32_t am_scope_index_put(am_allocator_t *alloc, am_scope_index_t *idx,
                                  am_scope_t *scope, size_t binding_index) {
    if (!idx || binding_index == SIZE_MAX || binding_index >= scope->length) return -1;

    am_varid_t v = scope->bindings[binding_index].varid;

    if ((idx->length + 1) * 4 > idx->cap * 3) {
        if (am_scope_index_rehash(alloc, idx, scope) != 0) return -1;
    }

    size_t mask = idx->cap - 1;
    size_t pos = am_scope_index_hash(v) & mask;
    while (idx->slots[pos] != 0) {
        size_t bi = idx->slots[pos] - 1;
        if (scope->bindings[bi].varid == v) return 1;
        pos = (pos + 1) & mask;
    }
    idx->slots[pos] = binding_index + 1;
    idx->length++;
    return 0;
}

// 查找变量对应的 binding 下标；未找到返回 SIZE_MAX。
static size_t am_scope_index_find(am_scope_index_t *idx, am_scope_t *scope, am_varid_t v) {
    if (!idx) return SIZE_MAX;

    size_t mask = idx->cap - 1;
    size_t pos = am_scope_index_hash(v) & mask;
    while (idx->slots[pos] != 0) {
        size_t bi = idx->slots[pos] - 1;
        if (scope->bindings[bi].varid == v) return bi;
        pos = (pos + 1) & mask;
    }
    return SIZE_MAX;
}

// 为已有 binding 建立索引。失败时保持 index == NULL（退回线性查找，不影响正确性）。
static int32_t am_scope_build_index(am_allocator_t *alloc, am_scope_t *scope) {
    if (!scope || scope->index) return 0;
    if (scope->length < AM_SCOPE_INDEX_THRESHOLD) return 0;

    am_scope_index_t *idx = am_scope_index_create(alloc, scope->length);
    if (!idx) return -1;

    for (size_t i = 0; i < scope->length; i++) {
        if (am_scope_index_put(alloc, idx, scope, i) < 0) {
            am_scope_index_destroy(alloc, idx);
            return -1;
        }
    }

    scope->index = idx;
    return 0;
}

// 查找变量对应的 binding 下标；未找到返回 SIZE_MAX。
static size_t am_scope_find_binding(am_allocator_t *alloc, am_scope_t *scope, am_varid_t v) {
    (void)alloc;
    if (!scope) return SIZE_MAX;
    if (scope->index) return am_scope_index_find(scope->index, scope, v);
    for (size_t i = 0; i < scope->length; i++) {
        if (scope->bindings[i].varid == v) return i;
    }
    return SIZE_MAX;
}


// ===============================================================================
// 内部辅助函数
// ===============================================================================

static am_scope_t *am_scope_resize(am_allocator_t *alloc, am_scope_t *scope, size_t new_capacity) {
    if (new_capacity < scope->length) new_capacity = scope->length;

    size_t total_size = sizeof(am_scope_t) + new_capacity * sizeof(am_scope_binding_t);
    am_scope_t *new_scope = (am_scope_t *)am_malloc(alloc, total_size);
    if (!new_scope) return NULL;

    new_scope->base = scope->base;
    new_scope->parent_scope_handle = scope->parent_scope_handle;
    new_scope->parent_lambda_handle = scope->parent_lambda_handle;
    new_scope->current_lambda_handle = scope->current_lambda_handle;
    new_scope->capacity = new_capacity;
    new_scope->length = scope->length;
    new_scope->index = scope->index; // 索引对象独立分配，随 scope 迁移

    if (scope->length > 0) {
        memcpy(new_scope->bindings, scope->bindings, scope->length * sizeof(am_scope_binding_t));
    }

    am_free(alloc, scope);
    return new_scope;
}


static am_scope_t *am_scope_grow_if_needed(am_allocator_t *alloc, am_scope_t *scope) {
    if (scope->length < scope->capacity) return scope;

    size_t new_capacity = scope->capacity * 2;
    if (new_capacity < 16) new_capacity = 16;
    return am_scope_resize(alloc, scope, new_capacity);
}


// ===============================================================================
// 构造函数
// ===============================================================================

am_scope_t *am_scope_create(am_allocator_t *alloc, am_handle_t parent_scope_handle, am_handle_t parent_lambda_handle, am_handle_t current_lambda_handle, size_t capacity) {
    if (capacity == 0) capacity = 16;

    size_t total_size = sizeof(am_scope_t) + capacity * sizeof(am_scope_binding_t);
    am_scope_t *scope = (am_scope_t *)am_calloc(alloc, total_size);
    if (!scope) return NULL;

    scope->base.type = AM_OBJECT_TYPE_SCOPE;
    scope->parent_scope_handle = parent_scope_handle;
    scope->parent_lambda_handle = parent_lambda_handle;
    scope->current_lambda_handle = current_lambda_handle;
    scope->capacity = capacity;
    scope->length = 0;
    scope->index = NULL;

    return scope;
}


// ===============================================================================
// 析构
// ===============================================================================

int32_t am_scope_destroy(am_allocator_t *alloc, am_scope_t *scope) {
    if (!scope) return 0;
    am_scope_index_destroy(alloc, scope->index);
    am_free(alloc, scope);
    return 0;
}


// ===============================================================================
// 拷贝
// ===============================================================================

am_scope_t *am_scope_copy(am_allocator_t *alloc, am_scope_t *scope) {
    if (!scope) return NULL;

    am_scope_t *copy = am_scope_create(alloc, scope->parent_scope_handle, scope->parent_lambda_handle, scope->current_lambda_handle, scope->capacity);
    if (!copy) return NULL;

    copy->base = scope->base;
    copy->length = scope->length;
    if (scope->length > 0) {
        memcpy(copy->bindings, scope->bindings, scope->length * sizeof(am_scope_binding_t));
    }
    // 索引是纯加速结构，重建失败时保持 NULL、退回线性查找即可。
    (void)am_scope_build_index(alloc, copy);
    return copy;
}


// ===============================================================================
// 对象二进制转储 TODO
// ===============================================================================

uint8_t *am_scope_dump(am_allocator_t *alloc, am_scope_t *scope, size_t *size) {
    (void)alloc;
    (void)scope;
    if (size) *size = 0;
    return NULL;
}


// ===============================================================================
// 查询与新增
// ===============================================================================

int32_t am_scope_has_var(am_allocator_t *alloc, am_scope_t *scope, am_varid_t variable) {
    return am_scope_find_binding(alloc, scope, variable) == SIZE_MAX ? -1 : 0;
}


am_varid_t am_scope_get_renamed_varid(am_allocator_t *alloc, am_scope_t *scope, am_varid_t variable) {
    if (!scope) return SIZE_MAX;
    size_t idx = am_scope_find_binding(alloc, scope, variable);
    if (idx == SIZE_MAX) return SIZE_MAX;
    return scope->bindings[idx].renamed_varid;
}


int32_t am_scope_set_renamed_varid(am_allocator_t *alloc, am_scope_t *scope,
                                    am_varid_t variable, am_varid_t renamed_varid) {
    if (!scope) return -1;
    size_t idx = am_scope_find_binding(alloc, scope, variable);
    if (idx == SIZE_MAX) return -1;
    scope->bindings[idx].renamed_varid = renamed_varid;
    return 0;
}


am_scope_t *am_scope_add_var(am_allocator_t *alloc, am_scope_t *scope, am_varid_t variable, am_value_t value) {
    if (!scope) return NULL;
    if (am_scope_has_var(alloc, scope, variable) >= 0) return NULL;

    // 长度达到阈值后建立索引；失败则保持线性查找，不影响正确性。
    if (!scope->index && scope->length >= AM_SCOPE_INDEX_THRESHOLD) {
        (void)am_scope_build_index(alloc, scope);
    }

    scope = am_scope_grow_if_needed(alloc, scope);
    if (!scope) return NULL;

    size_t binding_index = scope->length;
    scope->bindings[binding_index].varid = variable;
    scope->bindings[binding_index].value = value;
    scope->bindings[binding_index].renamed_varid = SIZE_MAX;
    scope->length++;

    if (scope->index) {
        if (am_scope_index_put(alloc, scope->index, scope, binding_index) < 0) {
            // 索引扩容失败：销毁索引，后续退回线性查找。
            am_scope_index_destroy(alloc, scope->index);
            scope->index = NULL;
        }
    }

    return scope;
}
