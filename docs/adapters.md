# Database Adapters

ActiveRecord supports four databases. SQLite is built by default; the others require CMake flags and their respective client libraries.

---

## Enabling Adapters

| Adapter | CMake Flag | Default |
|---------|-----------|---------|
| SQLite | `-DAR_SQLITE=ON` | On |
| MySQL | `-DAR_MYSQL=ON` | Off |
| PostgreSQL | `-DAR_POSTGRES=ON` | Off |
| MS-SQL Server | `-DAR_MSSQL=ON` | Off |

```bash
cmake -B build -DAR_BUILD_TESTS=ON -DAR_MYSQL=ON -DAR_POSTGRES=ON
```

---

## SQLite

Embedded database, no server needed. Good for testing, prototyping, and single-user applications.

### Setup

```cpp
#include <activerecord/adapters/sqlite_adapter.h>

// In-memory database (lost when connection closes)
auto memory = std::make_shared<ar::sqlite_adapter>(":memory:");

// File-based database
auto file = std::make_shared<ar::sqlite_adapter>("/path/to/myapp.db");

ar::config::instance().set_connections({{"default", file}}, "default");
```

### Via URL

```
sqlite://:memory:
sqlite://myapp.db
sqlite://unix(/absolute/path/to/file.db)
sqlite://windows(c*/path/to/file.db)
```

### Notes

- Requires SQLite 3.35 (March 2021) or later; vcpkg installs a newer one.
- Stores datetime values as INTEGER (Unix timestamps).
- Empty inserts use `DEFAULT VALUES`.
- No username/password — authentication parameters are ignored.
- SQLite does not enforce declared column types: the `TEXT` column created for `.limit(n)` accepts longer strings, and `NUMERIC(p,s)` (from `.decimal(p, s)`) neither rounds to the scale nor stores exact decimals.
- SQLite does not always parse floating-point numbers in SQL text exactly: a column `DEFAULT` with an extreme exponent (e.g. `1e-300`) can be stored one unit in the last place off. Values written through the library are bound, not written as text, and keep full precision.
- Foreign keys are not enforced unless you turn them on: `adapter->foreign_keys(true)`, or `?foreign_keys=on` in the URL. It runs `PRAGMA foreign_keys = ON` and checks that it took effect. Inside a transaction SQLite ignores the PRAGMA, so trying to change the setting there throws. `enforces_foreign_keys()` reports the current setting.

#### Keys of new rows on SQLite

A model's INSERT ends with ``RETURNING `id` `` (its primary key name), so the record gets the key of its own row: an integer, a double or the exact text, as SQLite stores it. This also works for keys that are not the rowid, such as `TEXT PRIMARY KEY DEFAULT (...)`, `INT PRIMARY KEY` and tables `WITHOUT ROWID`.

- **`save()` throws if no usable key comes back.** The row may already be stored, so do not simply repeat the save; the record counts as persisted but has no key, so discard it. `after_create` and `after_save` do not run. This happens with:
  - `id INT PRIMARY KEY` (or another type) without a default: SQLite stores a NULL key. Declare it `INTEGER PRIMARY KEY`, which SQLite fills in.
  - a trigger that ignores the row (`RAISE(IGNORE)`), a view with an `INSTEAD OF` trigger, and virtual tables such as FTS5.
  - a BLOB key, a text key with a NUL byte, and the integer key -1, which is what virtual tables report.
- A model without a primary key name (`model("notes", "")`) or raw SQL works in these cases, but then nothing tells you that a trigger ignored the row.
- **The key column must exist** under the model's primary key name.
- **Triggers:** the record does not notice an `AFTER INSERT` trigger that changes the key, or deletes or replaces the row.
- **Raw SQL:** `insert_id()` returns the rowid, which is the key only for an `INTEGER PRIMARY KEY`. For other keys use `RETURNING`. A statement that writes is finished when `query()` returns, and the rows of its `RETURNING` clause stay in memory until the statement runs again or is destroyed. Call `fetch()` before you read each row. Errors come from:
  - `query()`: running the statement, and outside a transaction also its commit. Usually nothing was stored, but not always: `INSERT OR FAIL` keeps the rows before the one that failed. Check before you repeat the write.
  - `fetch()` and `returned_key()`: the statement ran, but its rows could not be copied (out of memory). The change is made, so do not repeat it.
  - `get_attributes()`: a value could not be converted, such as text that is no date. The change is made here too.
  - `commit()`: inside a transaction, a deferred foreign key.

---

## MySQL

### Setup

```cpp
#include <activerecord/adapters/mysql_adapter.h>

auto conn = std::make_shared<ar::mysql_adapter>(
    "localhost",  // host
    "root",       // user
    "password",   // password
    "mydb",       // database
    3306          // port (default)
);

ar::config::instance().set_connections({{"default", conn}}, "default");
```

### Via URL

```
mysql://root:password@localhost:3306/mydb
mysql://root:password@localhost/mydb
```

### Notes

- Requires `libmysqlclient`.
- Empty inserts use `() VALUES()` (MySQL syntax).
- The connection uses `utf8mb4`; the `charset` URL parameter has no effect.
- Tables created by the library use `ENGINE=InnoDB`. Before generating SQL, the library checks MySQL's limits for the server defaults (`utf8mb4`, `ROW_FORMAT=DYNAMIC`, 16 KB pages): `VARCHAR` up to 16383 characters, at most 768 when indexed or unique, no index on `TEXT`, `DECIMAL` scale up to 30, and an estimated row size of at most 65535 bytes. InnoDB can still reject a table for its in-page limit, and on other server settings the limits differ; the server's error then comes through.

---

## PostgreSQL

### Setup

```cpp
#include <activerecord/adapters/postgres_adapter.h>

auto conn = std::make_shared<ar::postgres_adapter>(
    "localhost",  // host
    "postgres",   // user
    "password",   // password
    "mydb",       // database
    5432          // port (default)
);

ar::config::instance().set_connections({{"default", conn}}, "default");
```

### Via URL

```
postgres://postgres:password@localhost:5432/mydb
postgres://user:password@localhost/mydb
```

### Notes

- Requires `libpq`.
- **Bools** are sent as `1` or `0`, which boolean, integer and numeric columns accept. In a text column that holds `t` and `f`, save and search with the strings `"t"` and `"f"`.
- **The key of a new row:** a model's INSERT ends with `RETURNING "id"` (its primary key name), so the record gets the key of its own row, also when a trigger inserts into other tables. See [Keys of new rows](#keys-of-new-rows).

#### Keys of new rows

| Key type | The record holds |
|---|---|
| `SMALLINT`, `INTEGER`, `BIGINT` | an integer |
| `NUMERIC` | an integer if the value is whole and fits in 64 bits, otherwise its exact text |
| `UUID`, `TEXT`, `VARCHAR`, `CHAR` | its text |
| `DATE`, `TIMESTAMP`, `TIMESTAMPTZ` | its exact text, if the session's `DateStyle` is ISO (the default) |
| anything else, such as `REAL`, `DOUBLE PRECISION`, enums, arrays and `CITEXT` | nothing: `save()` throws after the INSERT |

This is what `save()` stores. A later SELECT reads the column as usual, for example `NUMERIC` as a `double`. A domain counts as its base type. The record does not notice a trigger that changes the key after the INSERT, and text keys assume that the connection keeps its client encoding, UTF-8.

- **The user needs SELECT on the key column,** not only INSERT on the table. Without it the INSERT fails with "permission denied" and nothing is stored. Run `GRANT SELECT (id) ON posts TO app_user`, use a model without a primary key name (`model("posts", "")`), or insert with raw SQL. There is no setting to turn `RETURNING` off. A row-level security policy must also let the user see the new row.
- **`save()` throws if no key comes back,** for example because a `BEFORE INSERT` trigger returned NULL. Old-style partitioning, where a trigger puts the row in a child table, does this. **The row may already be stored, so do not simply repeat the save:** that can store it twice. Look for the row first. The record counts as persisted but has no key, so it cannot be saved or destroyed. Discard it: the key member of a typed model may still show the value it had before the save. `after_create` and `after_save` do not run. Inside an `ar::transaction` the exception normally rolls the row back. Use declarative partitioning, which works, or raw SQL.
- **A key type that is refused** (the last row of the table, or a date key with another `DateStyle`) makes `save()` throw in the same way. The row is stored, unless its transaction is rolled back. Use a model without a primary key name, or raw SQL.
- **The key column must exist** under the model's primary key name.
- **Views:** automatically updatable views work. A view with a rewrite rule needs a `RETURNING` list in the rule; otherwise PostgreSQL rejects the INSERT before storing anything.
- **Raw SQL:** write `INSERT ... RETURNING id` and read the row. The adapter's `insert_id()` returns `LASTVAL()`, the last value the session took from *any* sequence, which can belong to another table. If the session has not used a sequence it returns 0, and inside a transaction the failed query aborts the transaction.

---

## MS-SQL Server

Three connection styles are available.

### Setup via Server/Database

```cpp
#include <activerecord/adapters/mssql_adapter.h>

auto conn = std::make_shared<ar::mssql_adapter>(
    "localhost",  // server
    "mydb",       // database
    "sa",         // user
    "password",   // password
    1433          // port (default)
);
```

### Setup via Connection String

```cpp
auto conn = std::make_shared<ar::mssql_adapter>(
    "DRIVER={ODBC Driver 17 for SQL Server};"
    "SERVER=localhost;"
    "DATABASE=mydb;"
    "UID=sa;"
    "PWD=password;"
);
```

### Setup via DSN

```cpp
auto conn = std::make_shared<ar::mssql_adapter>("MyDSN", "sa", "password");
```

### Via URL

```
mssql://sa:password@localhost:1433/mydb
```

### Notes

- Uses ODBC.
- If the id of a new row cannot be read, `query()` succeeds, because the row is stored, and `insert_id()` throws, each time until the next INSERT is tried, also if that one fails. `save()` then throws and says that the row may already be stored. An INSERT refused because the transaction was lost changes nothing here.
- Pagination uses `OFFSET ... ROWS FETCH NEXT ... ROWS ONLY` syntax (requires ORDER BY). A query with a limit or offset and no `order()` gets `ORDER BY (SELECT 0)`, or `ORDER BY 1` with `distinct()`. `last()` without `order()` sorts by the primary key, which SQL Server rejects with `distinct()` unless the key is selected: add an `order()` on a selected column. Code that calls the adapter's `limit()` directly must add its own `ORDER BY` first.
- **Unicode:** string values are sent and read as UTF-16, converted from and to the library's UTF-8. A string parameter that is not valid UTF-8 throws `ar::ex::activerecord` before the statement runs. Reading never fails on stored text: a lone UTF-16 surrogate reads as U+FFFD.
- Tables created by the library use `NVARCHAR(n)` and `NVARCHAR(MAX)`; `n` counts UTF-16 units, so an emoji takes two. The column gets the database's collation. `LEN` and `SUBSTRING` count a character outside the Basic Multilingual Plane (such as an emoji) as one only under a supplementary-character-aware collation (`_SC`, or a version 140 collation), otherwise as two.
- An indexed or unique string column holds at most 850 UTF-16 units (a 1700-byte index key), and a `text` column cannot be indexed; `create_table` checks both before any SQL is sent.
- SQL text and column names are sent as narrow strings: pass non-ASCII values as bound parameters (`?`), not inside the SQL.
- **Existing tables** are not changed. A `VARCHAR` column still works, but characters outside its code page become `?`. Non-ASCII text that 0.x versions wrote may be correct, garbled, or already replaced with `?`, depending on the client code page; changing the column to `NVARCHAR` does not repair it.

---

## Adapter Differences

Most differences are handled internally by the library. For reference:

| Behavior | SQLite | MySQL | PostgreSQL | MS-SQL |
|----------|--------|-------|-----------|--------|
| Empty INSERT clause | `DEFAULT VALUES` | `() VALUES()` | `DEFAULT VALUES` | `DEFAULT VALUES` |
| Datetime storage | INTEGER (Unix timestamp) | BIGINT (Unix timestamp) | BIGINT (Unix timestamp) | BIGINT (Unix timestamp) |
| Native date/time columns | None (a DATETIME column stores the integer) | Read only | Read only | Read only |
| Auto-increment key | `INTEGER PRIMARY KEY AUTOINCREMENT` | `BIGINT AUTO_INCREMENT` | `BIGSERIAL` | `BIGINT IDENTITY(1,1)` |
| ORDER BY and LIMIT in UPDATE/DELETE | Throws on LIMIT; ORDER BY ignored | Yes | Throws on LIMIT; ORDER BY ignored | Throws on LIMIT; ORDER BY ignored |
| OFFSET in UPDATE/DELETE | Throws | Throws | Throws | Throws |

Dates are stored as integers on every adapter; see [Database Storage and Time Zones](attributes.md#database-storage-and-time-zones) for reading native columns and for time zones.

A custom adapter can return the key from the INSERT itself: override `connection::insert_returning_sql()` to give the clause, and `statement::returned_key()` to read the key. Without them, models call `insert_id()`. An adapter that derives from `postgres_adapter` or `sqlite_adapter` and wraps its statements in a class of its own must forward `returned_key()` to the wrapped statement; otherwise `save()` of a new record throws after the row is inserted. One that wraps a whole connection should forward `insert_returning_sql()` too. If `insert_id()` throws, `save()` reports that the row may already be stored, and the record has no key. Rebuild custom adapters when you update the library.

A custom adapter reports UPDATE/DELETE support through `accepts_limit_and_order_for_update_and_delete()`, which is `false` by default. Then a `limit()` on `delete_all()` throws instead of being dropped, so a bounded delete can never remove every matching row.

A statement you keep cannot run again after its adapter is destroyed: `execute()` throws. Rows it has already received can still be read, except on SQL Server, where they are read from the server one at a time.

The query builder generates adapter-appropriate SQL for pagination. You don't need to handle these differences in your code.

---

## Raw SQL

All adapters support executing raw SQL through the connection:

```cpp
auto conn = ar::config::instance().get_connection();

// Execute DDL (typed models can use ar::create_table<T>() instead; see tables.md)
conn->query("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name TEXT)");

// Execute with bind values
conn->query("INSERT INTO users (name) VALUES (?)", { "Alice" });

// Read results
auto stmt = conn->query("SELECT * FROM users WHERE name = ?", { "Alice" });
while (stmt->fetch()) {
    ar::attribute_map attrs;
    stmt->get_attributes(attrs);
    // attrs["name"] = "Alice", attrs["id"] = 1, etc.
}
```

### Transactions

For models, use `ar::transaction`, which rolls back automatically unless committed (see [Models](models.md#transactions)). The connection has the same three calls without the automatic rollback:

```cpp
auto conn = ar::config::instance().get_connection();

conn->begin_transaction();
try {
    conn->query("UPDATE accounts SET balance = balance - ? WHERE id = ?", { 100, 1 });
    conn->query("UPDATE accounts SET balance = balance + ? WHERE id = ?", { 100, 2 });
    conn->commit();
} catch (...) {
    conn->rollback();
    throw;
}
```

`begin_transaction()` throws `ar::ex::activerecord` if a transaction is already open, and the open one is not affected.

#### When the server ends a transaction

A database can roll back an open transaction by itself. Without a check, the next `commit()` would report success although nothing was stored. The adapters detect these cases:

| Database | Detected | Until you call `rollback()` |
|---|---|---|
| SQLite | any statement error that ends the transaction, such as `ON CONFLICT ROLLBACK` | the connection refuses new work |
| MySQL | deadlock (error 1213) while a statement runs | the connection refuses new work |
| SQL Server | deadlock (error 1205) while a statement runs or moves to its next row | the connection refuses new work |
| PostgreSQL | any server error that aborts the transaction, such as a duplicate key | the server refuses statements, and `commit()` throws and ends the transaction |

Refusing new work means that `query()`, `begin_transaction()` and `commit()` throw, and so does a statement you kept when it would run again or read more rows from the database. Rows and ids already read stay available.

`rollback()` makes the connection usable again. `ar::transaction` tries it for you when it leaves its scope; if that fails, the connection stays blocked. On PostgreSQL, `commit()` also throws when no transaction is open.

After a failed `commit()`, do not call it again to find out whether it worked; see [Transactions](models.md#transactions).

On SQL Server a commit can succeed and the connection then fail to return to normal mode. The exception says so: the work is stored and must not be repeated. Call `rollback()` to try again, or discard the connection.

Not detected: other SQL Server errors that end a transaction (`SET XACT_ABORT ON`), MySQL's `innodb_rollback_on_timeout`, and transactions started or ended with raw SQL such as `query("BEGIN")`.

A custom adapter should call `count_transaction()` after each successful begin. Without it, an `ar::transaction` whose transaction has already ended may roll back a newer one.
