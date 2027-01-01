# The C interface

A small library for programs in C, and for every language that can call C. It opens databases, runs
transactions, and reads, changes and walks over entries. What each function does is in the comments of the
header, [`bloodykv.h`](../bindings/c/bloodykv.h). This page is about what they have in common. What snapshots,
deferred commits and the like are, the [guide](guide.md) explains.

- [Building it](#building-it)
- [A complete program](#a-complete-program)
- [What belongs to whom](#what-belongs-to-whom)
- [Buffers](#buffers)
- [What the functions answer](#what-the-functions-answer)
- [Threads](#threads)
- [Good to know](#good-to-know)

## Building it

Every [release](releases.md#what-is-in-a-release) has the header and both kinds of library ready to use. To build
them, take Blood 0.0.30, and Clang 16 or newer:

```sh
blood build bloodykv_c --emit staticlib --rt-prefix bkv -o libbloodykv.a
cc -I bindings/c -o example example.c libbloodykv.a -pthread
```

For a shared library, use `--emit cdylib -o libbloodykv.so`, or `.dylib` on macOS. The header needs
`--rt-prefix bkv` in either case. On x86-64, the library is for processors with AVX2, unless `BLOOD_CPU=generic`
is set while it is built.

The shared library has no version in its name, and until 1.0 a minor release may change the interface. So give a
program a library of its own, rather than one that others replace.

## A complete program

```c
#include "bloodykv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYTES(text) (const uint8_t *)(text), strlen(text)

/* Ends the program if a call did not go well. A crash would do no harm to the database, and neither
   does this. */
static void need(const char *what, int32_t status) {
    if (status == BKV_OK) return;
    /* This comes first and alone, because every other call replaces it, and bkv_message is one. */
    if (status == BKV_TRAPPED) fprintf(stderr, "%s\n", bkv_last_trap_msg());
    fprintf(stderr, "%s: %s\n", what, bkv_message(status));
    if (status < 0) fprintf(stderr, "%s\n", strerror(-status));
    exit(1);
}

/* Stores both users, or neither. */
static int32_t add_users(bkv_Db db) {
    bkv_Tx tx;
    bkv_Table users;
    int32_t status = bkv_begin_write(db, true, &tx);
    if (status != BKV_OK) return status;
    status = bkv_open_table(tx, "users", &users);
    if (status == BKV_TABLE_NOT_FOUND) status = bkv_create_table(tx, "users", &users);
    if (status == BKV_OK) status = bkv_insert(users, BYTES("user:1"), BYTES("Alice"));
    if (status == BKV_OK) status = bkv_insert(users, BYTES("user:2"), BYTES("Bob"));
    if (status == BKV_OK) return bkv_commit(tx, BKV_IMMEDIATE);
    bkv_rollback(tx);
    return status;
}

/* The value of `key` as a string to be freed, or NULL if there is none. */
static char *find(bkv_Table table, const char *key) {
    uint64_t len;
    int32_t status = bkv_get(table, BYTES(key), NULL, 0, &len);
    if (status == BKV_NOT_FOUND) return NULL;
    char *value = calloc(len + 1, 1);
    if (!value) abort();
    if (status == BKV_BUFFER_TOO_SMALL) status = bkv_get(table, BYTES(key), (uint8_t *)value, len, &len);
    need("get", status);
    return value;
}

/* Reads a snapshot: nobody can change what it sees. */
static void print_users(bkv_Db db) {
    bkv_Tx tx;
    bkv_Table users;
    bkv_Range all;
    need("begin", bkv_begin_read(db, &tx));
    need("open table", bkv_open_table(tx, "users", &users));
    need("prefix", bkv_prefix(users, BYTES("user:"), &all));

    uint8_t key[988], value[100];
    uint64_t key_len, value_len;
    int32_t status;
    while ((status = bkv_next(all, key, sizeof key, &key_len, value, sizeof value, &value_len)) == BKV_OK) {
        printf("%.*s is %.*s\n", (int)key_len, (char *)key, (int)value_len, (char *)value);
    }
    if (status != BKV_NOT_FOUND) need("next", status);

    char *name = find(users, "user:2");
    printf("found %s\n", name ? name : "nobody");
    free(name);
    need("end", bkv_rollback(tx));
}

int main(void) {
    bkv_Options usual = {0};
    bkv_Db db;
    need("open", bkv_open("app.bkv", usual, &db));
    need("add users", add_users(db));
    print_users(db);
    need("close", bkv_close(db));
}
```

It prints:

```text
user:1 is Alice
user:2 is Bob
found Bob
```

## What belongs to whom

| | Comes from | Ends with |
|---|---|---|
| `bkv_Db` | `bkv_open` | `bkv_close` |
| `bkv_Tx` | `bkv_begin_read`, `bkv_begin_write` | `bkv_commit`, `bkv_rollback` |
| `bkv_Table` | `bkv_open_table`, `bkv_create_table` | its transaction |
| `bkv_Range` | `bkv_range`, `bkv_prefix` | its transaction, or `bkv_close_range` |

So databases and transactions have to be ended, each of them once, and the rest takes care of itself.

- **Handles are numbers, not addresses.** They can be copied, and every copy is the same handle. A handle that
  has ended, or one of another kind, does no harm: the call answers `BKV_INVALID_HANDLE`. It never leads to
  something that was opened later. All zeros is no handle. So ending a transaction once more, to be sure, is fine.
- **A transaction ends with `bkv_commit`, even if that fails.** Only `BKV_BUSY`, `BKV_READ_ONLY` and
  `BKV_INVALID_ARGUMENT` mean that nothing was done and it goes on. `bkv_rollback` ends it without storing
  anything, which is also how a read transaction ends. It answers `BKV_BUSY` as well if another thread is in a call
  with the transaction, and then has to be called again.
- **A database does not close while a write transaction is open.** `bkv_close` then answers `BKV_WRITER_ACTIVE`,
  and does nothing. Read transactions do not stop it, and may go on. But the file stays open and locked until the
  last of them ends, and cannot be opened again before that.
- **If `bkv_close` fails for another reason, the database is closed nevertheless**, and deferred commits may be
  lost. A program that makes any should call `bkv_sync` first, which can be tried again.
- **Everything you pass in stays yours.** The library copies what it needs of paths, names, keys and values before
  a call returns, and keeps no pointers.
- **Everything that comes out is a copy**, in your own buffers. Only texts belong to the library, and must not be
  freed. Those of `bkv_message` and `bkv_version` are always there, and that of `bkv_last_trap_msg` until the next
  call in the same thread.

## Buffers

A pointer to bytes comes with a length, and may be NULL if the length is 0. Results go into a buffer with its
size, and the length of the result into a variable of its own. If a buffer is too small, the answer is
`BKV_BUFFER_TOO_SMALL`. Nothing has been copied then, and the variable says how much room it takes. `find`, in the
program above, reads values of any length like this. Nobody can change the value between its two calls, because
they are in one transaction.

`bkv_next` and `bkv_next_back` do the same for a key and a value, and stay at an entry until it fits. A key has at
most 988 bytes, or 16,348 with the largest pages.

Buffers and variables for results must not overlap each other, nor what is passed in.

## What the functions answer

**Compare with `BKV_OK`, which is 1.** Every function that can fail answers a status, and 0 is `BKV_TRAPPED`: the
call broke off before it could say anything. So neither `if (status)` nor `if (!status)` tells success from
failure.

`bkv_message` has a text for each status. Negative ones are error numbers of the operating system: -13 is
`EACCES`, and `strerror(-status)` explains it. What matters is how to go on:

| Status | The transaction | The database |
|---|---|---|
| `BKV_NOT_FOUND`, `BKV_BUFFER_TOO_SMALL`, a mistake such as `BKV_KEY_TOO_LARGE` | goes on | as before |
| `BKV_BUSY` | goes on, and nothing was done | as before |
| `BKV_CORRUPT` while reading | goes on, and other tables may be fine | as before |
| `BKV_CORRUPT`, `BKV_DISK_FULL`, `BKV_UNSUPPORTED` or a negative status, while changing something | can only be ended: every other call gives the same answer | as before |
| the same from `bkv_commit` | rolled back | as before |
| `BKV_SYNC_FAILED` | rolled back | only reads, until it is closed and opened again |
| `BKV_COMMIT_UNKNOWN` | stored or not: opening the database again tells | only reads, until then |
| `BKV_POISONED` | could not begin | only reads, since an earlier failure such as the last two |

If `bkv_sync` or `bkv_close` gives one of the last three answers, it is about the deferred commits. They are lost
after `BKV_SYNC_FAILED`, and may be lost after the other two.

`BKV_TRAPPED` has one of two reasons. Most often a pointer was NULL or two buffers overlapped, or a `bool` was
neither 0 nor 1, as in a `bkv_Options` that was never set. Such a call has not even begun, and everything goes on.
Otherwise memory ran out, or the library has a bug. Then whatever the call was using stays in use:

- Calls with that transaction answer `BKV_BUSY` from then on, and the file stays open and locked until the program
  ends.
- If it is the write transaction, nobody can write to the database any more, and a thread that waits for the
  transaction waits forever.
- If it was being committed, it may be stored or not. Opening the database again tells.

So end the program. The file is as safe as after any other crash.

`bkv_last_trap_msg` says what happened, and `bkv_last_trap_code` is not 0 even where there is no text. Ask them
right after the call, and in the same thread: every other call replaces the answer, `bkv_message` included.

## Threads

- **A database can be used by any number of threads at a time.** One handle is enough for all of them.
- **A transaction can be used by any thread, but only by one at a time**, together with its tables and ranges. If
  two calls meet, one of them answers `BKV_BUSY` and does nothing. Threads that want to read at the same time
  begin a transaction each.
- **There is one write transaction at a time.** `bkv_begin_write` waits for the one that is open, or answers
  `BKV_WRITER_ACTIVE` if `wait` is false. `bkv_sync` waits as well. Nothing else does.
- **A thread does not wait for itself.** If it was the last one to use the open write transaction, both answer
  `BKV_WRITER_ACTIVE` at once. So a transaction can be handed to another thread, and belongs to that one as soon
  as it is used there. Before that, the thread it was handed to would wait for it forever.
- **Nothing has to be set up for a thread.** The library keeps a little memory for each one that calls it, and
  frees it when the thread ends, or with `bkv_thread_leave`. A stack of 256 KiB is enough.
- **Do not cancel a thread** with `pthread_cancel` while it may be in a call. That is like a call that breaks off.

## Good to know

- **Do not use a database in a child process after `fork`**, not even to close it. The lock on the file goes along
  to the child, so it does not keep the two apart, and they would destroy the database. Open it in the child
  instead, once the parent has closed it.
- **Reading is slower than in Blood**, because handles are checked and results are copied. With a million small
  entries in memory, `bkv_get` took up to half as long again as the engine's own lookup. A step of a range took
  about seven times as long, because it looks for its place again each time.
- **Long transactions** should close their ranges with `bkv_close_range`, and open each table only once. Both take
  memory until the transaction ends.
- **What is missing here**: savepoints, statistics, verification and compact copies. The command-line tool has the
  last three: see the [README](../README.md#looking-into-a-file).
