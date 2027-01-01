//! Runs the workloads that benchmarks/README.md describes on other engines, with the same keys,
//! values, batch sizes and durability as the BloodyKV program, and prints the same JSON lines.

use std::ops::Bound;
use std::path::{Path, PathBuf};
use std::time::Instant;

type Res<T> = Result<T, Box<dyn std::error::Error + Send + Sync>>;
type Key = [u8; 16];
type Value = [u8; 100];

fn mix(i: u64) -> u64 {
    let mut z = i.wrapping_add(0x9e37_79b9_7f4a_7c15);
    z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    z ^ (z >> 31)
}

fn key_of(i: u64) -> Key {
    let mut k = [0; 16];
    k[..8].copy_from_slice(&mix(i).to_be_bytes());
    k[8..].copy_from_slice(&i.to_be_bytes());
    k
}

fn seq_key(i: u64) -> Key {
    let mut k = [0; 16];
    k[8..].copy_from_slice(&i.to_be_bytes());
    k
}

fn value_of(i: u64) -> Value {
    let mut v = [0; 100];
    for w in 0..12u64 {
        let at = w as usize * 8;
        v[at..at + 8].copy_from_slice(&mix(i + w).to_le_bytes());
    }
    v
}

/// One engine. Every write method is one transaction that is durable when it returns.
trait Engine: Sync {
    fn load(&self, table: &'static str, n: u64, random: bool) -> Res<()>;
    fn point_reads(&self, n: u64, reads: u64, seed: u64) -> Res<u64>;
    fn scan(&self) -> Res<(u64, u64)>;
    fn ranges(&self, n: u64, scans: u64) -> Res<()>;
    fn update(&self, n: u64, commit: u64, size: u64) -> Res<()>;
    fn remove_half(&self, n: u64) -> Res<()>;
}

mod on_redb {
    use super::*;
    use redb::{Database, ReadableDatabase, ReadableTable, TableDefinition};

    pub struct Redb(pub Database);
    type Def = TableDefinition<'static, &'static [u8], &'static [u8]>;
    const RANDOM: Def = TableDefinition::new("random");

    impl Engine for Redb {
        fn load(&self, table: &'static str, n: u64, random: bool) -> Res<()> {
            let tx = self.0.begin_write()?;
            {
                let mut t = tx.open_table(TableDefinition::<&[u8], &[u8]>::new(table))?;
                for i in 0..n {
                    let k = if random { key_of(i) } else { seq_key(i) };
                    t.insert(&k[..], &value_of(i)[..])?;
                }
            }
            tx.commit()?;
            Ok(())
        }
        fn point_reads(&self, n: u64, reads: u64, seed: u64) -> Res<u64> {
            let tx = self.0.begin_read()?;
            let t = tx.open_table(RANDOM)?;
            let mut found = 0;
            for i in 0..reads {
                if let Some(v) = t.get(&key_of(mix(seed + i) % n)[..])? {
                    found += v.value()[0] as u64 | 1;
                }
            }
            Ok(found)
        }
        fn scan(&self) -> Res<(u64, u64)> {
            let tx = self.0.begin_read()?;
            let t = tx.open_table(RANDOM)?;
            let (mut count, mut sum) = (0, 0);
            for e in t.iter()? {
                let (k, v) = e?;
                count += 1;
                sum += v.value()[0] as u64 + k.value()[0] as u64;
            }
            Ok((count, sum))
        }
        fn ranges(&self, n: u64, scans: u64) -> Res<()> {
            let tx = self.0.begin_read()?;
            let t = tx.open_table(RANDOM)?;
            for i in 0..scans {
                let k = key_of(mix(i) % n);
                for e in t.range(&k[..]..)?.take(10) {
                    std::hint::black_box(e?.1.value()[0]);
                }
            }
            Ok(())
        }
        fn update(&self, n: u64, commit: u64, size: u64) -> Res<()> {
            let tx = self.0.begin_write()?;
            {
                let mut t = tx.open_table(RANDOM)?;
                for j in 0..size {
                    let i = mix(commit * size + j);
                    t.insert(&key_of(i % n)[..], &value_of(i)[..])?;
                }
            }
            tx.commit()?;
            Ok(())
        }
        fn remove_half(&self, n: u64) -> Res<()> {
            let tx = self.0.begin_write()?;
            {
                let mut t = tx.open_table(RANDOM)?;
                for i in 0..n / 2 {
                    t.remove(&key_of(i * 2)[..])?;
                }
            }
            tx.commit()?;
            Ok(())
        }
    }
}

mod on_lmdb {
    use super::*;
    use heed::types::Bytes;
    use heed::{Database, Env, EnvOpenOptions};

    pub struct Lmdb(pub Env);

    pub fn open(path: &Path) -> Res<Lmdb> {
        std::fs::create_dir_all(path)?;
        let env = unsafe { EnvOpenOptions::new().map_size(32 << 30).max_dbs(4).max_readers(64).open(path)? };
        Ok(Lmdb(env))
    }

    impl Lmdb {
        fn table(&self, tx: &heed::RoTxn) -> Res<Database<Bytes, Bytes>> {
            Ok(self.0.open_database(tx, Some("random"))?.ok_or("no table")?)
        }
    }

    impl Engine for Lmdb {
        fn load(&self, table: &'static str, n: u64, random: bool) -> Res<()> {
            let mut tx = self.0.write_txn()?;
            let db: Database<Bytes, Bytes> = self.0.create_database(&mut tx, Some(table))?;
            for i in 0..n {
                let k = if random { key_of(i) } else { seq_key(i) };
                db.put(&mut tx, &k, &value_of(i))?;
            }
            tx.commit()?;
            Ok(())
        }
        fn point_reads(&self, n: u64, reads: u64, seed: u64) -> Res<u64> {
            let tx = self.0.read_txn()?;
            let db = self.table(&tx)?;
            let mut found = 0;
            for i in 0..reads {
                if let Some(v) = db.get(&tx, &key_of(mix(seed + i) % n))? {
                    found += v[0] as u64 | 1;
                }
            }
            Ok(found)
        }
        fn scan(&self) -> Res<(u64, u64)> {
            let tx = self.0.read_txn()?;
            let db = self.table(&tx)?;
            let (mut count, mut sum) = (0, 0);
            for e in db.iter(&tx)? {
                let (k, v) = e?;
                count += 1;
                sum += v[0] as u64 + k[0] as u64;
            }
            Ok((count, sum))
        }
        fn ranges(&self, n: u64, scans: u64) -> Res<()> {
            let tx = self.0.read_txn()?;
            let db = self.table(&tx)?;
            for i in 0..scans {
                let k = key_of(mix(i) % n);
                let r = (Bound::Included(&k[..]), Bound::Unbounded);
                for e in db.range(&tx, &r)?.take(10) {
                    std::hint::black_box(e?.1[0]);
                }
            }
            Ok(())
        }
        fn update(&self, n: u64, commit: u64, size: u64) -> Res<()> {
            let mut tx = self.0.write_txn()?;
            let db = self.table(&tx)?;
            for j in 0..size {
                let i = mix(commit * size + j);
                db.put(&mut tx, &key_of(i % n), &value_of(i))?;
            }
            tx.commit()?;
            Ok(())
        }
        fn remove_half(&self, n: u64) -> Res<()> {
            let mut tx = self.0.write_txn()?;
            let db = self.table(&tx)?;
            for i in 0..n / 2 {
                db.delete(&mut tx, &key_of(i * 2))?;
            }
            tx.commit()?;
            Ok(())
        }
    }
}

mod on_sqlite {
    use super::*;
    use rusqlite::{params, Connection, OptionalExtension, TransactionBehavior};

    /// A connection belongs to one thread, so each call opens its own; that is not timed per
    /// operation, since every call does many.
    pub struct Sqlite(pub PathBuf);

    impl Sqlite {
        fn connect(&self) -> Res<Connection> {
            let c = Connection::open(&self.0)?;
            c.pragma_update(None, "journal_mode", "WAL")?;
            c.pragma_update(None, "synchronous", "FULL")?;
            c.pragma_update(None, "cache_size", -65536)?;
            c.pragma_update(None, "mmap_size", 32i64 << 30)?;
            // For several writers, which otherwise fail instead of waiting for each other.
            c.busy_timeout(std::time::Duration::from_secs(60))?;
            Ok(c)
        }
    }

    thread_local! { static WRITER: std::cell::RefCell<Option<Connection>> = const { std::cell::RefCell::new(None) }; }

    impl Sqlite {
        fn with_writer<T>(&self, f: impl FnOnce(&mut Connection) -> Res<T>) -> Res<T> {
            WRITER.with(|w| {
                let mut w = w.borrow_mut();
                if w.is_none() {
                    *w = Some(self.connect()?);
                }
                f(w.as_mut().unwrap())
            })
        }
    }

    impl Engine for Sqlite {
        fn load(&self, table: &'static str, n: u64, random: bool) -> Res<()> {
            self.with_writer(|c| {
                c.execute_batch(&format!("CREATE TABLE {table}(k BLOB PRIMARY KEY, v BLOB NOT NULL) WITHOUT ROWID"))?;
                let tx = c.transaction()?;
                {
                    let mut s = tx.prepare(&format!("INSERT OR REPLACE INTO {table} VALUES (?1, ?2)"))?;
                    for i in 0..n {
                        let k = if random { key_of(i) } else { seq_key(i) };
                        s.execute(params![&k[..], &value_of(i)[..]])?;
                    }
                }
                tx.commit()?;
                Ok(())
            })
        }
        fn point_reads(&self, n: u64, reads: u64, seed: u64) -> Res<u64> {
            let c = self.connect()?;
            c.execute_batch("BEGIN")?;
            let mut s = c.prepare("SELECT v FROM random WHERE k = ?1")?;
            let mut found = 0;
            for i in 0..reads {
                let v: Option<u64> = s
                    .query_row(params![&key_of(mix(seed + i) % n)[..]], |r| Ok(r.get_ref(0)?.as_blob().unwrap()[0] as u64))
                    .optional()?;
                if let Some(b) = v {
                    found += b | 1;
                }
            }
            Ok(found)
        }
        fn scan(&self) -> Res<(u64, u64)> {
            let c = self.connect()?;
            let mut s = c.prepare("SELECT k, v FROM random ORDER BY k")?;
            let mut rows = s.query([])?;
            let (mut count, mut sum) = (0, 0);
            while let Some(r) = rows.next()? {
                count += 1;
                sum += r.get_ref(1)?.as_blob()?[0] as u64 + r.get_ref(0)?.as_blob()?[0] as u64;
            }
            Ok((count, sum))
        }
        fn ranges(&self, n: u64, scans: u64) -> Res<()> {
            let c = self.connect()?;
            c.execute_batch("BEGIN")?;
            let mut s = c.prepare("SELECT k, v FROM random WHERE k >= ?1 ORDER BY k LIMIT 10")?;
            for i in 0..scans {
                let mut rows = s.query(params![&key_of(mix(i) % n)[..]])?;
                while let Some(r) = rows.next()? {
                    std::hint::black_box(r.get_ref(1)?.as_blob()?[0]);
                }
            }
            Ok(())
        }
        fn update(&self, n: u64, commit: u64, size: u64) -> Res<()> {
            self.with_writer(|c| {
                let tx = c.transaction_with_behavior(TransactionBehavior::Immediate)?;
                {
                    let mut s = tx.prepare_cached("INSERT OR REPLACE INTO random VALUES (?1, ?2)")?;
                    for j in 0..size {
                        let i = mix(commit * size + j);
                        s.execute(params![&key_of(i % n)[..], &value_of(i)[..]])?;
                    }
                }
                tx.commit()?;
                Ok(())
            })
        }
        fn remove_half(&self, n: u64) -> Res<()> {
            self.with_writer(|c| {
                let tx = c.transaction()?;
                {
                    let mut s = tx.prepare("DELETE FROM random WHERE k = ?1")?;
                    for i in 0..n / 2 {
                        s.execute(params![&key_of(i * 2)[..]])?;
                    }
                }
                tx.commit()?;
                Ok(())
            })
        }
    }
}

mod on_surrealkv {
    use super::*;
    use surrealkv::{Durability, LSMIterator, Mode, Options, Tree, TreeBuilder};
    use tokio::runtime::Runtime;

    /// A tree has no tables, so the first byte of a key says which one it belongs to. The tree does its
    /// commits, flushes and compactions on the threads of the runtime.
    pub struct Surreal {
        tree: Tree,
        runtime: Runtime,
    }
    const RANDOM: u8 = b'r';

    fn in_table(table: u8, key: Key) -> [u8; 17] {
        let mut k = [table; 17];
        k[1..].copy_from_slice(&key);
        k
    }

    pub fn open(path: &Path) -> Res<Surreal> {
        let runtime = tokio::runtime::Builder::new_multi_thread().enable_all().build()?;
        // As it comes, it caches 32 MiB, which is less than the data, and reads are five times slower. Room
        // written ahead in the log is meant for commits that are synced, and makes those faster.
        let options = Options::new().with_block_cache_capacity(1 << 30).with_wal_preallocation(true);
        let tree = {
            let _inside = runtime.enter();
            TreeBuilder::with_options(options).with_path(path.to_path_buf()).build()?
        };
        Ok(Surreal { tree, runtime })
    }

    impl Surreal {
        pub fn close(self) -> Res<()> {
            Ok(self.runtime.block_on(self.tree.close())?)
        }
        fn write(&self, fill: impl FnOnce(&mut surrealkv::Transaction) -> surrealkv::Result<()>) -> Res<()> {
            let mut tx = self.tree.begin_with_mode(Mode::WriteOnly)?.with_durability(Durability::Immediate);
            fill(&mut tx)?;
            Ok(self.runtime.block_on(tx.commit())?)
        }
    }

    impl Engine for Surreal {
        fn load(&self, table: &'static str, n: u64, random: bool) -> Res<()> {
            self.write(|tx| {
                for i in 0..n {
                    let k = if random { key_of(i) } else { seq_key(i) };
                    tx.set(&in_table(table.as_bytes()[0], k)[..], &value_of(i)[..])?;
                }
                Ok(())
            })
        }
        fn point_reads(&self, n: u64, reads: u64, seed: u64) -> Res<u64> {
            let tx = self.tree.begin_with_mode(Mode::ReadOnly)?;
            let mut found = 0;
            for i in 0..reads {
                let k = in_table(RANDOM, key_of(mix(seed + i) % n));
                found += tx.get_with(&k[..], |v| v.map_or(0, |v| v[0] as u64 | 1))?;
            }
            Ok(found)
        }
        fn scan(&self) -> Res<(u64, u64)> {
            let tx = self.tree.begin_with_mode(Mode::ReadOnly)?;
            let mut all = tx.range(&[RANDOM][..], &[RANDOM + 1][..])?;
            let (mut count, mut sum) = (0, 0);
            all.seek_first()?;
            while all.valid() {
                count += 1;
                sum += all.value_ref()?[0] as u64 + all.key().user_key()[1] as u64;
                all.next()?;
            }
            Ok((count, sum))
        }
        fn ranges(&self, n: u64, scans: u64) -> Res<()> {
            let tx = self.tree.begin_with_mode(Mode::ReadOnly)?;
            for i in 0..scans {
                let k = in_table(RANDOM, key_of(mix(i) % n));
                let mut some = tx.range(&k[..], &[RANDOM + 1][..])?;
                some.seek_first()?;
                for _ in 0..10 {
                    if !some.valid() {
                        break;
                    }
                    std::hint::black_box(some.value_ref()?[0]);
                    some.next()?;
                }
            }
            Ok(())
        }
        fn update(&self, n: u64, commit: u64, size: u64) -> Res<()> {
            self.write(|tx| {
                for j in 0..size {
                    let i = mix(commit * size + j);
                    tx.set(&in_table(RANDOM, key_of(i % n))[..], &value_of(i)[..])?;
                }
                Ok(())
            })
        }
        fn remove_half(&self, n: u64) -> Res<()> {
            self.write(|tx| {
                for i in 0..n / 2 {
                    tx.delete(&in_table(RANDOM, key_of(i * 2))[..])?;
                }
                Ok(())
            })
        }
    }
}

fn proc_field(path: &str, name: &str) -> u64 {
    let text = std::fs::read_to_string(path).unwrap_or_default();
    let line = text.lines().find(|l| l.starts_with(name)).unwrap_or("");
    line.chars().filter(char::is_ascii_digit).collect::<String>().parse().unwrap_or(0)
}

fn written() -> u64 {
    proc_field("/proc/self/io", "wchar")
}

fn size_of(path: &Path) -> u64 {
    match std::fs::metadata(path) {
        Ok(m) if m.is_dir() => std::fs::read_dir(path).unwrap().map(|e| size_of(&e.unwrap().path())).sum(),
        Ok(m) => m.len(),
        Err(_) => 0,
    }
}

struct Out(&'static str);

impl Out {
    fn note(&self, name: &str, ops: u64, ns: u128, mut lat: Vec<u64>, extra: &str) {
        let mut line = format!(r#"{{"engine":"{}","workload":"{name}","ops":{ops},"ns":{ns}"#, self.0);
        if !lat.is_empty() {
            lat.sort_unstable();
            let n = lat.len();
            line += &format!(r#","p50_ns":{},"p95_ns":{},"p99_ns":{}"#, lat[n / 2], lat[n * 95 / 100], lat[n * 99 / 100]);
        }
        println!("{line}{extra}}}");
    }
}

fn run(e: &dyn Engine, out: &Out, n: u64, commits: u64) -> Res<()> {
    let t = Instant::now();
    e.load("sequential", n, false)?;
    out.note("insert sequential, one transaction", n, t.elapsed().as_nanos(), vec![], "");

    let (w, t) = (written(), Instant::now());
    e.load("random", n, true)?;
    let ns = t.elapsed().as_nanos();
    out.note("insert random, one transaction", n, ns, vec![], &format!(r#","bytes_written":{}"#, written() - w));

    let t = Instant::now();
    let found = e.point_reads(n, n, 7)?;
    out.note("read random, 1 thread", n, t.elapsed().as_nanos(), vec![], &format!(r#","check":{}"#, (found > 0) as u8));

    for threads in [2u64, 4, 8] {
        let t = Instant::now();
        let ok = std::thread::scope(|s| {
            let all: Vec<_> = (0..threads).map(|i| s.spawn(move || e.point_reads(n, n, 1000 * (i + 1)))).collect();
            all.into_iter().all(|h| matches!(h.join(), Ok(Ok(f)) if f > 0))
        });
        out.note(&format!("read random, {threads} threads"), n * threads, t.elapsed().as_nanos(), vec![], &format!(r#","check":{}"#, ok as u8));
    }

    let t = Instant::now();
    let (count, sum) = e.scan()?;
    out.note("scan everything in order", count, t.elapsed().as_nanos(), vec![], &format!(r#","check":{}"#, (sum > 0) as u8));

    let t = Instant::now();
    e.ranges(n, n / 20)?;
    out.note("range of 10 from a random key", n / 20, t.elapsed().as_nanos(), vec![], "");

    for (size, rounds) in [(1, commits), (100, commits / 2)] {
        let (w, t) = (written(), Instant::now());
        let mut lat = Vec::with_capacity(rounds as usize);
        for c in 0..rounds {
            let s = Instant::now();
            e.update(n, c, size)?;
            lat.push(s.elapsed().as_nanos() as u64);
        }
        let ns = t.elapsed().as_nanos();
        out.note(&format!("update {size} per durable commit"), rounds * size, ns, lat, &format!(r#","bytes_written":{}"#, written() - w));
    }

    // Where there is one writer at a time, the threads wait for each other. Otherwise they may share flushes.
    let (threads, each) = (8u64, commits / 2);
    let t = Instant::now();
    let ok = std::thread::scope(|s| {
        let all: Vec<_> = (1..=threads)
            .map(|i| s.spawn(move || (0..each).try_for_each(|c| e.update(n, (i << 32) + c, 1))))
            .collect();
        all.into_iter().all(|h| matches!(h.join(), Ok(Ok(()))))
    });
    let ns = t.elapsed().as_nanos();
    out.note(&format!("update 1 per durable commit, {threads} threads"), threads * each, ns, vec![], &format!(r#","check":{}"#, ok as u8));

    let t = Instant::now();
    e.remove_half(n)?;
    out.note("remove half, one transaction", n / 2, t.elapsed().as_nanos(), vec![], "");
    Ok(())
}

fn main() -> Res<()> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 3 {
        eprintln!("usage: rivals redb|lmdb|sqlite|surrealkv DIR [ENTRIES] [COMMITS]");
        std::process::exit(2);
    }
    let dir = Path::new(&args[2]);
    let n = args.get(3).map_or(1_000_000, |a| a.parse().unwrap());
    let commits = args.get(4).map_or(1000, |a| a.parse().unwrap());
    let (path, name): (PathBuf, &'static str) = match args[1].as_str() {
        "redb" => (dir.join("bench.redb"), "redb"),
        "lmdb" => (dir.join("lmdb"), "lmdb"),
        "sqlite" => (dir.join("bench.sqlite"), "sqlite"),
        "surrealkv" => (dir.join("surrealkv"), "surrealkv"),
        other => return Err(format!("no engine called {other}").into()),
    };
    let out = Out(name);
    // Closing again is not part of the time.
    let reopen = match name {
        "redb" => {
            let db = on_redb::Redb(redb::Database::create(&path)?);
            run(&db, &out, n, commits)?;
            drop(db);
            let t = Instant::now();
            let _db = redb::Database::open(&path)?;
            t.elapsed()
        }
        "lmdb" => {
            let db = on_lmdb::open(&path)?;
            run(&db, &out, n, commits)?;
            db.0.prepare_for_closing().wait();
            let t = Instant::now();
            let _db = on_lmdb::open(&path)?;
            t.elapsed()
        }
        "surrealkv" => {
            let db = on_surrealkv::open(&path)?;
            run(&db, &out, n, commits)?;
            db.close()?;
            let t = Instant::now();
            let db = on_surrealkv::open(&path)?;
            let took = t.elapsed();
            db.close()?;
            took
        }
        _ => {
            let db = on_sqlite::Sqlite(path.clone());
            run(&db, &out, n, commits)?;
            let t = Instant::now();
            // The file is only read with the first query.
            let db = rusqlite::Connection::open(&path)?;
            db.query_row("SELECT count(*) FROM sqlite_schema", [], |r| r.get::<_, i64>(0))?;
            t.elapsed()
        }
    };
    let rss = proc_field("/proc/self/status", "VmHWM");
    let extra = format!(r#","file_bytes":{},"peak_rss_kib":{rss},"bytes_in_all":{}"#, size_of(&path), written());
    out.note("reopen", 1, reopen.as_nanos(), vec![], &extra);
    Ok(())
}
