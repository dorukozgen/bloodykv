/* The C interface of BloodyKV. docs/c.md explains it. Written by tools/header.py; do not edit it. */
/* Pointer aliasing contract for @export functions and @c_fn callbacks:
   - Non-null `const` pointer and slice (`const T *`, `size_t`) parameters without
     inline interior mutability may overlap other read-only parameters, but their
     pointed-to bytes must not be modified through any other pointer (including
     `extern` callbacks, ambient globals, or other threads) for the duration of
     the call.
   - Non-null mutable pointer and slice (`T *`, `size_t`) parameters require
     exclusive access for the duration of the call: their pointed-to bytes must
     not be read or written through any other pointer. Entry wrappers trap
     pairwise overlap when at least one passed argument is writable, while callers
     must uphold call-wide immutability and exclusivity against ambient globals,
     `extern` callbacks, and other threads. */
#ifndef BKV_BLOODYKV_H
#define BKV_BLOODYKV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Handles ---- */

/* An open database. Every thread may use it, and several may at a time. */
typedef struct bkv_Db {
    uint64_t id;
} bkv_Db;
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
static_assert(sizeof(bkv_Db) == 8, "bkv_Db size mismatch");
static_assert(alignof(bkv_Db) == 8, "bkv_Db alignment mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bkv_Db) == 8, "bkv_Db size mismatch");
_Static_assert(_Alignof(bkv_Db) == 8, "bkv_Db alignment mismatch");
#endif

/* A transaction. Every thread may use it, but only one at a time. */
typedef struct bkv_Tx {
    uint64_t seat;
    uint64_t number;
} bkv_Tx;
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
static_assert(sizeof(bkv_Tx) == 16, "bkv_Tx size mismatch");
static_assert(alignof(bkv_Tx) == 8, "bkv_Tx alignment mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bkv_Tx) == 16, "bkv_Tx size mismatch");
_Static_assert(_Alignof(bkv_Tx) == 8, "bkv_Tx alignment mismatch");
#endif

/* A table in the transaction that opened it. It ends with that transaction. */
typedef struct bkv_Table {
    bkv_Tx tx;
    uint64_t index;
} bkv_Table;
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
static_assert(sizeof(bkv_Table) == 24, "bkv_Table size mismatch");
static_assert(alignof(bkv_Table) == 8, "bkv_Table alignment mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bkv_Table) == 24, "bkv_Table size mismatch");
_Static_assert(_Alignof(bkv_Table) == 8, "bkv_Table alignment mismatch");
#endif

/* The entries between two keys that have not been visited yet. It ends with its transaction. */
typedef struct bkv_Range {
    bkv_Tx tx;
    uint64_t number;
} bkv_Range;
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
static_assert(sizeof(bkv_Range) == 24, "bkv_Range size mismatch");
static_assert(alignof(bkv_Range) == 8, "bkv_Range alignment mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bkv_Range) == 24, "bkv_Range size mismatch");
_Static_assert(_Alignof(bkv_Range) == 8, "bkv_Range alignment mismatch");
#endif

/* ---- Databases ---- */

/* How to open a database. Set what you do not care about to zero, which stands for the usual choice. */
typedef struct bkv_Options {
    /* Answer `BKV_NO_DATABASE` if there is no database, instead of creating one. */
    bool must_exist;
    /* Compare pages with their checksums every time they are read, and not only the first time. */
    bool verify_always;
    /* The page size of a new database: a power of two from 4096 to 65536. 0 stands for 4096. */
    uint32_t page_size;
    /* How many bytes of changes a write transaction keeps in memory before it writes them to the file
       ahead of its commit. 0 stands for 256 MiB. */
    uint64_t max_dirty_bytes;
} bkv_Options;
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
static_assert(sizeof(bkv_Options) == 16, "bkv_Options size mismatch");
static_assert(alignof(bkv_Options) == 8, "bkv_Options alignment mismatch");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(bkv_Options) == 16, "bkv_Options size mismatch");
_Static_assert(_Alignof(bkv_Options) == 8, "bkv_Options alignment mismatch");
#endif

/* Opens the database at `path`, which is UTF-8, or creates it. Close it with `bkv_close`. */
extern int32_t bkv_open(const char *path, bkv_Options options, bkv_Db *db);

/* Makes deferred commits durable. If a write transaction is open, this waits for it to end, or answers
   `BKV_WRITER_ACTIVE` if the same thread used it last, and would wait for itself. */
extern int32_t bkv_sync(bkv_Db db);

/* Makes deferred commits durable and closes the database. It does not wait for others: it answers
   `BKV_WRITER_ACTIVE` while a write transaction is open, and `BKV_BUSY` while another thread is in a call
   with the same handle, and the database stays open. In all other cases the handle is closed, also if the
   call fails. Deferred commits may be lost then, so call `bkv_sync` first if you want to be able to try
   again. Read transactions may go on. The file stays open and locked until the last of them ends. */
extern int32_t bkv_close(bkv_Db db);

/* ---- Transactions and tables ---- */

/* For `bkv_commit`: when it returns, the transaction is on the disk. */
#define BKV_IMMEDIATE 0

/* The same with one flush instead of two, which takes about half the time if the transaction is small. It
   trusts checksums to tell whether all of it got to the disk. */
#define BKV_SINGLE_FLUSH 1

/* The transaction is visible at once, but a crash undoes it if it comes before the next commit of another
   kind, `bkv_sync` or `bkv_close`. */
#define BKV_DEFERRED 2

/* Begins a read transaction. Until it ends, it sees the newest commit as of now, whatever is committed
   meanwhile. This never waits. End it with `bkv_rollback`. */
extern int32_t bkv_begin_read(bkv_Db db, bkv_Tx *tx);

/* Begins the write transaction. There is one at a time. If another one is open, this waits for it to end,
   or answers `BKV_WRITER_ACTIVE` if `wait` is false, or if the same thread used the other one last, and
   would wait for itself. End it with `bkv_commit` or `bkv_rollback`. */
extern int32_t bkv_begin_write(bkv_Db db, bool wait, bkv_Tx *tx);

/* Stores all changes of a write transaction, or none. `durability` is `BKV_IMMEDIATE`, `BKV_SINGLE_FLUSH`
   or `BKV_DEFERRED`. This ends the transaction, also if it fails, unless the answer is `BKV_READ_ONLY`,
   `BKV_INVALID_ARGUMENT` or `BKV_BUSY`. */
extern int32_t bkv_commit(bkv_Tx tx, int32_t durability);

/* Ends a transaction without storing anything. This is also how a read transaction ends. It always works,
   unless another thread is using the transaction: then the answer is `BKV_BUSY`. */
extern int32_t bkv_rollback(bkv_Tx tx);

/* Opens the table called `name`, which is UTF-8. Once for each transaction is enough, and there is nothing
   to close. */
extern int32_t bkv_open_table(bkv_Tx tx, const char *name, bkv_Table *table);

/* Creates a table. Its name has 1 to 255 bytes and is UTF-8. */
extern int32_t bkv_create_table(bkv_Tx tx, const char *name, bkv_Table *table);

/* Removes a table with everything in it. Calls with handles to it answer `BKV_INVALID_HANDLE` from then on. */
extern int32_t bkv_drop_table(bkv_Tx tx, const char *name);

/* ---- Entries ---- */

/* Copies the value of `key` into `buffer`, and its length into `value_len`. If the buffer is too small, only
   the length is set. So a call without a buffer, which is NULL with length 0, asks for the length. */
extern int32_t bkv_get(bkv_Table table, const uint8_t *key_ptr, size_t key_len, uint8_t *buffer_ptr,
                       size_t buffer_len, uint64_t *value_len);

/* Sets `key` to `value`, and replaces the value it had. Keys and values are any bytes, and may be empty. */
extern int32_t bkv_insert(bkv_Table table, const uint8_t *key_ptr, size_t key_len, const uint8_t *value_ptr,
                          size_t value_len);

/* Removes `key` and its value. Answers `BKV_NOT_FOUND` if it is not there. */
extern int32_t bkv_remove(bkv_Table table, const uint8_t *key_ptr, size_t key_len);

/* Removes every entry of a table, which is much faster than removing them one by one. */
extern int32_t bkv_clear(bkv_Table table);

/* ---- Ranges ---- */

/* For `bkv_range`: there is no end on this side. */
#define BKV_UNBOUNDED 0

/* The entry with this key belongs to the range, if there is one. */
#define BKV_INCLUDED 1

/* The entry with this key does not belong to the range. */
#define BKV_EXCLUDED 2

/* The entries from one key to another. The kind of each is `BKV_INCLUDED` or `BKV_EXCLUDED`, or
   `BKV_UNBOUNDED` where there is no key: pass NULL and 0 for it. */
extern int32_t bkv_range(bkv_Table table, int32_t from_kind, const uint8_t *from_ptr, size_t from_len,
                         int32_t to_kind, const uint8_t *to_ptr, size_t to_len, bkv_Range *range);

/* The entries whose keys start with `prefix`. If that is empty, these are all. */
extern int32_t bkv_prefix(bkv_Table table, const uint8_t *prefix_ptr, size_t prefix_len, bkv_Range *range);

/* Takes the first entry out of the range and copies it into the buffers, and its lengths into `key_len`
   and `value_len`. If a buffer is too small, only the lengths are set, and the next call answers the same
   entry. When no entry is left, the answer is `BKV_NOT_FOUND`.

   A write transaction may change between two calls. The range goes on with the entries there are then. */
extern int32_t bkv_next(bkv_Range range, uint8_t *key_buffer_ptr, size_t key_buffer_len, uint64_t *key_len,
                        uint8_t *value_buffer_ptr, size_t value_buffer_len, uint64_t *value_len);

/* Like `bkv_next`, with the last entry of the range. Calls of the two can be mixed. */
extern int32_t bkv_next_back(bkv_Range range, uint8_t *key_buffer_ptr, size_t key_buffer_len,
                             uint64_t *key_len, uint8_t *value_buffer_ptr, size_t value_buffer_len,
                             uint64_t *value_len);

/* Frees the memory of a range. It is freed with the transaction anyway, so this matters only where a long
   transaction has many ranges. */
extern int32_t bkv_close_range(bkv_Range range);

/* ---- What the functions answer ---- */

/* The call broke off. Most often a pointer was NULL or two buffers overlapped where that is not allowed,
   or a bool was neither 0 nor 1: then nothing was done. Otherwise memory ran out, or the library has a
   bug. `bkv_last_trap_msg` says more, but only until the next call. */
#define BKV_TRAPPED 0

/* Done. This is not 0, because 0 is what a call that broke off answers. */
#define BKV_OK 1

/* The table has no entry with this key, or the range has no more entries. */
#define BKV_NOT_FOUND 2

/* A buffer is too small. The lengths say what is needed, and nothing was copied. */
#define BKV_BUFFER_TOO_SMALL 3

/* What the handle stood for is closed or has ended, or the handle is of another kind. */
#define BKV_INVALID_HANDLE 4

/* Another call is using the handle just now, or was when it broke off. Nothing was done. */
#define BKV_BUSY 5

/* A read transaction cannot do this. It goes on. */
#define BKV_READ_ONLY 6

/* A number has no meaning here, or a path is not UTF-8. */
#define BKV_INVALID_ARGUMENT 7

/* There is no room for another handle. Up to 65,535 databases and transactions can be open at a time,
   if there is memory for them. */
#define BKV_TOO_MANY_HANDLES 8

/* A write transaction is open, and the call may not wait for it or would wait forever. */
#define BKV_WRITER_ACTIVE 9

/* The database is open already, here or in another process. */
#define BKV_LOCKED 10

/* There is no file at the path, and none may be created. */
#define BKV_NO_DATABASE 11

/* The file is not a BloodyKV database. */
#define BKV_NOT_A_DATABASE 12

/* The file was written by a version with another file format. */
#define BKV_UNSUPPORTED_FORMAT 13

/* The page size is not a power of two from 4096 to 65536. */
#define BKV_INVALID_PAGE_SIZE 14

/* The name of a table is empty, longer than 255 bytes or not UTF-8. */
#define BKV_INVALID_TABLE_NAME 15

/* No table has this name. */
#define BKV_TABLE_NOT_FOUND 16

/* There is a table with this name already. */
#define BKV_TABLE_EXISTS 17

/* The key is longer than the page size allows: 988 bytes for pages of 4096 bytes. */
#define BKV_KEY_TOO_LARGE 18

/* The value has 4 GiB or more. */
#define BKV_VALUE_TOO_LARGE 19

/* The file is damaged. A transaction that was changing something can only be rolled back. */
#define BKV_CORRUPT 20

/* The disk or the quota is full. The database goes on, but not the transaction: if it was not being
   committed, it can only be rolled back. */
#define BKV_DISK_FULL 21

/* The disk did not take what was written. The transaction is rolled back, and the database only
   reads until it is closed and opened again. */
#define BKV_SYNC_FAILED 22

/* The transaction is stored or it is not. Close the database, open it again and look: what it shows
   then is stored. */
#define BKV_COMMIT_UNKNOWN 23

/* The database only reads since an earlier failure. Close it and open it again. When closing answers
   this, deferred commits may be lost. */
#define BKV_POISONED 24

/* The operating system or the file system lacks something that the library needs. */
#define BKV_UNSUPPORTED 25

/* A short text for a status, for people to read. It is never NULL and never has to be freed. A
   negative status is an error number of the operating system, and `strerror(-status)` knows more. */
extern const char *bkv_message(int32_t status);

/* The version of the library, such as "0.1.0". It never has to be freed. */
extern const char *bkv_version(void);

/* Embedding runtime: a foreign thread registers its exit hook (its arena is adopted
   by its first allocation), and every refused call leaves a zero sentinel plus this
   thread's trap record. */
extern int32_t bkv_thread_enter(void);
extern void bkv_thread_leave(void);
extern int32_t bkv_last_trap_code(void);
extern const char *bkv_last_trap_msg(void);
extern int32_t bkv_cdylib_last_trap(void);

#ifdef __cplusplus
}
#endif

#endif /* BKV_BLOODYKV_H */
