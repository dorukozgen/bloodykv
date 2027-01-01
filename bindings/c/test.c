/* Puts the C interface through all it can do, and through the mistakes that programs in C make.

   Usage: test DIRECTORY, which has to be empty. tests/c.py compiles and runs it. */
#include "bloodykv.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BYTES(text) (const uint8_t *)(text), strlen(text)
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static const bkv_Options USUAL = {0};

/* ---- Checks ---- */

static atomic_ulong checks;

static void complain(int line, const char *what) {
    fprintf(stderr, "test.c:%d: %s\n", line, what);
    exit(1);
}

static void check(int line, const char *what, bool holds) {
    checks++;
    if (!holds) complain(line, what);
}

static void answers(int line, const char *call, int32_t want, int32_t got) {
    checks++;
    if (got == want) return;
    fprintf(stderr, "test.c:%d: %s\n  answered %d", line, call, (int)got);
    /* On its own, because every other call replaces this text, and bkv_message is one. */
    if (got == BKV_TRAPPED) fprintf(stderr, " (%s)", bkv_last_trap_msg());
    fprintf(stderr, " (%s), not %d (%s)\n", bkv_message(got), (int)want, bkv_message(want));
    exit(1);
}

#define CHECK(what) check(__LINE__, #what, what)
#define ANSWERS(want, call) answers(__LINE__, #call, want, call)

/* ---- Helpers ---- */

static int32_t put(bkv_Table table, const char *key, const char *value) {
    return bkv_insert(table, BYTES(key), BYTES(value));
}

/* Whether `key` has this value, or no value if it is NULL. */
static bool has(bkv_Table table, const char *key, const char *value) {
    uint8_t buffer[64];
    uint64_t len = 99;
    int32_t status = bkv_get(table, BYTES(key), buffer, sizeof buffer, &len);
    if (!value) return status == BKV_NOT_FOUND && len == 0;
    return status == BKV_OK && len == strlen(value) && memcmp(buffer, value, len) == 0;
}

/* The same for a table in a new read transaction. */
static bool stored(bkv_Db db, const char *name, const char *key, const char *value) {
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
    int32_t status = bkv_open_table(tx, name, &table);
    bool found = status == BKV_OK ? has(table, key, value) : status == BKV_TABLE_NOT_FOUND && !value;
    ANSWERS(BKV_OK, bkv_rollback(tx));
    return found;
}

/* A new database with the table "t" and the entry a = 1. */
static bkv_Db begin_with(const char *path) {
    bkv_Db db;
    bkv_Tx tx;
    bkv_Table table;
    unlink(path);
    ANSWERS(BKV_OK, bkv_open(path, USUAL, &db));
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_create_table(tx, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", "1"));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    return db;
}

static uint64_t next_random(uint64_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    return *state;
}

/* Lets the system fail, which only works where a program can put its own functions in place of the
   system's for a library that it loads. */
#ifdef __linux__
#include <sys/syscall.h>
#include <sys/wait.h>
#define CAN_FAIL

/* How many flushes go well before all others fail; and whether the disk is full. */
static atomic_int good_flushes = INT_MAX;
static atomic_bool disk_full;

/* Sanitizers bring their own memory. */
#if defined(__GLIBC__) && !defined(SANITIZED)
#define CAN_RUN_OUT
extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void *__libc_memalign(size_t, size_t);

/* How many times this thread still gets memory before it is refused once; never if negative. */
static _Thread_local long good_allocations = -1;
static _Thread_local bool was_refused;

static bool refused_memory(void) {
    if (good_allocations < 0 || good_allocations-- > 0) return false;
    was_refused = true;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t size) { return refused_memory() ? NULL : __libc_malloc(size); }
void *calloc(size_t count, size_t size) { return refused_memory() ? NULL : __libc_calloc(count, size); }
void *realloc(void *old, size_t size) { return refused_memory() ? NULL : __libc_realloc(old, size); }
int posix_memalign(void **result, size_t alignment, size_t size) {
    if (refused_memory()) return ENOMEM;
    *result = __libc_memalign(alignment, size);
    return *result ? 0 : ENOMEM;
}
#endif

int fdatasync(int fd) {
    if (good_flushes-- <= 0) {
        errno = EIO;
        return -1;
    }
    return (int)syscall(SYS_fdatasync, fd);
}

ssize_t pwrite(int fd, const void *bytes, size_t len, off_t at) {
    if (disk_full) {
        errno = ENOSPC;
        return -1;
    }
    return syscall(SYS_pwrite64, fd, bytes, len, at);
}
#endif

/* ---- Tests ---- */

static void test_messages(const char *version) {
    CHECK(strcmp(bkv_version(), version) == 0);
    const char *unknown = bkv_message(BKV_UNSUPPORTED + 1);
    CHECK(strcmp(unknown, bkv_message(INT32_MAX)) == 0);
    for (int32_t a = 0; a <= BKV_UNSUPPORTED; a++) {
        CHECK(strcmp(bkv_message(a), unknown) != 0);
        for (int32_t b = 0; b < a; b++) CHECK(strcmp(bkv_message(a), bkv_message(b)) != 0);
    }
    CHECK(strcmp(bkv_message(-EACCES), bkv_message(INT32_MIN)) == 0 && bkv_message(-1)[0] != 0);
}

static void write_file(const char *path, off_t at, int byte, size_t len) {
    uint8_t *bytes = malloc(len);
    CHECK(bytes != NULL);
    memset(bytes, byte, len);
    int fd = open(path, O_WRONLY | O_CREAT, 0600);
    CHECK(fd >= 0 && lseek(fd, at, SEEK_SET) == at && write(fd, bytes, len) == (ssize_t)len && close(fd) == 0);
    free(bytes);
}

static void test_opening(void) {
    bkv_Db db, other = {7};
    bkv_Options existing = {.must_exist = true};
    ANSWERS(BKV_NO_DATABASE, bkv_open("open.bkv", existing, &db));
    CHECK(db.id == 0);
    ANSWERS(BKV_NO_DATABASE, bkv_open("", USUAL, &db));
    ANSWERS(BKV_INVALID_ARGUMENT, bkv_open("\xff", USUAL, &db));
    ANSWERS(BKV_INVALID_PAGE_SIZE, bkv_open("open.bkv", (bkv_Options){.page_size = 5000}, &db));
    ANSWERS(BKV_OK, bkv_open("open.bkv", USUAL, &db));
    ANSWERS(BKV_LOCKED, bkv_open("open.bkv", USUAL, &other));
    CHECK(db.id != 0 && other.id == 0);
    ANSWERS(BKV_OK, bkv_close(db));
    ANSWERS(BKV_OK, bkv_open("open.bkv", existing, &db));
    ANSWERS(BKV_OK, bkv_close(db));

    ANSWERS(-EISDIR, bkv_open(".", USUAL, &db));
    CHECK(chmod("open.bkv", 0) == 0);
    if (geteuid() != 0) ANSWERS(-EACCES, bkv_open("open.bkv", USUAL, &db));
    write_file("other.bkv", 0, 'x', 20000);
    ANSWERS(BKV_NOT_A_DATABASE, bkv_open("other.bkv", USUAL, &db));
}

static void test_options(void) {
    static uint8_t key[20000];
    struct {
        bkv_Options options;
        size_t longest_key;
    } cases[] = {
        {{0}, 988},
        {{.page_size = 4096, .verify_always = true}, 988},
        {{.page_size = 16384, .max_dirty_bytes = 1}, 4060},
        {{.page_size = 65536}, 16348},
    };
    for (size_t i = 0; i < COUNT(cases); i++) {
        bkv_Db db;
        bkv_Tx tx;
        bkv_Table table;
        unlink("options.bkv");
        ANSWERS(BKV_OK, bkv_open("options.bkv", cases[i].options, &db));
        ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
        ANSWERS(BKV_OK, bkv_create_table(tx, "t", &table));
        ANSWERS(BKV_OK, bkv_insert(table, key, cases[i].longest_key, BYTES("value")));
        ANSWERS(BKV_KEY_TOO_LARGE, bkv_insert(table, key, cases[i].longest_key + 1, BYTES("value")));
        /* A mistake in a call does not harm the transaction. */
        ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
        ANSWERS(BKV_OK, bkv_close(db));
    }
}

static void test_damaged_file(void) {
    bkv_Db db = begin_with("damaged.bkv");
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_close(db));
    struct stat file;
    CHECK(stat("damaged.bkv", &file) == 0 && file.st_size > 8192);
    write_file("damaged.bkv", 8192, 0x55, (size_t)file.st_size - 8192);
    ANSWERS(BKV_OK, bkv_open("damaged.bkv", USUAL, &db));
    ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
    ANSWERS(BKV_CORRUPT, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, bkv_rollback(tx));
    ANSWERS(BKV_OK, bkv_close(db));
}

static void test_tables(void) {
    bkv_Db db = begin_with("tables.bkv");
    bkv_Tx tx;
    bkv_Table table, again, dropped;
    bkv_Range range;
    uint8_t buffer[8];
    uint64_t key_len, value_len;
    char name[257];
    memset(name, 'n', 256);
    name[256] = 0;

    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_TABLE_NOT_FOUND, bkv_open_table(tx, "u", &table));
    CHECK(table.tx.seat == 0 && table.tx.number == 0);
    ANSWERS(BKV_TABLE_EXISTS, bkv_create_table(tx, "t", &table));
    ANSWERS(BKV_INVALID_TABLE_NAME, bkv_create_table(tx, "", &table));
    ANSWERS(BKV_INVALID_TABLE_NAME, bkv_create_table(tx, "\xff", &table));
    ANSWERS(BKV_INVALID_TABLE_NAME, bkv_open_table(tx, "\xff", &table));
    ANSWERS(BKV_INVALID_TABLE_NAME, bkv_drop_table(tx, "\xff"));
    ANSWERS(BKV_INVALID_TABLE_NAME, bkv_create_table(tx, name, &table));
    ANSWERS(BKV_OK, bkv_create_table(tx, name + 1, &table));
    ANSWERS(BKV_TABLE_NOT_FOUND, bkv_drop_table(tx, "u"));

    /* Two handles to one table see the same. */
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &again));
    ANSWERS(BKV_OK, put(table, "b", "2"));
    CHECK(has(again, "b", "2") && has(again, "a", "1"));

    /* After dropping it, nothing that was opened of it works any more, and a new one is another one. */
    dropped = table;
    ANSWERS(BKV_OK, bkv_prefix(dropped, NULL, 0, &range));
    ANSWERS(BKV_OK, bkv_drop_table(tx, "t"));
    ANSWERS(BKV_INVALID_HANDLE, put(dropped, "a", "1"));
    ANSWERS(BKV_INVALID_HANDLE, bkv_remove(dropped, BYTES("a")));
    ANSWERS(BKV_INVALID_HANDLE, bkv_clear(dropped));
    ANSWERS(BKV_INVALID_HANDLE, bkv_get(dropped, BYTES("a"), buffer, sizeof buffer, &value_len));
    ANSWERS(BKV_INVALID_HANDLE, bkv_next(range, buffer, 4, &key_len, buffer + 4, 4, &value_len));
    ANSWERS(BKV_INVALID_HANDLE, bkv_prefix(dropped, NULL, 0, &range));
    ANSWERS(BKV_INVALID_HANDLE, bkv_range(dropped, BKV_UNBOUNDED, NULL, 0, BKV_UNBOUNDED, NULL, 0, &range));
    ANSWERS(BKV_TABLE_NOT_FOUND, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, bkv_create_table(tx, "t", &table));
    CHECK(has(table, "a", NULL));
    ANSWERS(BKV_INVALID_HANDLE, put(dropped, "a", "1"));
    ANSWERS(BKV_OK, bkv_rollback(tx));
    CHECK(stored(db, "t", "a", "1") && stored(db, "t", "b", NULL));
    ANSWERS(BKV_OK, bkv_close(db));
}

static void test_entries(void) {
    bkv_Db db = begin_with("entries.bkv");
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", "another value"));
    CHECK(has(table, "a", "another value"));
    ANSWERS(BKV_OK, bkv_remove(table, BYTES("a")));
    ANSWERS(BKV_NOT_FOUND, bkv_remove(table, BYTES("a")));
    CHECK(has(table, "a", NULL));

    /* Any bytes, or none. */
    const uint8_t zeros[3] = {0};
    uint8_t buffer[16];
    uint64_t len;
    ANSWERS(BKV_OK, bkv_insert(table, NULL, 0, BYTES("no key")));
    for (uint8_t i = 1; i <= 3; i++) ANSWERS(BKV_OK, bkv_insert(table, zeros, i, &i, 1));
    for (uint8_t i = 1; i <= 3; i++) {
        ANSWERS(BKV_OK, bkv_get(table, zeros, i, buffer, sizeof buffer, &len));
        CHECK(len == 1 && buffer[0] == i);
    }
    CHECK(has(table, "", "no key"));
    ANSWERS(BKV_OK, bkv_insert(table, BYTES("empty"), NULL, 0));
    CHECK(has(table, "empty", ""));
    ANSWERS(BKV_OK, bkv_get(table, BYTES("empty"), NULL, 0, &len));
    CHECK(len == 0);

    /* A buffer that is too small is left alone. */
    memset(buffer, 'x', sizeof buffer);
    ANSWERS(BKV_OK, put(table, "b", "12345"));
    ANSWERS(BKV_BUFFER_TOO_SMALL, bkv_get(table, BYTES("b"), NULL, 0, &len));
    CHECK(len == 5);
    ANSWERS(BKV_BUFFER_TOO_SMALL, bkv_get(table, BYTES("b"), buffer, 4, &len));
    CHECK(len == 5 && memcmp(buffer, "xxxxxx", 6) == 0);
    ANSWERS(BKV_OK, bkv_get(table, BYTES("b"), buffer, 5, &len));
    CHECK(len == 5 && memcmp(buffer, "12345x", 6) == 0);

    /* A value with pages of its own. */
    size_t size = 1000000;
    uint8_t *value = malloc(size), *copy = malloc(size);
    CHECK(value && copy);
    for (size_t i = 0; i < size; i++) value[i] = (uint8_t)(i * i >> 8);
    ANSWERS(BKV_OK, bkv_insert(table, BYTES("long"), value, size));
    ANSWERS(BKV_BUFFER_TOO_SMALL, bkv_get(table, BYTES("long"), copy, size - 1, &len));
    ANSWERS(BKV_OK, bkv_get(table, BYTES("long"), copy, size, &len));
    CHECK(len == size && memcmp(value, copy, size) == 0);
    /* More than 4 GiB, which is refused before anyone looks at it. */
    ANSWERS(BKV_VALUE_TOO_LARGE, bkv_insert(table, BYTES("b"), value, (size_t)UINT32_MAX + 1));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    memset(copy, 0, size);
    ANSWERS(BKV_OK, bkv_get(table, BYTES("long"), copy, size, &len));
    CHECK(len == size && memcmp(value, copy, size) == 0);
    ANSWERS(BKV_OK, bkv_rollback(tx));
    free(value);
    free(copy);

    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, bkv_clear(table));
    CHECK(has(table, "b", NULL) && has(table, "", NULL));
    ANSWERS(BKV_OK, bkv_clear(table));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_OK, bkv_close(db));
}

/* ---- Ranges, compared with a sorted list ---- */

/* All keys of up to four bytes out of three, in order. Some end in the highest byte there is, and some
   are the beginning of others. */
static struct {
    uint8_t bytes[4];
    size_t len;
    bool there;
} keys[1 + 3 + 9 + 27 + 81];
static size_t key_count;

static void list_keys(size_t len) {
    static uint8_t bytes[4];
    memcpy(keys[key_count].bytes, bytes, len);
    keys[key_count++].len = len;
    if (len == 4) return;
    for (int i = 0; i < 3; i++) {
        bytes[len] = (const uint8_t[]){0, 'm', 255}[i];
        list_keys(len + 1);
    }
}

/* Walks over a range, from both ends by turns, and expects the keys from `first` up to, but without, `end`
   that are there. */
static void walk(bkv_Range range, size_t first, size_t end, uint64_t *random) {
    while (true) {
        while (first < end && !keys[first].there) first++;
        while (first < end && !keys[end - 1].there) end--;
        bool back = next_random(random) % 3 == 0;
        uint8_t key[4], value[2];
        uint64_t key_len, value_len;
        int32_t status = back ? bkv_next_back(range, key, sizeof key, &key_len, value, sizeof value, &value_len)
                              : bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len);
        if (first == end) {
            ANSWERS(BKV_NOT_FOUND, status);
            CHECK(key_len == 0 && value_len == 0);
            ANSWERS(BKV_NOT_FOUND, bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len));
            return;
        }
        ANSWERS(BKV_OK, status);
        size_t i = back ? --end : first++;
        CHECK(key_len == keys[i].len && memcmp(key, keys[i].bytes, key_len) == 0);
        CHECK(value_len == 1 && value[0] == i);
    }
}

static void test_ranges(void) {
    list_keys(0);
    CHECK(key_count == COUNT(keys));
    uint64_t random = 88172645463325252u;
    bkv_Db db = begin_with("ranges.bkv");
    for (int round = 0; round < 20; round++) {
        bkv_Tx write, read;
        bkv_Table tables[2];
        ANSWERS(BKV_OK, bkv_begin_write(db, true, &write));
        ANSWERS(BKV_OK, bkv_open_table(write, "t", &tables[0]));
        ANSWERS(BKV_OK, bkv_clear(tables[0]));
        for (size_t i = 0; i < key_count; i++) {
            uint8_t value = (uint8_t)i;
            keys[i].there = next_random(&random) % 20 < (uint64_t)round + 1;
            if (keys[i].there) ANSWERS(BKV_OK, bkv_insert(tables[0], keys[i].bytes, keys[i].len, &value, 1));
        }
        ANSWERS(BKV_OK, bkv_commit(write, BKV_DEFERRED));
        ANSWERS(BKV_OK, bkv_begin_read(db, &read));
        ANSWERS(BKV_OK, bkv_open_table(read, "t", &tables[0]));
        ANSWERS(BKV_OK, bkv_begin_write(db, true, &write));
        ANSWERS(BKV_OK, bkv_open_table(write, "t", &tables[1]));
        for (int n = 0; n < 200; n++) {
            bkv_Table table = tables[n % 2];
            bkv_Range range;
            size_t a = next_random(&random) % key_count, b = next_random(&random) % key_count;
            int32_t from = (int32_t)(next_random(&random) % 3), to = (int32_t)(next_random(&random) % 3);
            ANSWERS(BKV_OK, bkv_range(table, from, keys[a].bytes, keys[a].len, to, keys[b].bytes, keys[b].len, &range));
            size_t first = from == BKV_UNBOUNDED ? 0 : from == BKV_INCLUDED ? a : a + 1;
            size_t end = to == BKV_UNBOUNDED ? key_count : to == BKV_INCLUDED ? b + 1 : b;
            walk(range, first < end ? first : end, end, &random);
            if (n % 3 == 0) ANSWERS(BKV_OK, bkv_close_range(range));

            /* In this order, the keys with a prefix follow the prefix. */
            ANSWERS(BKV_OK, bkv_prefix(table, keys[a].bytes, keys[a].len, &range));
            end = a;
            while (end < key_count && keys[end].len >= keys[a].len && !memcmp(keys[end].bytes, keys[a].bytes, keys[a].len)) end++;
            walk(range, a, end, &random);
        }
        ANSWERS(BKV_OK, bkv_rollback(read));
        ANSWERS(BKV_OK, bkv_rollback(write));
    }
    ANSWERS(BKV_OK, bkv_close(db));
}

static void test_range_calls(void) {
    bkv_Db db = begin_with("range.bkv");
    bkv_Tx tx;
    bkv_Table table;
    bkv_Range range, other;
    uint8_t key[8], value[8];
    uint64_t key_len, value_len;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, put(table, "key", "value"));
    ANSWERS(BKV_INVALID_ARGUMENT, bkv_range(table, 3, NULL, 0, BKV_UNBOUNDED, NULL, 0, &range));
    ANSWERS(BKV_INVALID_ARGUMENT, bkv_range(table, BKV_UNBOUNDED, NULL, 0, -1, NULL, 0, &range));
    CHECK(range.number == 0);
    /* Nobody reads the key where there is no bound, so it does no harm if its length is wrong. */
    static const uint8_t one[1];
    ANSWERS(BKV_OK, bkv_range(table, BKV_UNBOUNDED, one, (size_t)1 << 28, BKV_UNBOUNDED, one, (size_t)1 << 28, &range));
    ANSWERS(BKV_OK, bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len));
    CHECK(key_len == 1 && key[0] == 'a');

    /* While a buffer is too small, the range stays where it is. */
    ANSWERS(BKV_OK, bkv_range(table, BKV_EXCLUDED, BYTES("a"), BKV_UNBOUNDED, NULL, 0, &range));
    for (int back = 0; back < 2; back++) {
        size_t room[3][2] = {{0, 0}, {2, 5}, {3, 4}};
        for (size_t i = 0; i < 3; i++) {
            memset(key, 'x', sizeof key);
            int32_t (*step)(bkv_Range, uint8_t *, size_t, uint64_t *, uint8_t *, size_t, uint64_t *) = back ? bkv_next_back : bkv_next;
            ANSWERS(BKV_BUFFER_TOO_SMALL, step(range, room[i][0] ? key : NULL, room[i][0], &key_len, value, room[i][1], &value_len));
            CHECK(key_len == 3 && value_len == 5 && key[0] == 'x');
        }
    }
    ANSWERS(BKV_OK, bkv_next(range, key, 3, &key_len, value, 5, &value_len));
    CHECK(key_len == 3 && memcmp(key, "keyxx", 5) == 0 && value_len == 5 && memcmp(value, "value", 5) == 0);

    /* Closing one leaves the others alone. */
    ANSWERS(BKV_OK, bkv_prefix(table, NULL, 0, &other));
    ANSWERS(BKV_OK, bkv_close_range(range));
    ANSWERS(BKV_INVALID_HANDLE, bkv_close_range(range));
    ANSWERS(BKV_INVALID_HANDLE, bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len));
    ANSWERS(BKV_OK, bkv_next(other, key, sizeof key, &key_len, value, sizeof value, &value_len));
    CHECK(key_len == 1 && key[0] == 'a');

    /* A range goes on with what it finds, also if the transaction changes: here entries are added in front
       of it and behind it, and each is removed once it was visited. */
    ANSWERS(BKV_OK, put(table, "0", "behind"));
    ANSWERS(BKV_OK, put(table, "b", "ahead"));
    int visited = 0;
    int32_t status;
    while ((status = bkv_next(other, key, sizeof key, &key_len, value, sizeof value, &value_len)) == BKV_OK) {
        CHECK(key[0] == (visited++ ? 'k' : 'b'));
        ANSWERS(BKV_OK, bkv_remove(table, key, key_len));
    }
    ANSWERS(BKV_NOT_FOUND, status);
    CHECK(visited == 2 && has(table, "0", "behind") && has(table, "a", "1") && has(table, "key", NULL));
    ANSWERS(BKV_OK, put(table, "z", "late"));
    ANSWERS(BKV_OK, bkv_next(other, key, sizeof key, &key_len, value, sizeof value, &value_len));
    CHECK(key_len == 1 && key[0] == 'z');
    ANSWERS(BKV_OK, bkv_rollback(tx));
    ANSWERS(BKV_OK, bkv_close(db));
}

/* So many entries that it takes several levels of pages to find one. Entry i has the key 2 * i. */
enum { LARGE = 30000 };

static void large_key(uint32_t number, uint8_t key[4]) {
    for (int i = 0; i < 4; i++) key[i] = (uint8_t)(number >> (24 - 8 * i));
}

static void test_large_table(void) {
    uint64_t random = 2463534242u;
    bkv_Db db = begin_with("large.bkv");
    bkv_Tx tx;
    bkv_Table table;
    bkv_Range range;
    uint8_t key[4], other[4], value[100] = {0};
    uint64_t key_len, value_len;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_create_table(tx, "large", &table));
    for (uint32_t i = 0; i < LARGE; i++) {
        large_key(i * 7919 % LARGE * 2, key);
        ANSWERS(BKV_OK, bkv_insert(table, key, 4, value, sizeof value));
    }
    for (int kind = 0; kind < 2; kind++) {
        for (int n = 0; n < 300; n++) {
            uint32_t a = (uint32_t)(next_random(&random) % (2 * LARGE)), b = (uint32_t)(next_random(&random) % (2 * LARGE));
            bool whole = n == 0;
            large_key(a, key);
            large_key(b, other);
            ANSWERS(BKV_OK, bkv_range(table, whole ? BKV_UNBOUNDED : BKV_INCLUDED, key, 4, whole ? BKV_UNBOUNDED : BKV_EXCLUDED, other, 4, &range));
            uint32_t first = whole ? 0 : (a + 1) / 2, end = whole ? LARGE : (b + 1) / 2;
            /* All of it once, and otherwise a while from both ends. */
            for (int step = 0; whole || step < 40; step++) {
                bool back = next_random(&random) % 2;
                int32_t status = back ? bkv_next_back(range, other, 4, &key_len, value, sizeof value, &value_len)
                                      : bkv_next(range, other, 4, &key_len, value, sizeof value, &value_len);
                if (first >= end) {
                    ANSWERS(BKV_NOT_FOUND, status);
                    break;
                }
                ANSWERS(BKV_OK, status);
                large_key(2 * (back ? --end : first++), key);
                CHECK(memcmp(key, other, 4) == 0 && value_len == sizeof value);
            }
        }
        /* The second time in a read transaction. */
        ANSWERS(BKV_OK, kind == 0 ? bkv_commit(tx, BKV_IMMEDIATE) : bkv_rollback(tx));
        if (kind == 0) ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
        if (kind == 0) ANSWERS(BKV_OK, bkv_open_table(tx, "large", &table));
    }
    ANSWERS(BKV_OK, bkv_close(db));
}

/* If each of them took as long as there are others, this would take minutes. */
static void test_many_ranges(void) {
    enum { MANY = 200000 };
    bkv_Db db = begin_with("manyranges.bkv");
    bkv_Tx tx;
    bkv_Table table;
    bkv_Range *all = calloc(MANY, sizeof *all);
    CHECK(all != NULL);
    ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    for (size_t i = 0; i < MANY; i++) ANSWERS(BKV_OK, bkv_prefix(table, BYTES("a"), &all[i]));
    for (size_t i = 0; i < MANY; i++) ANSWERS(BKV_OK, bkv_close_range(all[i]));
    free(all);
    ANSWERS(BKV_OK, bkv_rollback(tx));
    ANSWERS(BKV_OK, bkv_close(db));
}

/* ---- Transactions and handles ---- */

/* Everything that takes the handle of a transaction, or one that came out of it. */
static void expect_invalid(bkv_Tx tx, bkv_Table table, bkv_Range range) {
    bkv_Table opened;
    bkv_Range begun;
    uint8_t key[8], value[8];
    uint64_t key_len, value_len;
    ANSWERS(BKV_INVALID_HANDLE, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_INVALID_HANDLE, bkv_rollback(tx));
    ANSWERS(BKV_INVALID_HANDLE, bkv_open_table(tx, "t", &opened));
    ANSWERS(BKV_INVALID_HANDLE, bkv_create_table(tx, "new", &opened));
    ANSWERS(BKV_INVALID_HANDLE, bkv_drop_table(tx, "t"));
    ANSWERS(BKV_INVALID_HANDLE, bkv_get(table, BYTES("a"), value, sizeof value, &value_len));
    ANSWERS(BKV_INVALID_HANDLE, put(table, "a", "2"));
    ANSWERS(BKV_INVALID_HANDLE, bkv_remove(table, BYTES("a")));
    ANSWERS(BKV_INVALID_HANDLE, bkv_clear(table));
    ANSWERS(BKV_INVALID_HANDLE, bkv_range(table, BKV_UNBOUNDED, NULL, 0, BKV_UNBOUNDED, NULL, 0, &begun));
    ANSWERS(BKV_INVALID_HANDLE, bkv_prefix(table, NULL, 0, &begun));
    ANSWERS(BKV_INVALID_HANDLE, bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len));
    ANSWERS(BKV_INVALID_HANDLE, bkv_next_back(range, key, sizeof key, &key_len, value, sizeof value, &value_len));
    ANSWERS(BKV_INVALID_HANDLE, bkv_close_range(range));
}

static void expect_invalid_db(bkv_Db db) {
    bkv_Tx tx;
    ANSWERS(BKV_INVALID_HANDLE, bkv_begin_read(db, &tx));
    ANSWERS(BKV_INVALID_HANDLE, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_INVALID_HANDLE, bkv_begin_write(db, false, &tx));
    ANSWERS(BKV_INVALID_HANDLE, bkv_sync(db));
    ANSWERS(BKV_INVALID_HANDLE, bkv_close(db));
}

static void test_transactions(void) {
    bkv_Db db = begin_with("transactions.bkv");
    bkv_Tx write, read;
    bkv_Table table, seen;
    bkv_Range range;
    uint8_t key[8], value[8];
    uint64_t key_len, value_len;

    /* A reader goes on seeing what there was when it began, and cannot change it. */
    ANSWERS(BKV_OK, bkv_begin_read(db, &read));
    ANSWERS(BKV_OK, bkv_open_table(read, "t", &seen));
    ANSWERS(BKV_OK, bkv_begin_write(db, false, &write));
    ANSWERS(BKV_OK, bkv_open_table(write, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", "2"));
    CHECK(has(table, "a", "2") && has(seen, "a", "1") && stored(db, "t", "a", "1"));
    ANSWERS(BKV_INVALID_ARGUMENT, bkv_commit(write, 3));
    ANSWERS(BKV_INVALID_ARGUMENT, bkv_commit(write, -1));
    ANSWERS(BKV_OK, bkv_commit(write, BKV_SINGLE_FLUSH));
    CHECK(has(seen, "a", "1") && stored(db, "t", "a", "2"));
    ANSWERS(BKV_READ_ONLY, put(seen, "a", "3"));
    ANSWERS(BKV_READ_ONLY, bkv_remove(seen, BYTES("a")));
    ANSWERS(BKV_READ_ONLY, bkv_clear(seen));
    ANSWERS(BKV_READ_ONLY, bkv_create_table(read, "u", &table));
    ANSWERS(BKV_READ_ONLY, bkv_drop_table(read, "t"));
    ANSWERS(BKV_READ_ONLY, bkv_commit(read, BKV_IMMEDIATE));
    CHECK(has(seen, "a", "1"));
    ANSWERS(BKV_OK, bkv_prefix(seen, NULL, 0, &range));

    /* A table of one transaction does not lead into another, not even if it has the same place. */
    ANSWERS(BKV_OK, bkv_rollback(read));
    expect_invalid(read, seen, range);
    bkv_Tx next;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &next));
    CHECK(next.seat == read.seat || next.seat == write.seat);
    ANSWERS(BKV_OK, bkv_open_table(next, "t", &table));
    ANSWERS(BKV_OK, bkv_prefix(table, NULL, 0, &range));
    expect_invalid(read, seen, (bkv_Range){read, range.number});
    expect_invalid(write, (bkv_Table){write, 0}, (bkv_Range){write, range.number});
    ANSWERS(BKV_INVALID_HANDLE, put((bkv_Table){next, 1}, "a", "3"));
    ANSWERS(BKV_INVALID_HANDLE, bkv_close_range((bkv_Range){next, range.number + 1}));
    CHECK(has(table, "a", "2"));
    ANSWERS(BKV_OK, bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len));

    /* Giving up undoes everything. */
    ANSWERS(BKV_OK, put(table, "a", "3"));
    ANSWERS(BKV_OK, bkv_create_table(next, "u", &table));
    ANSWERS(BKV_OK, put(table, "a", "3"));
    ANSWERS(BKV_OK, bkv_rollback(next));
    CHECK(stored(db, "t", "a", "2") && stored(db, "u", "a", NULL));

    /* Deferred commits are there at once, and stay after a sync or after closing. */
    for (int i = 0; i < 2; i++) {
        const char *text = i ? "5" : "4";
        ANSWERS(BKV_OK, bkv_begin_write(db, true, &write));
        ANSWERS(BKV_OK, bkv_open_table(write, "t", &table));
        ANSWERS(BKV_OK, put(table, "a", text));
        ANSWERS(BKV_OK, bkv_commit(write, BKV_DEFERRED));
        CHECK(stored(db, "t", "a", text));
        if (i == 0) ANSWERS(BKV_OK, bkv_sync(db));
        ANSWERS(BKV_OK, bkv_close(db));
        ANSWERS(BKV_OK, bkv_open("transactions.bkv", USUAL, &db));
        CHECK(stored(db, "t", "a", text));
    }
    ANSWERS(BKV_OK, bkv_sync(db));
    ANSWERS(BKV_OK, bkv_close(db));
}

static void test_handles(void) {
    bkv_Db db = begin_with("handles.bkv");
    bkv_Tx tx;
    ANSWERS(BKV_OK, bkv_begin_read(db, &tx));

    /* Nothing at all, numbers out of thin air, and handles of another kind. */
    uint64_t random = 362436069, numbers[] = {0, 1, UINT64_MAX, tx.number, next_random(&random), next_random(&random)};
    for (size_t i = 0; i < COUNT(numbers); i++) {
        bkv_Tx wrong = {numbers[i], tx.number};
        expect_invalid(wrong, (bkv_Table){wrong, 0}, (bkv_Range){wrong, 1});
        expect_invalid_db((bkv_Db){numbers[i]});
    }
    bkv_Tx wrong = {db.id, tx.number};
    expect_invalid(wrong, (bkv_Table){wrong, 0}, (bkv_Range){wrong, 1});
    expect_invalid_db((bkv_Db){tx.seat});
    for (size_t i = 0; i < COUNT(numbers); i++) {
        if (numbers[i] == tx.number) continue;
        wrong = (bkv_Tx){tx.seat, numbers[i]};
        expect_invalid(wrong, (bkv_Table){wrong, 0}, (bkv_Range){wrong, 1});
    }

    /* None of that did any harm. */
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    CHECK(has(table, "a", "1"));
    ANSWERS(BKV_OK, bkv_rollback(tx));
    ANSWERS(BKV_OK, bkv_close(db));
    expect_invalid_db(db);

    /* A database that is opened again has another handle. */
    bkv_Db again;
    ANSWERS(BKV_OK, bkv_open("handles.bkv", USUAL, &again));
    expect_invalid_db(db);
    ANSWERS(BKV_OK, bkv_close(again));
}

static void test_closing(void) {
    bkv_Db db = begin_with("closing.bkv"), again;
    bkv_Tx write, read, other;
    bkv_Table table;

    /* Nothing that would have to wait for a transaction of the same thread does wait. */
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &write));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_close(db));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_sync(db));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, true, &other));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, false, &other));
    CHECK(other.seat == 0 && other.number == 0);

    /* The database is still open, and so is the transaction. */
    ANSWERS(BKV_OK, bkv_open_table(write, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", "2"));
    ANSWERS(BKV_OK, bkv_commit(write, BKV_DEFERRED));
    CHECK(stored(db, "t", "a", "2"));

    /* Readers may go on. The file is not free before the last one has ended. */
    ANSWERS(BKV_OK, bkv_begin_read(db, &read));
    ANSWERS(BKV_OK, bkv_begin_read(db, &other));
    ANSWERS(BKV_OK, bkv_close(db));
    expect_invalid_db(db);
    ANSWERS(BKV_LOCKED, bkv_open("closing.bkv", USUAL, &again));
    ANSWERS(BKV_OK, bkv_rollback(other));
    ANSWERS(BKV_LOCKED, bkv_open("closing.bkv", USUAL, &again));
    ANSWERS(BKV_OK, bkv_open_table(read, "t", &table));
    CHECK(has(table, "a", "2"));
    ANSWERS(BKV_OK, bkv_rollback(read));
    ANSWERS(BKV_OK, bkv_open("closing.bkv", USUAL, &again));
    CHECK(stored(again, "t", "a", "2"));
    ANSWERS(BKV_OK, bkv_close(again));
}

/* More transactions than there are handles for. */
static void test_many(void) {
    enum { MANY = 70000 };
    bkv_Db db = begin_with("many.bkv"), other;
    bkv_Tx *all = calloc(MANY, sizeof *all);
    CHECK(all != NULL);
    size_t n = 0;
    int32_t status;
    while (n < MANY && (status = bkv_begin_read(db, &all[n])) == BKV_OK) n++;
    /* Some systems do not let a program map a file as often. */
    CHECK(n < MANY && n > 1000 && (status == BKV_TOO_MANY_HANDLES || status == -ENOMEM));
    if (status == BKV_TOO_MANY_HANDLES) ANSWERS(BKV_TOO_MANY_HANDLES, bkv_open("many2.bkv", USUAL, &other));
    ANSWERS(BKV_OK, bkv_rollback(all[--n]));
    ANSWERS(BKV_OK, bkv_begin_read(db, &all[n]));
    ANSWERS(BKV_OK, bkv_rollback(all[n]));
    while (n > 0) ANSWERS(BKV_OK, bkv_rollback(all[--n]));
    free(all);
    /* Those that have ended do not count. */
    ANSWERS(BKV_OK, bkv_open("many2.bkv", USUAL, &other));
    ANSWERS(BKV_OK, bkv_close(other));
    CHECK(stored(db, "t", "a", "1"));
    ANSWERS(BKV_OK, bkv_close(db));
}

static void expect_trap(int line, int32_t status) {
    int32_t code = bkv_last_trap_code();
    bool said = bkv_last_trap_msg()[0] != 0 && bkv_cdylib_last_trap() == 1;
    check(line, "the call breaks off and says why", status == BKV_TRAPPED && code != 0 && said);
}

#define TRAPS(call) expect_trap(__LINE__, call)

static void test_traps(void) {
    bkv_Db db = begin_with("traps.bkv");
    bkv_Tx tx;
    bkv_Table table;
    bkv_Range range;
    uint8_t buffer[16] = "a";
    uint64_t len;
    TRAPS(bkv_open(NULL, USUAL, &db));
    TRAPS(bkv_open("traps.bkv", USUAL, NULL));
    TRAPS(bkv_begin_read(db, NULL));
    TRAPS(bkv_begin_write(db, true, NULL));
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    CHECK(bkv_last_trap_code() == 0);
    TRAPS(bkv_open_table(tx, NULL, &table));
    TRAPS(bkv_open_table(tx, "t", NULL));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    TRAPS(bkv_insert(table, NULL, 1, BYTES("2")));
    TRAPS(bkv_insert(table, BYTES("a"), NULL, 1));
    TRAPS(bkv_get(table, BYTES("a"), NULL, 1, &len));
    TRAPS(bkv_get(table, BYTES("a"), buffer, sizeof buffer, NULL));
    /* Results over arguments, and over each other. */
    TRAPS(bkv_get(table, buffer, 1, buffer, sizeof buffer, &len));
    TRAPS(bkv_get(table, BYTES("a"), (uint8_t *)&len, sizeof len, &len));
    ANSWERS(BKV_OK, bkv_prefix(table, NULL, 0, &range));
    TRAPS(bkv_next(range, buffer, 8, &len, buffer + 7, 8, &len));
    TRAPS(bkv_prefix(table, NULL, 1, &range));
    bkv_Options odd;
    memset(&odd, 2, sizeof odd);
    TRAPS(bkv_open("traps2.bkv", odd, &db));
    /* The next call, whatever it is, takes the reason away. */
    CHECK(bkv_version()[0] != 0 && bkv_last_trap_code() == 0 && bkv_last_trap_msg()[0] == 0);

    /* All of them broke off before they began, so everything goes on. */
    CHECK(has(table, "a", "1"));
    ANSWERS(BKV_OK, put(table, "a", "2"));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    CHECK(stored(db, "t", "a", "2"));
    ANSWERS(BKV_OK, bkv_close(db));
}

#ifdef CAN_FAIL
/* Begins a write transaction that sets a to `value`. */
static bkv_Tx change(bkv_Db db, const char *value) {
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", value));
    return tx;
}

static void test_failing_disk(void) {
    bkv_Db db = begin_with("failing.bkv");
    bkv_Tx tx = change(db, "2");

    /* A full disk costs the transaction, and nothing else. */
    disk_full = true;
    ANSWERS(BKV_DISK_FULL, bkv_commit(tx, BKV_IMMEDIATE));
    disk_full = false;
    ANSWERS(BKV_INVALID_HANDLE, bkv_rollback(tx));
    CHECK(stored(db, "t", "a", "1"));
    ANSWERS(BKV_OK, bkv_commit(change(db, "2"), BKV_IMMEDIATE));

    /* The pages do not get to the disk: nothing is stored, and the database stops writing. */
    tx = change(db, "3");
    good_flushes = 0;
    ANSWERS(BKV_SYNC_FAILED, bkv_commit(tx, BKV_IMMEDIATE));
    good_flushes = INT_MAX;
    ANSWERS(BKV_INVALID_HANDLE, bkv_rollback(tx));
    ANSWERS(BKV_POISONED, bkv_begin_write(db, true, &tx));
    CHECK(stored(db, "t", "a", "2"));
    ANSWERS(BKV_OK, bkv_close(db));
    ANSWERS(BKV_OK, bkv_open("failing.bkv", USUAL, &db));
    CHECK(stored(db, "t", "a", "2"));

    /* The commit record may not have got there: opening the database again tells. */
    tx = change(db, "3");
    good_flushes = 1;
    ANSWERS(BKV_COMMIT_UNKNOWN, bkv_commit(tx, BKV_IMMEDIATE));
    good_flushes = INT_MAX;
    ANSWERS(BKV_POISONED, bkv_begin_write(db, false, &tx));
    ANSWERS(BKV_OK, bkv_close(db));
    ANSWERS(BKV_OK, bkv_open("failing.bkv", USUAL, &db));
    CHECK(stored(db, "t", "a", "3"));

    /* A deferred commit that cannot be made durable is lost, and closing says so. */
    ANSWERS(BKV_OK, bkv_commit(change(db, "4"), BKV_DEFERRED));
    good_flushes = 0;
    ANSWERS(BKV_SYNC_FAILED, bkv_sync(db));
    good_flushes = INT_MAX;
    ANSWERS(BKV_POISONED, bkv_close(db));
    expect_invalid_db(db);

    good_flushes = 0;
    ANSWERS(BKV_SYNC_FAILED, bkv_open("failing.bkv", USUAL, &db));
    good_flushes = INT_MAX;
    bkv_Options write_ahead = {.max_dirty_bytes = 1};
    ANSWERS(BKV_OK, bkv_open("failing.bkv", write_ahead, &db));
    CHECK(stored(db, "t", "a", "3"));

    /* A transaction that writes ahead of its commit runs into a full disk earlier. It can only be given up. */
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    disk_full = true;
    ANSWERS(BKV_DISK_FULL, put(table, "a", "4"));
    disk_full = false;
    uint8_t buffer[8];
    uint64_t len;
    bkv_Range range;
    ANSWERS(BKV_DISK_FULL, bkv_get(table, BYTES("a"), buffer, sizeof buffer, &len));
    ANSWERS(BKV_DISK_FULL, put(table, "b", "4"));
    ANSWERS(BKV_DISK_FULL, bkv_prefix(table, NULL, 0, &range));
    ANSWERS(BKV_DISK_FULL, bkv_create_table(tx, "u", &table));
    ANSWERS(BKV_DISK_FULL, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_INVALID_HANDLE, bkv_rollback(tx));
    CHECK(stored(db, "t", "a", "3"));
    ANSWERS(BKV_OK, bkv_commit(change(db, "4"), BKV_IMMEDIATE));
    ANSWERS(BKV_OK, bkv_close(db));
}

#ifdef CAN_RUN_OUT
/* The calls that can lose something if they break off. */
enum { INSERT, COMMIT, ROLLBACK, CALLS };

/* Lets one of them run out of memory after some allocations. Answers whether it takes that many. */
static bool run_out_of_memory(int call, long allocations) {
    bkv_Db db = begin_with("memory.bkv");
    bkv_Tx tx = change(db, "2"), other;
    bkv_Table table;
    static const uint8_t value[20000];
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    for (uint32_t i = 0; i < 2000; i++) ANSWERS(BKV_OK, bkv_insert(table, (uint8_t *)&i, sizeof i, value, 100));
    good_allocations = allocations;
    int32_t status = call == INSERT ? bkv_insert(table, BYTES("long"), value, sizeof value)
                   : call == COMMIT ? bkv_commit(tx, BKV_IMMEDIATE) : bkv_rollback(tx);
    good_allocations = -1;
    if (!was_refused) return false;
    /* The engine can do without some of them. */
    if (status == BKV_OK) return true;
    CHECK(status == BKV_TRAPPED && bkv_last_trap_code() != 0);
    /* The transaction counts as in use from now on, and nobody in this thread waits for it. */
    ANSWERS(BKV_BUSY, put(table, "a", "3"));
    ANSWERS(BKV_BUSY, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_BUSY, bkv_rollback(tx));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, true, &other));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, false, &other));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_sync(db));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_close(db));
    return true;
}

/* Each time in a program of its own, whose end is that of a crash for the file. */
static void test_out_of_memory(void) {
    for (int call = 0; call < CALLS; call++) {
        long allocations = 0;
        for (bool refused = true; refused; allocations++) {
            int status;
            pid_t child = fork();
            CHECK(child >= 0);
            if (child == 0) _exit(run_out_of_memory(call, allocations) ? 0 : 3);
            CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == 3));
            refused = WEXITSTATUS(status) == 0;
            bkv_Db db;
            ANSWERS(BKV_OK, bkv_open("memory.bkv", USUAL, &db));
            CHECK(stored(db, "t", "a", "1") || (call == COMMIT && stored(db, "t", "a", "2")));
            ANSWERS(BKV_OK, bkv_close(db));
        }
        /* Every call was refused memory at least once, and then it was not any more. */
        CHECK(allocations > 1);
    }
}
#endif
#endif

/* ---- Threads ---- */

static pthread_t start(void *(*run)(void *), void *argument) {
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, run, argument) == 0);
    return thread;
}

static void finish(pthread_t thread) { CHECK(pthread_join(thread, NULL) == 0); }

enum { ACCOUNTS = 50, EACH = 100, THREADS = 4 };

static atomic_bool done;

static uint64_t balance(bkv_Table table, uint32_t account) {
    uint64_t amount = 0, len;
    ANSWERS(BKV_OK, bkv_get(table, (uint8_t *)&account, sizeof account, (uint8_t *)&amount, sizeof amount, &len));
    CHECK(len == sizeof amount);
    return amount;
}

static void set_balance(bkv_Table table, uint32_t account, uint64_t amount) {
    ANSWERS(BKV_OK, bkv_insert(table, (uint8_t *)&account, sizeof account, (uint8_t *)&amount, sizeof amount));
}

/* No money is ever lost or made, whatever is being moved at the moment. */
static void *add_up(void *argument) {
    bkv_Db db = *(bkv_Db *)argument;
    do {
        bkv_Tx tx;
        bkv_Table table;
        bkv_Range range;
        uint32_t account;
        uint64_t amount, sum = 0, found = 0, key_len, value_len;
        ANSWERS(BKV_OK, bkv_begin_read(db, &tx));
        ANSWERS(BKV_OK, bkv_open_table(tx, "bank", &table));
        ANSWERS(BKV_OK, bkv_prefix(table, NULL, 0, &range));
        int32_t status;
        while ((status = bkv_next(range, (uint8_t *)&account, sizeof account, &key_len, (uint8_t *)&amount, sizeof amount, &value_len)) == BKV_OK) {
            sum += amount;
            found++;
        }
        ANSWERS(BKV_NOT_FOUND, status);
        CHECK(found == ACCOUNTS && sum == ACCOUNTS * EACH);
        ANSWERS(BKV_OK, bkv_rollback(tx));
    } while (!done);
    return NULL;
}

/* Every thread gets other random numbers. */
static atomic_uint seeds;

/* Several of these wait for each other. */
static void *move_money(void *argument) {
    bkv_Db db = *(bkv_Db *)argument;
    uint64_t random = 1099511628211u + seeds++;
    for (int i = 0; i < 200; i++) {
        bkv_Tx tx;
        bkv_Table table;
        uint32_t from = next_random(&random) % ACCOUNTS, to = next_random(&random) % ACCOUNTS;
        ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
        ANSWERS(BKV_OK, bkv_open_table(tx, "bank", &table));
        uint64_t amount = next_random(&random) % (balance(table, from) + 1);
        set_balance(table, from, balance(table, from) - amount);
        set_balance(table, to, balance(table, to) + amount);
        if (i % 5 == 0) ANSWERS(BKV_OK, bkv_rollback(tx));
        else ANSWERS(BKV_OK, bkv_commit(tx, i % 50 == 1 ? BKV_IMMEDIATE : BKV_DEFERRED));
        if (i % 50 == 2) ANSWERS(BKV_OK, bkv_sync(db));
    }
    return NULL;
}

static void test_bank(void) {
    bkv_Db db = begin_with("bank.bkv");
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_create_table(tx, "bank", &table));
    for (uint32_t i = 0; i < ACCOUNTS; i++) set_balance(table, i, EACH);
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    pthread_t readers[THREADS], writers[THREADS];
    done = false;
    for (int i = 0; i < THREADS; i++) readers[i] = start(add_up, &db), writers[i] = start(move_money, &db);
    for (int i = 0; i < THREADS; i++) finish(writers[i]);
    done = true;
    for (int i = 0; i < THREADS; i++) finish(readers[i]);
    ANSWERS(BKV_OK, bkv_close(db));
}

static atomic_uint inserted, refused;

/* Uses a transaction that others are using as well. A call either does all of its work or nothing. */
static void *crowd(void *argument) {
    bkv_Table table = *(bkv_Table *)argument;
    static atomic_uint newest;
    static const uint8_t value[100000];
    uint32_t mine = 0;
    while (mine < 300 || (refused == 0 && mine < 100000)) {
        uint32_t key = newest++;
        int32_t status = bkv_insert(table, (uint8_t *)&key, sizeof key, value, mine % 10 ? 10 : sizeof value);
        if (status == BKV_OK) inserted++;
        else ANSWERS(BKV_BUSY, status), refused++;
        mine++;
    }
    return NULL;
}

static void test_shared_transaction(void) {
    bkv_Db db = begin_with("shared.bkv");
    bkv_Tx tx;
    bkv_Table table;
    bkv_Range range;
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_create_table(tx, "crowd", &table));
    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++) threads[i] = start(crowd, &table);
    for (int i = 0; i < THREADS; i++) finish(threads[i]);
    CHECK(refused > 0);
    uint8_t key[4];
    uint64_t key_len, value_len;
    unsigned found = 0;
    ANSWERS(BKV_OK, bkv_prefix(table, NULL, 0, &range));
    static uint8_t value[100000];
    int32_t status;
    while ((status = bkv_next(range, key, sizeof key, &key_len, value, sizeof value, &value_len)) == BKV_OK) found++;
    ANSWERS(BKV_NOT_FOUND, status);
    CHECK(found == inserted);
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    ANSWERS(BKV_OK, bkv_close(db));
}

/* Uses only its own transactions, and ends each of them twice, as programs do that want to be sure. That must
   not get in the way of other threads, which have the same places for theirs. */
static void *end_twice(void *argument) {
    bkv_Db db = *(bkv_Db *)argument;
    for (int i = 0; i < 20000; i++) {
        bkv_Tx tx;
        bkv_Table table;
        bool write = i % 16 == 0;
        ANSWERS(BKV_OK, write ? bkv_begin_write(db, true, &tx) : bkv_begin_read(db, &tx));
        ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
        CHECK(has(table, "a", "1"));
        if (write) ANSWERS(BKV_OK, put(table, "b", "2"));
        ANSWERS(BKV_OK, write ? bkv_commit(tx, BKV_DEFERRED) : bkv_rollback(tx));
        for (int again = 0; again < 2; again++) ANSWERS(BKV_INVALID_HANDLE, bkv_rollback(tx));
    }
    return NULL;
}

static void test_ending_twice(void) {
    bkv_Db db = begin_with("twice.bkv");
    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++) threads[i] = start(end_twice, &db);
    for (int i = 0; i < THREADS; i++) finish(threads[i]);
    ANSWERS(BKV_OK, bkv_close(db));
}

static void *commit_it(void *argument) {
    ANSWERS(BKV_OK, bkv_commit(*(bkv_Tx *)argument, BKV_IMMEDIATE));
    return NULL;
}

/* What needs the writer while another thread has it: waits, or does not. */
static void *wait_for_writer(void *argument) {
    bkv_Db db = *(bkv_Db *)argument;
    bkv_Tx tx;
    bkv_Table table;
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, false, &tx));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_close(db));
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    CHECK(has(table, "a", "2"));
    ANSWERS(BKV_OK, put(table, "a", "3"));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_IMMEDIATE));
    return NULL;
}

static void *sync_it(void *argument) {
    ANSWERS(BKV_OK, bkv_sync(*(bkv_Db *)argument));
    return NULL;
}

static bkv_Tx handed_over;

static void *begin_it(void *argument) {
    ANSWERS(BKV_OK, bkv_begin_write(*(bkv_Db *)argument, true, &handed_over));
    return NULL;
}

static void test_handing_over(void) {
    bkv_Db db = begin_with("over.bkv");
    bkv_Tx tx, other;
    bkv_Table table;

    /* A transaction can end in another thread, and then the first one can begin the next. */
    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    finish(start(commit_it, &tx));

    /* Whoever uses a transaction is the one who must not wait for it, and not who began it. The system may
       give the thread that waits below the identity of the one that began it here and is gone. */
    finish(start(begin_it, &db));
    tx = handed_over;
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_begin_write(db, true, &other));
    ANSWERS(BKV_WRITER_ACTIVE, bkv_sync(db));
    ANSWERS(BKV_OK, put(table, "a", "2"));
    pthread_t waiting = start(wait_for_writer, &db);
    usleep(50000);
    CHECK(has(table, "a", "2"));
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_DEFERRED));
    finish(waiting);
    CHECK(stored(db, "t", "a", "3"));

    ANSWERS(BKV_OK, bkv_begin_write(db, true, &tx));
    ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
    ANSWERS(BKV_OK, put(table, "a", "4"));
    waiting = start(sync_it, &db);
    usleep(50000);
    ANSWERS(BKV_OK, bkv_commit(tx, BKV_DEFERRED));
    finish(waiting);
    CHECK(stored(db, "t", "a", "4"));
    ANSWERS(BKV_OK, bkv_close(db));
}

/* Uses a database until somebody closes it. */
static void *use_up(void *argument) {
    bkv_Db db = *(bkv_Db *)argument;
    uint64_t random = 99194853094755497u + seeds++;
    while (true) {
        bkv_Tx tx;
        bool write = next_random(&random) % 8 == 0;
        int32_t status = write ? bkv_begin_write(db, next_random(&random) % 2, &tx) : bkv_begin_read(db, &tx);
        if (status == BKV_INVALID_HANDLE) return NULL;
        if (status == BKV_WRITER_ACTIVE && write) continue;
        ANSWERS(BKV_OK, status);
        bkv_Table table;
        ANSWERS(BKV_OK, bkv_open_table(tx, "t", &table));
        CHECK(has(table, "a", "1"));
        ANSWERS(BKV_OK, write ? bkv_commit(tx, BKV_DEFERRED) : bkv_rollback(tx));
    }
}

static void test_closing_under_load(void) {
    for (int round = 0; round < 20; round++) {
        bkv_Db db = begin_with("load.bkv");
        pthread_t threads[THREADS];
        for (int i = 0; i < THREADS; i++) threads[i] = start(use_up, &db);
        usleep(1000);
        int32_t status;
        while ((status = bkv_close(db)) != BKV_OK) CHECK(status == BKV_BUSY || status == BKV_WRITER_ACTIVE);
        for (int i = 0; i < THREADS; i++) finish(threads[i]);
        /* Nobody is left who could keep the file. */
        ANSWERS(BKV_OK, bkv_open("load.bkv", USUAL, &db));
        CHECK(stored(db, "t", "a", "1"));
        ANSWERS(BKV_OK, bkv_close(db));
    }
}

/* A storm of calls in any order, with handles that may be good or not. Whatever happens, the answers have to
   make sense. Once everything has ended the files have to be free again, and no memory may be left, which the
   address sanitizer sees to. */
enum { FILES = 3, SLOTS = 12 };

static _Atomic uint64_t storm_dbs[FILES];
static bkv_Tx slots[SLOTS];
static pthread_mutex_t slots_lock = PTHREAD_MUTEX_INITIALIZER;

/* The transaction in a slot, which `next` replaces unless it is NULL. */
static bkv_Tx in_slot(size_t slot, const bkv_Tx *next) {
    CHECK(pthread_mutex_lock(&slots_lock) == 0);
    bkv_Tx tx = slots[slot];
    if (next) slots[slot] = *next;
    CHECK(pthread_mutex_unlock(&slots_lock) == 0);
    return tx;
}

/* Ends a transaction that another thread may be using, or may have ended. */
static void end_at_last(bkv_Tx tx) {
    int32_t status;
    do status = bkv_rollback(tx);
    while (status == BKV_BUSY);
    CHECK(status == BKV_OK || status == BKV_INVALID_HANDLE);
}

static void storm_path(char path[16], size_t file) { snprintf(path, 16, "storm%zu.bkv", file); }

static void *storm(void *argument) {
    (void)argument;
    uint64_t random = 6364136223846793005u + seeds++;
    for (int i = 0; i < 250000; i++) {
        uint8_t key[8] = {(uint8_t)(next_random(&random) % 50)}, value[64] = {0};
        uint64_t key_len, value_len;
        size_t file = next_random(&random) % FILES, slot = next_random(&random) % SLOTS, room = next_random(&random) % 65;
        bkv_Db db = {storm_dbs[file]};
        bkv_Tx tx = in_slot(slot, NULL), next;
        bkv_Table table = {tx, next_random(&random) % 3};
        bkv_Range range = {tx, next_random(&random) % 4 + 1};
        int32_t status = BKV_OK;
        switch (next_random(&random) % 16) {
        case 0: {
            char path[16];
            storm_path(path, file);
            status = bkv_open(path, USUAL, &db);
            if (status == BKV_OK) storm_dbs[file] = db.id;
            break;
        }
        case 1:
            /* Seldom, because opening and closing go to the disk. */
            if (room == 0) status = bkv_close(db);
            break;
        case 2: case 3: case 4:
            status = room % 3 ? bkv_begin_read(db, &next) : bkv_begin_write(db, false, &next);
            if (status != BKV_OK) break;
            end_at_last(in_slot(slot, &next));
            status = bkv_open_table(next, "t", &table);
            if (status == BKV_TABLE_NOT_FOUND) status = bkv_create_table(next, "t", &table);
            break;
        case 5: status = bkv_commit(tx, BKV_DEFERRED); break;
        case 6: status = bkv_rollback(tx); break;
        case 7: status = bkv_open_table(tx, "t", &table); break;
        case 8: case 9: status = bkv_insert(table, key, room % 8 + 1, value, room); break;
        case 10: status = bkv_remove(table, key, room % 8 + 1); break;
        case 11: status = bkv_get(table, key, room % 8 + 1, value, room, &value_len); break;
        case 12: status = bkv_prefix(table, key, room % 2, &range); break;
        case 13: status = bkv_next(range, key, sizeof key, &key_len, value, room, &value_len); break;
        case 14: status = bkv_next_back(range, key, sizeof key, &key_len, value, room, &value_len); break;
        case 15: status = room ? bkv_close_range(range) : bkv_drop_table(tx, "t"); break;
        }
        bool sensible = status == BKV_OK || status == BKV_NOT_FOUND || status == BKV_BUFFER_TOO_SMALL
            || status == BKV_INVALID_HANDLE || status == BKV_BUSY || status == BKV_READ_ONLY || status == BKV_WRITER_ACTIVE
            || status == BKV_LOCKED || status == BKV_TABLE_NOT_FOUND || status == BKV_TABLE_EXISTS;
        if (!sensible) ANSWERS(BKV_OK, status);
    }
    return NULL;
}

static void test_storm(void) {
    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++) threads[i] = start(storm, NULL);
    for (int i = 0; i < THREADS; i++) finish(threads[i]);
    for (size_t i = 0; i < SLOTS; i++) end_at_last(slots[i]);
    for (size_t i = 0; i < FILES; i++) {
        bkv_Db db = {storm_dbs[i]};
        char path[16];
        storm_path(path, i);
        int32_t status = bkv_close(db);
        CHECK(status == BKV_OK || status == BKV_INVALID_HANDLE);
        ANSWERS(BKV_OK, bkv_open(path, USUAL, &db));
        ANSWERS(BKV_OK, bkv_close(db));
    }
}

static void *work_in_thread(void *argument) {
    (void)argument;
    CHECK(bkv_thread_enter() == 0);
    test_entries();
    test_range_calls();
    bkv_thread_leave();
    test_transactions();
    return NULL;
}

/* Threads get smaller stacks than programs do, and some systems give them very small ones. */
static void test_small_stack(void) {
    pthread_attr_t attributes;
    pthread_t thread;
    CHECK(pthread_attr_init(&attributes) == 0 && pthread_attr_setstacksize(&attributes, 256 * 1024) == 0);
    CHECK(pthread_create(&thread, &attributes, work_in_thread, NULL) == 0);
    finish(thread);
    pthread_attr_destroy(&attributes);
}

int main(int count, char **arguments) {
    if (count != 3 || chdir(arguments[1]) != 0) {
        fprintf(stderr, "usage: test DIRECTORY VERSION\n");
        return 2;
    }
    test_messages(arguments[2]);
    test_opening();
    test_options();
    test_damaged_file();
    test_tables();
    test_entries();
    test_ranges();
    test_range_calls();
    test_large_table();
    test_many_ranges();
    test_transactions();
    test_handles();
    test_closing();
    test_many();
    test_traps();
#ifdef CAN_FAIL
    test_failing_disk();
#ifdef CAN_RUN_OUT
    test_out_of_memory();
#endif
#endif
    test_bank();
    test_shared_transaction();
    test_ending_twice();
    test_handing_over();
    test_closing_under_load();
    test_storm();
    test_small_stack();
    printf("ok: %lu checks\n", (unsigned long)checks);
    return 0;
}
