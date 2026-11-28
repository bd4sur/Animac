#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "am_object.h"
#include "am_allocator.h"
#include "am_vocab.h"


// ===============================================================================
// 字符串内容索引（纯加速结构）
// 说明：words[] 的顺序即 varid/symbol id，必须保持稳定，不能排序；因此另建一个
//       “字符串 → words 下标”的开放寻址索引。索引不参与 dump/load，加载端重建即可。
// ===============================================================================

typedef struct am_vocab_index_t {
    size_t cap;    // 物理槽位数（2 的幂）
    size_t length;
    size_t *slots; // 槽位值为 words 下标 + 1；0 表示空
} am_vocab_index_t;

static uint64_t am_vocab_hash_n(const wchar_t *word, size_t len) {
    uint64_t h = 1469598103934665603ULL; // FNV-1a 64-bit offset basis
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)(uint32_t)word[i];
        h *= 1099511628211ULL;           // FNV-1a 64-bit prime
    }
    return h;
}

// 比较 stored（NUL 结尾）与 word 的前 len 个字符是否完全相等。
static int32_t am_vocab_word_equals(const wchar_t *stored, const wchar_t *word, size_t len) {
    if (!stored) return 0;
    for (size_t i = 0; i < len; i++) {
        if (stored[i] != word[i]) return 0;
    }
    return stored[len] == L'\0';
}

static am_vocab_index_t *am_vocab_index_create(am_allocator_t *alloc, size_t expected) {
    if (expected > SIZE_MAX / 2) return NULL;

    am_vocab_index_t *idx = (am_vocab_index_t *)am_malloc(alloc, sizeof(am_vocab_index_t));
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

static void am_vocab_index_destroy(am_allocator_t *alloc, am_vocab_index_t *idx) {
    if (!idx) return;
    if (idx->slots) am_free(alloc, idx->slots);
    am_free(alloc, idx);
}

static int32_t am_vocab_index_rehash(am_allocator_t *alloc, am_vocab_index_t *idx,
                                     wchar_t **words) {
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
        size_t wi = entry - 1;
        size_t pos = (size_t)am_vocab_hash_n(words[wi], wcslen(words[wi])) & mask;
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

static size_t am_vocab_index_find(am_vocab_index_t *idx, wchar_t **words,
                                  const wchar_t *word, size_t len) {
    if (!idx) return SIZE_MAX;
    size_t mask = idx->cap - 1;
    size_t pos = (size_t)am_vocab_hash_n(word, len) & mask;
    while (idx->slots[pos] != 0) {
        size_t wi = idx->slots[pos] - 1;
        if (am_vocab_word_equals(words[wi], word, len)) return wi;
        pos = (pos + 1) & mask;
    }
    return SIZE_MAX;
}

// 返回 0 表示新插入，1 表示已存在，-1 表示内存分配失败（索引保持原状）。
static int32_t am_vocab_index_put(am_allocator_t *alloc, am_vocab_index_t *idx,
                                  wchar_t **words, size_t word_index,
                                  const wchar_t *word, size_t len) {
    if (!idx || word_index == SIZE_MAX) return -1;

    if ((idx->length + 1) * 4 > idx->cap * 3) {
        if (am_vocab_index_rehash(alloc, idx, words) != 0) return -1;
    }

    size_t mask = idx->cap - 1;
    size_t pos = (size_t)am_vocab_hash_n(word, len) & mask;
    while (idx->slots[pos] != 0) {
        size_t wi = idx->slots[pos] - 1;
        if (am_vocab_word_equals(words[wi], word, len)) return 1;
        pos = (pos + 1) & mask;
    }
    idx->slots[pos] = word_index + 1;
    idx->length++;
    return 0;
}


// ===============================================================================
// 内部辅助函数
// ===============================================================================

static am_vocab_t *am_vocab_resize(am_allocator_t *alloc, am_vocab_t *vocab, size_t new_capacity) {
    if (new_capacity < vocab->length) new_capacity = vocab->length;

    size_t total_size = sizeof(am_vocab_t) + new_capacity * sizeof(wchar_t *);
    am_vocab_t *new_vocab = (am_vocab_t *)am_malloc(alloc, total_size);
    if (!new_vocab) return NULL;

    new_vocab->base = vocab->base;
    new_vocab->capacity = new_capacity;
    new_vocab->length = vocab->length;
    new_vocab->index = vocab->index; // 索引独立分配，随 vocab 迁移

    if (vocab->length > 0) {
        memcpy(new_vocab->words, vocab->words, vocab->length * sizeof(wchar_t *));
    }

    am_free(alloc, vocab);
    return new_vocab;
}


static am_vocab_t *am_vocab_grow_if_needed(am_allocator_t *alloc, am_vocab_t *vocab) {
    if (vocab->length < vocab->capacity) return vocab;

    size_t new_capacity = vocab->capacity * 2;
    if (new_capacity < 8) new_capacity = 8;
    return am_vocab_resize(alloc, vocab, new_capacity);
}


// ===============================================================================
// 构造函数
// ===============================================================================

am_vocab_t *am_vocab_create(am_allocator_t *alloc, size_t capacity) {
    if (capacity < 4) capacity = 4;

    size_t total_size = sizeof(am_vocab_t) + capacity * sizeof(wchar_t *);
    am_vocab_t *vocab = (am_vocab_t *)am_calloc(alloc, total_size);
    if (!vocab) return NULL;

    vocab->base.type = AM_OBJECT_TYPE_VOCAB;
    vocab->capacity = capacity;
    vocab->length = 0;
    vocab->index = am_vocab_index_create(alloc, capacity);
    if (!vocab->index) {
        am_free(alloc, vocab);
        return NULL;
    }

    return vocab;
}


// ===============================================================================
// 析构
// ===============================================================================

int32_t am_vocab_destroy(am_allocator_t *alloc, am_vocab_t *vocab) {
    if (!vocab) return 0;
    for (size_t i = 0; i < vocab->length; i++) {
        if (vocab->words[i]) am_free(alloc, vocab->words[i]);
    }
    am_vocab_index_destroy(alloc, vocab->index);
    am_free(alloc, vocab);
    return 0;
}


// ===============================================================================
// 拷贝
// ===============================================================================

am_vocab_t *am_vocab_copy(am_allocator_t *alloc, am_vocab_t *vocab) {
    if (!vocab) return NULL;

    am_vocab_t *copy = am_vocab_create(alloc, vocab->capacity);
    if (!copy) return NULL;

    copy->base = vocab->base;
    copy->length = vocab->length;

    for (size_t i = 0; i < vocab->length; i++) {
        size_t len = wcslen(vocab->words[i]);
        copy->words[i] = (wchar_t *)am_malloc(alloc, (len + 1) * sizeof(wchar_t));
        if (!copy->words[i]) {
            am_vocab_destroy(alloc, copy);
            return NULL;
        }
        wcscpy(copy->words[i], vocab->words[i]);
        if (am_vocab_index_put(alloc, copy->index, copy->words, i, copy->words[i], len) != 0) {
            am_vocab_destroy(alloc, copy);
            return NULL;
        }
    }

    return copy;
}


// ===============================================================================
// 对象二进制转储
// ===============================================================================

// 功能说明：将词典对象序列化成二进制序列，并转储到buffer[offset]
// 实现说明：offset是写入buffer的起点offset。成功则返回向buffer新增字节数，失败则返回SIZE_MAX。
// 注意：若buffer设为NULL，或者offset设为SIZE_MAX，则仅计算转储后的二进制序列的字节数，不实际写入buffer。
//       将words所指向的wchar_t*宽字符串依次展平拼接，各字符串之间以L'\0'为间隔符，最后一个字符串以L'\0'结束。
//       压缩对象，将capacity压缩到跟length一致，删除多余分配的空闲部分。
// 磁盘格式（平台无关固定宽度，小端；详见 include/object.h）：
//   [16B] 对象基类头（type=AM_OBJECT_TYPE_VOCAB）
//   [uvarint] length（词条数；capacity 压缩为与 length 一致，不落盘）
//   [length * (uvarint 码点数, 码点0..n-1 各一个 uvarint)] 词条内容
//   说明：词条以 Unicode 码点序列存储，不使用平台相关的 wchar_t 宽度，
//         也不存储运行时指针（原实现会将 words[i] 绝对地址落盘，跨地址空间失效）。
size_t am_vocab_dump(am_allocator_t *alloc, am_vocab_t *vocab, uint8_t *buffer, size_t offset) {
    (void)alloc;
    if (!vocab) return SIZE_MAX;

    size_t pos = offset;
    if (buffer != NULL && offset != SIZE_MAX) {
        am_disk_write_base(buffer, pos, &vocab->base);
    }
    pos += AM_DISK_BASE_SIZE;
    pos += am_disk_write_uvarint(buffer, pos, (uint64_t)vocab->length);

    for (size_t i = 0; i < vocab->length; i++) {
        size_t len = wcslen(vocab->words[i]);
        pos += am_disk_write_uvarint(buffer, pos, (uint64_t)len);
        for (size_t j = 0; j < len; j++) {
            pos += am_disk_write_uvarint(buffer, pos, (uint64_t)(uint32_t)vocab->words[i][j]);
        }
    }

    return pos - offset;
}


// 功能说明：转储（dump）操作的逆操作。从二进制字节序列buffer[offset]开始，读取转储的词典对象，构造词典对象并返回其指针。
// 实现说明：offset是读取buffer的起点offset。成功则返回加载后am_vocab_t对象的指针，失败则返回NULL。
am_vocab_t *am_vocab_load(am_allocator_t *alloc, uint8_t *buffer, size_t offset) {
    if (!alloc || !buffer) return NULL;

    size_t pos = offset;
    am_object_t base;
    am_disk_read_base(buffer, pos, &base);
    pos += AM_DISK_BASE_SIZE;
    if (base.type != AM_OBJECT_TYPE_VOCAB) return NULL;

    uint64_t length = 0;
    size_t n;
    if (!(n = am_disk_read_uvarint(buffer, pos, &length))) return NULL;
    pos += n;
    if (length > (uint64_t)((SIZE_MAX - sizeof(am_vocab_t)) / sizeof(wchar_t *))) return NULL;

    // 本宿主 wchar_t 可表示的码点上界（16 位 wchar_t 平台不支持代理项）
    const uint64_t cp_max = (sizeof(wchar_t) >= 4) ? (uint64_t)0x10FFFF : (uint64_t)0xFFFF;

    am_vocab_t *vocab = am_vocab_create(alloc, (size_t)length);
    if (!vocab) return NULL;
    vocab->base = base;

    for (size_t i = 0; i < (size_t)length; i++) {
        uint64_t len = 0;
        if (!(n = am_disk_read_uvarint(buffer, pos, &len))) goto fail;
        pos += n;
        if (len > (uint64_t)(SIZE_MAX / sizeof(wchar_t)) - 1) goto fail;

        wchar_t *word = (wchar_t *)am_malloc(alloc, ((size_t)len + 1) * sizeof(wchar_t));
        if (!word) goto fail;

        int ok = 1;
        for (size_t j = 0; j < (size_t)len; j++) {
            uint64_t cp = 0;
            if (!(n = am_disk_read_uvarint(buffer, pos, &cp)) || cp > cp_max) {
                ok = 0;
                break;
            }
            pos += n;
            word[j] = (wchar_t)cp;
        }
        if (!ok) {
            am_free(alloc, word);
            goto fail;
        }
        word[(size_t)len] = L'\0';
        vocab->words[i] = word;
        vocab->length++;
        if (am_vocab_index_put(alloc, vocab->index, vocab->words, i, word, (size_t)len) != 0) {
            goto fail;
        }
    }

    return vocab;

fail:
    am_vocab_destroy(alloc, vocab);
    return NULL;
}


// ===============================================================================
// 基本操作
// ===============================================================================

// 线性查找（索引降级/不存在时使用）。
static size_t am_vocab_linear_find(am_vocab_t *vocab, const wchar_t *word, size_t len) {
    for (size_t i = 0; i < vocab->length; i++) {
        if (vocab->words[i] && am_vocab_word_equals(vocab->words[i], word, len)) return i;
    }
    return SIZE_MAX;
}


size_t am_vocab_find_n(am_allocator_t *alloc, am_vocab_t *vocab, const wchar_t *word, size_t len) {
    (void)alloc;
    if (!vocab || !word) return SIZE_MAX;
    if (vocab->index) return am_vocab_index_find(vocab->index, vocab->words, word, len);
    return am_vocab_linear_find(vocab, word, len);
}


size_t am_vocab_find(am_allocator_t *alloc, am_vocab_t *vocab, wchar_t *word) {
    if (!word) return SIZE_MAX;
    return am_vocab_find_n(alloc, vocab, word, wcslen(word));
}


am_vocab_t *am_vocab_insert_n(am_allocator_t *alloc, am_vocab_t *vocab,
                              const wchar_t *word, size_t len, size_t *out_index) {
    if (!vocab || !word) return NULL;
    if (out_index) *out_index = SIZE_MAX;
    if (len == SIZE_MAX) return NULL;

    size_t existing = vocab->index
        ? am_vocab_index_find(vocab->index, vocab->words, word, len)
        : am_vocab_linear_find(vocab, word, len);
    if (existing != SIZE_MAX) {
        if (out_index) *out_index = existing;
        return vocab;
    }

    /* 先复制待插入的字符串：如果这里分配失败，不会破坏原 vocab。
     * 注意：必须在扩容前完成，因为 am_vocab_grow_if_needed 会释放旧 vocab。 */
    wchar_t *word_copy = (wchar_t *)am_malloc(alloc, (len + 1) * sizeof(wchar_t));
    if (!word_copy) return NULL;
    memcpy(word_copy, word, len * sizeof(wchar_t));
    word_copy[len] = L'\0';

    am_vocab_t *new_vocab = am_vocab_grow_if_needed(alloc, vocab);
    if (!new_vocab) {
        am_free(alloc, word_copy);
        return NULL;
    }

    size_t new_index = new_vocab->length;
    new_vocab->words[new_index] = word_copy;

    if (new_vocab->index) {
        int32_t put_rc = am_vocab_index_put(alloc, new_vocab->index, new_vocab->words,
                                             new_index, word_copy, len);
        if (put_rc == 1) {
            // 理论上不会发生（前面已查过）；保险起见回滚本次 words 槽位。
            new_vocab->words[new_index] = NULL;
            size_t dup = am_vocab_index_find(new_vocab->index, new_vocab->words, word, len);
            am_free(alloc, word_copy);
            if (out_index) *out_index = dup;
            return new_vocab;
        }
        if (put_rc < 0) {
            // 索引扩容失败：丢弃索引，后续退回线性查找；词条本身仍然插入成功。
            am_vocab_index_destroy(alloc, new_vocab->index);
            new_vocab->index = NULL;
        }
    }

    new_vocab->length++;
    if (out_index) *out_index = new_index;
    return new_vocab;
}


// 用现有 words[] 重建索引；失败时销毁索引，退回线性查找。
static void am_vocab_rebuild_index(am_allocator_t *alloc, am_vocab_t *vocab) {
    if (!vocab || !vocab->index) return;

    memset(vocab->index->slots, 0, vocab->index->cap * sizeof(size_t));
    vocab->index->length = 0;

    for (size_t i = 0; i < vocab->length; i++) {
        if (!vocab->words[i]) continue;
        if (am_vocab_index_put(alloc, vocab->index, vocab->words, i,
                               vocab->words[i], wcslen(vocab->words[i])) != 0) {
            am_vocab_index_destroy(alloc, vocab->index);
            vocab->index = NULL;
            return;
        }
    }
}


am_vocab_t *am_vocab_truncate(am_allocator_t *alloc, am_vocab_t *vocab, size_t new_length) {
    if (!vocab) return NULL;
    if (new_length >= vocab->length) return vocab;

    for (size_t i = new_length; i < vocab->length; i++) {
        if (vocab->words[i]) {
            am_free(alloc, vocab->words[i]);
            vocab->words[i] = NULL;
        }
    }
    vocab->length = new_length;

    // 容量远大于实际长度时压缩，避免 System.eval 反复增长后容量不回收。
    if (new_length <= (SIZE_MAX - 8) / 2 &&
        vocab->capacity > new_length * 2 + 8) {
        am_vocab_t *new_vocab = am_vocab_create(alloc, new_length > 0 ? new_length : 4);
        if (new_vocab) {
            for (size_t i = 0; i < new_length; i++) {
                new_vocab->words[i] = vocab->words[i];
                vocab->words[i] = NULL;
            }
            new_vocab->length = new_length;
            vocab->length = 0; // 旧对象不再拥有词条，避免 destroy 重复释放
            am_vocab_destroy(alloc, vocab);
            vocab = new_vocab;
        }
    }

    am_vocab_rebuild_index(alloc, vocab);
    return vocab;
}


am_vocab_t *am_vocab_insert(am_allocator_t *alloc, am_vocab_t *vocab, wchar_t *word, size_t *out_index) {
    if (!word) return NULL;
    return am_vocab_insert_n(alloc, vocab, word, wcslen(word), out_index);
}


wchar_t *am_vocab_get(am_allocator_t *alloc, am_vocab_t *vocab, size_t *index) {
    (void)alloc;
    if (!vocab || !index || *index >= vocab->length) return NULL;
    return vocab->words[*index];
}
