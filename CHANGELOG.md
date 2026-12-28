# Changelog

## Unreleased

### Fixed

- A range-for loop over a chained temporary query, such as `for (const User& user : ar::query<User>().where("active = ?", true))` as shown in [Lazy Iteration](docs/query_api.md#lazy-iteration), used a destroyed query. Each chained call returned a reference into the temporary, which was destroyed before the loop started; compilers without C++23's lifetime extension for range-for (P2718), including GCC 14 and Clang 18, ran the loop on a dangling query (AddressSanitizer: stack-use-after-scope). A view pipeline stored from a chained temporary did the same. Chaining on a temporary query now returns the query by value, so it lives as long as the loop or view.
- `commit()` could report success although the server had rolled the transaction back: on PostgreSQL after a statement error that aborted it, on MySQL and SQL Server after a deadlock. On MySQL and SQL Server, statements after the deadlock also ran outside the lost transaction, and on MySQL they stayed stored. `commit()` now throws, and on SQLite, MySQL and SQL Server the connection refuses new work until `rollback()`. See [When the server ends a transaction](docs/adapters.md#when-the-server-ends-a-transaction).
- A second `begin_transaction()` on a connection with an open transaction was accepted by MySQL (which committed the first one), PostgreSQL and SQL Server. It now throws on every adapter and leaves the first transaction open.
- An `ar::transaction` whose transaction had already ended could roll back a newer transaction on the same connection.
- SQL Server: a connection destroyed with an open transaction kept its locks, so other connections waited. It now attempts a rollback first.
- SQLite: an error in the middle of a result looked like its end, so callers got only part of the rows. `fetch()` now throws. Calling `fetch()` again after the end no longer runs the statement again, which repeated an INSERT.
- SQL Server: a query with a limit or offset (also `first()`) and no `order()` failed if the words `ORDER BY` appeared elsewhere in it, as in `select("id, ROW_NUMBER() OVER (ORDER BY id) AS n")`, or if it used `distinct()`.
- PostgreSQL: a saved record could get the wrong id. The library read the last value of *any* sequence in the session, so a trigger that inserted into another table, or a key without a sequence such as `UUID DEFAULT gen_random_uuid()`, gave the record another table's number, and a later `save()` or `destroy()` could then change or delete another row. If the session had not used a sequence, the lookup failed and aborted an open transaction. The INSERT now returns the key itself (`RETURNING`), which also saves a query for each new record. See [Keys of new rows](docs/adapters.md#keys-of-new-rows).
- A model without a primary key name could get an attribute with an empty name after an insert. It no longer asks for an id.
- Running `execute()` a second time on the same statement leaked the first result on MySQL and PostgreSQL, failed on SQL Server if the first run returned rows, and after an error could still report the first run's rows or affected-row count. Each run now starts clean.
- The documentation advised reloading a record after its insert was rolled back. Discard it instead; see [Callbacks](docs/models.md#callbacks).

### Changed

- The chaining methods of `query<T>` (`where`, `where_not`, `where_in`, `select`, `distinct`, `joins`, `order`, `group`, `having`, `limit`, `offset`) are now member templates. On a named query they still return a reference to it; on a temporary they return the query by value. Source changes this can need:
  - Taking a method's address, as in `auto p = &ar::query<User>::order;`, no longer compiles.
  - `auto& q = ar::query<User>().order("id");` no longer compiles: the result is now a value (before, `q` dangled). Use `auto q = ...`.
  - `std::move(q).where(...)` now moves the query out of `q`.
- Code that relied on the transaction behavior fixed above now gets `ar::ex::activerecord`: a second begin (on MySQL also as a way to commit the first transaction), a commit after a detected server rollback, a PostgreSQL `commit()` with no open transaction, and a SQLite result cut short by an error.
- `mssql_adapter::limit()` no longer adds a missing `ORDER BY`; `query<T>` and `sql_builder` do. Code that calls it directly must write its own. On SQL Server an `ORDER BY` written into `where()`, `having()` or `group()` text no longer counts as the query's order when there is a limit or offset: use `order()`.
- PostgreSQL: saving a new record now needs more than a successful INSERT. See [Keys of new rows](docs/adapters.md#keys-of-new-rows) for each case:
  - The database user needs SELECT on the primary key column. Otherwise the INSERT fails and nothing is stored: run `GRANT SELECT (id)`, or use a model without a primary key name. A row-level security policy must let the user see the new row.
  - `save()` throws if no key comes back, as with old-style partitioning or another `BEFORE INSERT` trigger that returns NULL. **The row may already be stored, so do not simply repeat the save.** Use declarative partitioning or raw SQL.
  - The key column must exist under the model's primary key name, and a view with a rewrite rule needs `RETURNING` in the rule.
  - A key that is not an integer now gets its real value: text for `UUID` and text keys, exact text for dates and for `NUMERIC` values that are not whole 64-bit numbers. Floating-point, enum, array and extension types such as `CITEXT`, and dates when `DateStyle` is not ISO, make `save()` throw after the row is stored.
  - A typed model's key member must match the key: an integer member with a `UUID` or `TEXT` key throws at the first `save()`, after the row is stored. An integer member with a `TEXT` key filled from a sequence worked before; change it to `std::string`.
- New virtual functions `connection::insert_returning_sql()` and `statement::returned_key()`. Custom adapters compile and work unchanged, except one that derives from `postgres_adapter` and wraps its statements: it must forward `returned_key()`.
- The built-in adapter and statement classes can no longer be copied. Two copies shared one database connection or result, and both released it.
- `ar::connection`, `ar::statement` and the built-in adapter classes changed their layout, so programs must be recompiled.

## 1.0.1, 2026-12-16

### Fixed

- The MySQL adapter did not compile on Windows: `mysql.h` includes `windows.h`, whose `min` and `max` macros broke `std::numeric_limits<T>::max()` and `std::max`. Installing `activerecord[mysql]` through vcpkg on Windows failed.
- The public headers now compile when a program includes `windows.h` before them without defining `NOMINMAX`.

### Changed

- The MySQL and PostgreSQL adapters are now tested on Windows, with the static and the dynamic runtime. See [Supported Versions](docs/support.md#supported-versions).

## 1.0.0, 2026-12-14

The first stable release: from here on, breaking API changes wait for a new major version.

### Changed

- **Breaking (SQL Server): Unicode text.** Strings are sent and read as UTF-16, and `create_table` makes `NVARCHAR(n)` and `NVARCHAR(MAX)` columns instead of `VARCHAR`. A string parameter that is not valid UTF-8 throws `ar::ex::activerecord` before the statement runs. An indexed or unique string column may hold at most 850 UTF-16 units (it was 1700 bytes), so a schema with a longer indexed column now throws; the 8000-byte limit for strings is gone. See [Adapters](docs/adapters.md#ms-sql-server).
- **Migration note (SQL Server):** existing tables are not changed. A `VARCHAR` column still works, but characters outside its code page may become `?`. Non-ASCII text written by 0.x may be correct, garbled, or already replaced with `?`, depending on the client code page; changing the column to `NVARCHAR` does not repair it, and there is no repair tool.
- **Breaking:** time-of-day columns read as strings, exactly as the server sends them, as in PHP ActiveRecord. MySQL `TIME` was read as a `datetime` on 1970-01-01. SQL Server `time` was already a string with ODBC Driver 17, which reports it as its own TIME2 type; only a driver reporting the standard ODBC TIME type converted it. Calling `as_date()` on such a value now throws `std::invalid_argument`. PostgreSQL `time` and `timetz` are unchanged. See [Database Storage and Time Zones](docs/attributes.md#database-storage-and-time-zones).
- **Breaking:** SQL Server `datetimeoffset` reads as `datetime` (the offset is dropped and the wall-clock time kept, as for PostgreSQL `timestamptz`) instead of a string. As for every native date column, a value before 1970, such as the `1900-01-01` default, cannot be held in a `datetime`: reading it now throws `std::invalid_argument`, where 0.x returned the text.
- `save()` on a record whose optimistic-locking `version` is at `INT64_MAX` throws `ar::ex::activerecord` before any hook, validation or SQL, instead of overflowing.
- The vcpkg overlay port on `main` installs 0.11.0 and no longer patches the MSVC runtime setting of the 0.10.0 sources. It moves to 1.0.0 right after this release.
- **Breaking:** `query<T>::limit()` and `offset()`, and `sql_builder::set_limit()` and `set_offset()`, take `std::int64_t` instead of `long`, so large values work with MSVC too. A custom adapter must change its `limit(std::string&, long, long)` override to `limit(std::string&, std::int64_t, std::int64_t)`.
- **Breaking:** `query<T>::delete_all()` returns `std::size_t`, the affected-row count as the database reports it, instead of `long`.
- **Breaking:** `connection::supports_sequences()` is removed; nothing called it. The adapters' statement classes have `explicit` constructors.
- **Breaking:** the unused protected member `sql_builder::sequence_` is removed; a subclass that used it no longer compiles. `config::get_connection()` is `const`, which changes its type for code that takes its address as a member-function pointer. `attribute::type()` and `is_null()`, `datetime::timestamp()` and the six datetime comparison operators are now `noexcept`, which changes their types the same way. Calls are unchanged.
- **Breaking:** `ar::datetime`'s constructors from `std::time_t` and `std::string` are `explicit`, so `ar::datetime d = 5;` no longer compiles; write `ar::datetime d{ 5 };`.
- **Breaking:** `attribute::as_date()` throws `std::invalid_argument` for a bool or floating-point value instead of returning the epoch. Null still returns the epoch.
- **Breaking:** `connection::quote_name()` escapes a name that is a single backtick like any other name, instead of taking it as already quoted.
- **Breaking: integer values no longer wrap silently** between a typed model's members and the database. A value that does not fit the member, such as 3,000,000,000 into an `int` (or a `long` with MSVC), throws `ar::ex::activerecord` naming the table and column; so does a `std::uint64_t` member, or an enum with that underlying type, above `INT64_MAX` on save. Enums are checked against their underlying type. See [Integer Members](docs/models.md#integer-members).
- **Breaking:** `is_valid()` and `is_invalid()` can throw for such a `std::uint64_t` member, since they copy members to attributes.
- **Breaking:** `attribute::as_numeric()` throws `std::out_of_range` for a floating-point value that is NaN or outside the 64-bit range, instead of undefined behavior. A numericality validation reports such a value as "is not a number", unless `only_integer` already rejects it as "must be an integer".
- **Breaking:** `save()` throws `ar::ex::activerecord` when the database generates an id above `INT64_MAX` or one that does not fit the primary key member. The row is kept and the record counts as persisted; `after_create` and `after_save` do not run.
- **Breaking:** `query<T>::find(ids)` takes `const std::vector<std::int64_t>&`; with MSVC a `std::vector<long>` no longer converts. `find({ 1, 2, 3 })` is unchanged.
- **Breaking:** `query<T>::count()` returns `std::int64_t`; with MSVC, assigning it to a `long` narrows.
- **Breaking:** generated SQL quotes the table and primary-key names everywhere (it already quoted column names in INSERT and UPDATE), so reserved words and mixed-case names work. A qualified table name such as `dbo.users` is now one name and must be quoted in full (`[dbo].[users]`); a primary key must be the plain column name. On PostgreSQL a mixed-case table name is no longer folded to lowercase. A table name already quoted at both ends is used as is on every database. See [Table and Primary-Key Names](docs/models.md#table-and-primary-key-names).

### Documentation

- New [Supported Versions and Thread Safety](docs/support.md) page: the tested platforms, compilers and database servers (SQL Server 2025, MySQL 8.0, PostgreSQL 16), and what may be used from several threads.
- [Database Storage and Time Zones](docs/attributes.md#database-storage-and-time-zones) is the single reference for how dates are stored, how native date/time columns are read, and how time zones apply.
- The C++ examples in README.md and docs/ compile, except two marked as skipped (a list of type names and an abbreviated model); hardening check 10 ([tools/check_doc_examples.py](tools/check_doc_examples.py)) keeps it that way. Examples that defined a model and used it in one block are split, and the README examples are complete programs.

## 0.11.0 (alpha), 2026-12-11

### Added

- **Relationships between typed models** (`<activerecord/relations.h>`): `belongs_to`, `has_many`, `has_one` and `build`, named by the foreign-key member and following Rails' and PHP ActiveRecord's behavior. `has_many` returns a chainable `query<Child>`. `preload` loads the parents of many children in one query per 1000 ids, as a map keyed by primary key; `preload_children` loads the children of many parents the same way, as a map from parent id to children. Nothing is cached on the model. See [Relationships](docs/models.md#relationships).
- **Lifecycle callbacks on typed models:** a typed model can declare `before_validation`, `after_validation`, `before_save`, `after_save`, `before_create`, `after_create`, `before_update`, `after_update`, `before_destroy` and `after_destroy` as public member functions. `save()`, `destroy()` and `is_valid()` call them in Rails' order; a `before_*` hook that returns `false` cancels with no SQL, and a save writes the changes its `before_*` hooks make. Hooks are found at compile time, so a model without them is unchanged; a public hook with the wrong shape does not compile, and some mistakes are silently ignored (see [Callbacks](docs/models.md#callbacks)). `ar::has_hook<T, ar::hook::before_save>` checks that a hook is found. See [Callbacks](docs/models.md#callbacks).
- **vcpkg overlay port** ([ports/activerecord](ports/activerecord)): `vcpkg install activerecord[mysql] --overlay-ports=<clone>/ports`, then `find_package(activerecord CONFIG REQUIRED)`. Features `sqlite` (default), `mysql`, `postgresql` and `mssql` (Windows only); the library is static on `x64-windows-static`, `x64-windows` and `x64-linux`. See [Installing with vcpkg](README.md#installing-with-vcpkg).

### Changed

- `typed_model<T>::save()` on a read-only record now throws `ex::readonly` before validating, so a read-only record that is also invalid throws instead of returning `false`. No callback runs for a read-only record's `save()` or `destroy()`.
- With MSVC, the build keeps a runtime the caller sets with `CMAKE_MSVC_RUNTIME_LIBRARY` (a vcpkg port build sets it from the triplet). Without one, it still uses the static runtime (`/MT`, `/MTd`).

### Documentation

- New [Creating Tables](docs/tables.md) page: the SQL types each database gets, all column modifiers, hand-built schemas for the classic model, and `table_exists()`. The README examples now set up a connection and create their table.
- `ar::transaction` is documented in [Models](docs/models.md#transactions).

### Fixed

- **Transactions on MySQL and SQL Server:** `ar::transaction` threw on these adapters, because the transaction commands were sent as prepared statements. MySQL now sends them as plain queries, and SQL Server uses ODBC's own transaction control (autocommit off, then `SQLEndTran`). Commit, rollback and the automatic rollback are now tested on all four adapters.

## 0.10.0 (alpha), 2026-11-07

### Added

- **Table creation from typed models** (`<activerecord/schema.h>`):
  - column modifiers on `col<>()`: `limit`, `text`, `decimal`, `integer`, `not_null`, `default_value`, `unique`, `index`, `references<U>`, `on_delete`, `on_update`. A modifier that does not fit the member type does not compile;
  - `table_schema_for<T>()` turns a typed model into a plain, validated `ar::table_schema`;
  - `create_table`, `create_tables`, `drop_table`, `drop_tables` (with `if_not_exists` / `if_exists`) and `create_table_sql`;
  - each adapter writes its own SQL (types, auto-increment key, quoting; `ENGINE=InnoDB` on MySQL) and checks its limits before any SQL is sent;
  - `connection::table_exists()` and `connection::enforces_foreign_keys()`;
  - SQLite foreign keys can be turned on with `sqlite_adapter::foreign_keys(true)` or `?foreign_keys=on`.
- `query<T>::find_optional(id)`: returns `std::optional<T>`, empty when no record has that primary key. `find(id)` now also takes a 64-bit id (`std::int64_t`); `long` arguments still work.

### Changed

- Table and column names in a table schema must be plain lowercase identifiers: `a-z`, `0-9` and `_`, not starting with a digit, at most 63 characters.
- JSON and XML output, and `attribute::to_string()`, write `double` values in their shortest exact form (`3.14`, `1e-10`) instead of with six decimal places (`3.140000`), so serialized values no longer lose precision.

### Fixed

- PostgreSQL: `double` values were written with only six decimal places (`1.234567891` became `1.234568`, `1e-10` became `0`). They are now written with full precision.
- README: lazy iteration builds models one row at a time; MySQL and PostgreSQL still receive the whole result first (see `docs/query_api.md`).
- MySQL and PostgreSQL: reading a very small (subnormal) `double` such as `5e-324` threw `std::out_of_range`. It is now read correctly. MS-SQL uses the same locale-independent number parser (SQL Server `FLOAT` cannot store subnormals).

### Known gaps

- Table creation has no migrations or `ALTER TABLE`, and cannot create tables that reference each other in a cycle.
- MS-SQL tables use `VARCHAR` for strings; Unicode text (`NVARCHAR`) is not supported yet.
- The 0.9.1 gaps below remain, except `find_optional()`.

## 0.9.1 (alpha), 2026-10-17

The first public release. The API may change before 1.0.

### Included

- **Adapters:** SQLite (default), MySQL, PostgreSQL and MS-SQL Server, with parameter binding on every adapter.
- **Two model styles:** the dynamic `ar::model` (string-keyed attributes) and `ar::typed_model<T>` (struct members mapped to columns, including enums and `std::optional` for nullable columns).
- **Query API:** `ar::query<T>` with `where` / `where_in` / `where_not`, `order`, `group` / `having`, `joins`, `limit` / `offset`, `find`, `first` / `last` (returning `std::optional`) and their `_or_throw` variants, `count`, `exists`, `delete_all`, lazy iteration and `std::ranges` support.
- **Persistence:** dirty tracking (only changed columns are written), automatic `created_at` / `updated_at`, optimistic locking with a `version` column, primary-key immutability, read-only models.
- **Validations** for `typed_model<T>`: presence, length, format and numericality.
- **Serialization:** JSON and XML, with attribute filtering.
- **Transactions:** an RAII `ar::transaction` that rolls back unless committed.
- **Configuration:** named connections and connection URLs.
- **Packaging:** `find_package(activerecord)` works from an installed build; dependencies come from the bundled vcpkg.
- **Tested platforms:** Windows (MSVC, Visual Studio 2022) and Linux (GCC 14+, Clang 18+).

### Known gaps

- No relationships (`belongs_to`, `has_many`, `has_one`).
- No `find_optional()`; use `where(...).first()` instead.
- No lifecycle callbacks (`before_save`, `after_create`, ...).
- Validations do not yet support uniqueness or validation contexts.
- MS-SQL is tested on Windows only.
- `ar::datetime` is always written as a Unix timestamp; on MySQL, PostgreSQL and MS-SQL, native DATETIME/TIMESTAMP columns can be read but not written.
- `count()` and `exists()` do not support `group()`; they throw.
- `delete_all()` supports `limit()` on MySQL only and `offset()` on no adapter; both throw where unsupported.
- Thread safety of the `ar::config` singleton is not specified.
