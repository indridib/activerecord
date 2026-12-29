# Models

ActiveRecord provides two model styles. Both share the same query engine, adapters, and persistence logic.

- **`model`** — dynamic, string-based attribute access. Flexible, no compile-time column mapping.
- **`typed_model<T>`** — struct members map directly to database columns. Type-safe, compile-time checked.

Pick `model` when schema is dynamic or unknown at compile time. Pick `typed_model<T>` when you want direct member access and snapshot-based dirty tracking.

### Table and Primary-Key Names

- **Plain names:** give the table and primary key as they are in the schema, without quotes. Every statement the library generates quotes them (`` `order` ``, `"order"` or `[order]`, depending on the database), so reserved words and mixed-case names work.
- **Already quoted:** a table name wrapped at both ends in the database's own quotes is used as is. Use this to reach a table in another schema: `"sales"."orders"` (PostgreSQL) or `[dbo].[users]` (SQL Server). An unquoted `dbo.users` is a single name, the table literally called `dbo.users`.
- **Primary key and columns:** always the exact column name without quotes, because the model also uses it to look up the value in each row.
- **Your own SQL is not quoted:** `where`, `order`, `select`, `joins`, `group` and `having` take SQL as written.
- **Compared with PHP ActiveRecord:** it quotes the same names, with three differences. `last()`'s default `ORDER BY` primary key is quoted here too. A quote character inside a name is escaped. A name counts as already quoted only when both ends have the quote, not one.

---

## Classic Model

### Defining a Model

```cpp
#include <activerecord/model.h>
#include <activerecord/sql_builder.h>

class User : public ar::model {
  public:
    static constexpr std::string_view st_table_name() { return "users"; }
    static constexpr std::string_view st_primary_key() { return "id"; }

    User() : model(st_table_name(), st_primary_key()) {}
};
```

`st_table_name()` and `st_primary_key()` are required for `query<T>` to work. The constructor passes these to the base `model` class, which keeps them as views without copying: the names must outlive the model, as string literals and these `static constexpr` functions do.

### Setting and Getting Attributes

```cpp
User user;
user.set("name", "Alice");
user.set("email", "alice@example.com");
user.set("age", 30);

std::string name = user.get("name").as_string();
int64_t age = user.get("age").as_integer();
```

`set()` accepts any type that `attribute` can be constructed from: `const char*`, `std::string`, `int`, `int64_t`, `long`, `double`, `bool`, `ar::datetime`. No explicit wrapping needed.

The `[]` operator is shorthand for `get()`:

```cpp
std::string name = user["name"].as_string();
```

### Checking Attributes

```cpp
if (user.isset("email")) {
    // attribute exists
}

// Access all attributes as a map
const ar::attribute_map& attrs = user.attributes();
```

### Create (INSERT)

```cpp
User user;
user.set("name", "Alice");
user.set("email", "alice@example.com");
user.save();
// user.is_new_record() is now false
// user.get("id") contains the auto-generated primary key
```

`save()` detects whether the record is new and issues INSERT or UPDATE accordingly.

### Read (SELECT)

```cpp
// Find by primary key — throws if not found
User user = ar::query<User>().find(42);

// Find with optional — returns nullopt if not found
auto alice = ar::query<User>().where("email = ?", "alice@example.com").first();
if (alice) {
    std::cout << alice->get("name").as_string() << '\n';
}
```

See [Query API](query_api.md) for the full query interface.

### Update

```cpp
auto user = ar::query<User>().find(1);
user.set("email", "newemail@example.com");
user.save();
// Only the changed attribute is included in the UPDATE statement
```

Only dirty attributes are written. If nothing changed, `save()` returns `true` without issuing SQL.

### Delete

```cpp
auto user = ar::query<User>().find(1);
user.destroy();
// user.is_new_record() is now true
```

`destroy()` deletes the record by primary key. Returns `false` for new (unsaved) records.

### Mass Assignment

```cpp
// Update attributes without saving
user.set_attributes({
    {"name", "Bob"},
    {"email", "bob@example.com"}
});

// Update attributes and save in one call
user.update_attributes({
    {"name", "Bob"},
    {"email", "bob@example.com"}
});
```

### Attribute Safety

By default, `set()` creates new attributes if they don't exist. To restrict this:

```cpp
user.set("nonexistent", "value", false);  // throws ex::attribute_not_found
```

`update_attribute()` always restricts to existing attributes:

```cpp
user.update_attribute("name", "Charlie");  // updates and saves, no new attributes
```

---

## typed_model\<T\>

### Defining a Typed Model

<!-- doc-example: file -->
```cpp
#include <activerecord/sql_builder.h>
#include <activerecord/typed_model.h>

struct User : ar::typed_model<User> {
    static constexpr auto table_name{"users"};
    static constexpr auto primary_key{"id"};

    std::int64_t id{};
    std::string name;
    std::string email;

    static constexpr auto columns() {
        return ar::columns(
            ar::col<&User::id>("id"),
            ar::col<&User::name>("name"),
            ar::col<&User::email>("email")
        );
    }
};
```

Three things are required:
1. `table_name` — static constexpr string for the database table.
2. `primary_key` — static constexpr string for the primary key column.
3. `columns()` — returns a tuple mapping struct members to column names.

### Working with Typed Models

```cpp
// Create
User user;
user.name = "Alice";
user.email = "alice@example.com";
user.save();
// user.id is now set to the auto-generated primary key

// Query
auto loaded = ar::query<User>().find(1);
std::cout << loaded.name << '\n';  // direct member access

// Update
user.email = "new@example.com";
user.save();
// Only email is included in the UPDATE

// Delete
user.destroy();
```

No `set()`/`get()` calls needed. Struct members are the interface.

### How Sync Works

`typed_model<T>` bridges struct members and the underlying `attributes_` map:

- **On query result:** `sync_from_attributes()` copies database values into struct members.
- **On save:** `sync_to_attributes()` copies struct members back into `attributes_`, then `model::save()` does the SQL.
- **After save:** `sync_from_attributes()` runs again to pick up auto-generated values (insert id, timestamps, version).

This happens automatically. You don't call these methods yourself.

### Enum Fields

Enums are stored as integers using the underlying type:

<!-- doc-example: file -->
```cpp
#include <activerecord/typed_model.h>

struct User : ar::typed_model<User> {
    static constexpr auto table_name{"users"};
    static constexpr auto primary_key{"id"};

    enum class Status : int { pending = 0, active = 1, disabled = 2 };

    std::int64_t id{};
    Status account_status{Status::pending};

    static constexpr auto columns() {
        return ar::columns(
            ar::col<&User::id>("id"),
            ar::col<&User::account_status>("account_status")
        );
    }
};
```

```cpp
user.account_status = User::Status::active;
user.save();  // stored as INTEGER 1
```

### Nullable Fields

Use `std::optional<T>` for columns that can be NULL:

<!-- doc-example: file -->
```cpp
#include <activerecord/typed_model.h>

struct User : ar::typed_model<User> {
    static constexpr auto table_name{"users"};
    static constexpr auto primary_key{"id"};

    std::int64_t id{};
    std::string name;
    std::optional<std::string> nickname;  // nullable

    static constexpr auto columns() {
        return ar::columns(
            ar::col<&User::id>("id"),
            ar::col<&User::name>("name"),
            ar::col<&User::nickname>("nickname")
        );
    }
};
```

```cpp
user.nickname = "Ali";       // stored as "Ali"
user.nickname = std::nullopt; // stored as NULL
user.save();
```

### Supported Field Types

| C++ Type | Database Type | Notes |
|----------|--------------|-------|
| `std::string` | TEXT/VARCHAR | |
| `bool` | INTEGER/BOOLEAN | |
| `int`, `long`, `int64_t` and the other integer types | INTEGER | Stored as `int64_t`, range-checked both ways; see [Integer Members](#integer-members) |
| `float`, `double` | REAL/DOUBLE | |
| `ar::datetime` | INTEGER/BIGINT | Unix timestamp; see [Attributes](attributes.md#database-storage-and-time-zones) |
| `enum` / `enum class` | INTEGER | Via underlying type, range-checked like an integer |
| `std::optional<T>` | Any of the above, nullable | `std::nullopt` maps to NULL |

### Bool and Floating-Point Members

- **`bool`:** 0 is false and any other number is true, including a fraction such as 0.5.
- **Text columns:** a `bool`, `float` or `double` member reads the finite decimal number the text starts with, so `"2.5"` and `"2.5kg"` are 2.5. Text without one, including `"nan"`, throws `std::invalid_argument`. A number that does not fit the `float` or `double` throws `std::out_of_range`.

### Integer Members

A value never wraps silently between a member and the database:

- **Reading** a value that does not fit the member, for example 3,000,000,000 into an `int`, or into a `long` with MSVC (32 bits), throws `ar::ex::activerecord` naming the table and column. Otherwise conversions are unchanged: a NULL into a non-optional member reads as 0, a fraction is truncated and a string is read as the number it starts with. A floating-point value that is NaN or outside the 64-bit range throws `std::out_of_range`.
- **Writing** a `std::uint64_t` (or an enum with that underlying type) above `INT64_MAX` throws `ar::ex::activerecord` before the save sends its SQL. The check runs when members are copied to attributes, so `is_valid()` and `is_invalid()` can throw it too.
- **Enums** are checked against their underlying type, not against their enumerators; give an enum a fixed underlying type. An enum with a `bool` underlying type reads 0 as `false` and any other value as `true`.
- **A generated id that does not fit** the primary key member, for example an `int` key past 2,147,483,647: the row is inserted and kept unless your transaction rolls back, the record counts as persisted, `save()` throws, and `after_create` / `after_save` do not run. The object is only partly updated, so discard it. Loading the row into the same model throws again; read it with a model whose key is `std::int64_t`, or with the classic `ar::model`. An id above `INT64_MAX` (an `UNSIGNED BIGINT` key on MySQL) makes `save()` throw the same way, for both model styles.
- **A key member of the wrong kind (PostgreSQL and SQLite):** `save()` compares the member with the key the INSERT returned and throws if they differ, for example for an integer member with a `UUID` or `TEXT` key, or a `std::string` member with a `BIGSERIAL` or `INTEGER PRIMARY KEY` key. The row is stored (unless its transaction is rolled back), so do not repeat the save; discard the object. Use `std::string` for `UUID` and `TEXT` keys, also when a `TEXT` key is filled from a sequence. See Keys of new rows on [PostgreSQL](adapters.md#keys-of-new-rows) and [SQLite](adapters.md#keys-of-new-rows-on-sqlite).

### Creating Tables

A typed model can create its own table from `columns()`. For the `User` model above:

```cpp
ar::create_table<User>({ .if_not_exists = true });   // <activerecord/schema.h>
```

Column types, modifiers (`limit`, `unique`, `references<U>()`, ...), the SQL each database gets, and hand-built schemas for the classic model are in [Creating Tables](tables.md).

### Relationships

`<activerecord/relations.h>` follows a foreign key between typed models. The examples use the `Author` and `Book` models of [Creating Tables](tables.md#quick-example), extended with accessors. A relationship is named by its foreign-key member, which must be mapped by exactly one column in `columns()` and hold a `std::int64_t` (optional or not). You write one short accessor per relationship:

<!-- doc-example: skip — abbreviated: shows only the accessors added to the Creating Tables models -->
```cpp
struct Book;
struct Profile;

struct Author : ar::typed_model<Author> {
    // table_name, primary_key, id, name and columns() as in Creating Tables (tables.md#quick-example)
    ar::query<Book> books() const;          // defined after Book: the body needs Book complete
    std::optional<Profile> profile() const; // likewise, after Profile
};

struct Book : ar::typed_model<Book> {
    // ... author_id with .references<Author>(), and an editor_id without references<>
    std::optional<Author> author() const { return ar::belongs_to<&Book::author_id>(*this); }
    std::optional<Author> editor() const { return ar::belongs_to<&Book::editor_id, Author>(*this); }
};

struct Profile : ar::typed_model<Profile> {
    // ... author_id with .references<Author>().unique()
};

inline ar::query<Book> Author::books() const { return ar::has_many<&Book::author_id>(*this); }
inline std::optional<Profile> Author::profile() const { return ar::has_one<&Profile::author_id>(*this); }

auto titles = author.books().order("title").limit(5).all(); // has_many is a query: chain on it
Book draft = ar::build<&Book::author_id>(author);           // a new book with author_id set
draft.title = "Draft";
draft.save();
```

| Function | Returns | Rails / PHP ActiveRecord |
|---|---|---|
| `belongs_to<&Child::fk[, Parent]>(child)` | `std::optional<Parent>` | `belongs_to` |
| `has_many<&Child::fk>(parent)` | `ar::query<Child>`, not yet run | `has_many` |
| `has_one<&Child::fk>(parent)` | `std::optional<Child>` | `has_one` |
| `build<&Child::fk>(parent)` | a new `Child` with only the foreign key set | `build` / `build_association` |
| `preload<&Child::fk[, Parent]>(children)` | `std::unordered_map<std::int64_t, Parent>` | `preload` / `include` |
| `preload_children<&Child::fk>(parents)` | `std::unordered_map<std::int64_t, std::vector<Child>>` | `preload(:books)` / `include` |

- **The parent type** comes from `.references<Parent>()` on the column, or is given explicitly for a column without it. A mismatch, an unmapped member or a member that is not a `std::int64_t` does not compile. Relationships work between typed models only.
- **No cache:** unlike Rails and PHP, the model keeps nothing.
  - `belongs_to` with a non-NULL foreign key, and `has_one` on a saved parent, run a query on every call, so calling `author()` twice queries twice.
  - `has_many` only builds a query, which runs when you use it.
  - `build` sends no SQL.
  - Returned records are copies.
- **Unsaved records:**
  - an unsaved child's foreign key is read from its member;
  - an unsaved parent has no children: `has_many` returns a query that matches nothing (running it still sends that query), and `has_one` returns `std::nullopt` without a query. This is this library's rule for any unsaved parent; Rails' collections are likewise empty, and PHP ActiveRecord returns null without a query when the key is NULL;
  - `build` throws for an unsaved parent, because there is no id to set yet.
- **`has_one`** returns the child with the lowest primary key when several match. Add `.unique()` to the column so the database guarantees at most one.
- **Partly loaded records:**
  - a record loaded with `select()` must include the columns a relationship needs, otherwise it throws `ar::ex::activerecord` before any query: the child's foreign key for `belongs_to`, and the parent's primary key for the others;
  - the parent's id is the one loaded from the database, not its (possibly edited) member.
- **Queries and names:** relationship queries run on the default connection. The foreign-key and primary-key names are quoted, so they must be plain column names (see [Table and Primary-Key Names](#table-and-primary-key-names)).
- **Not yet supported:** eager loading on a query (`includes`), filtering or ordering preloaded children, `has_many :through`, polymorphic relationships, and adding children through a relationship (`create`, `<<`). The database's `on_delete` handles dependent deletes.

#### Preloading

Calling `author()` for each of 100 books sends 100 queries. `preload` loads the parents of many children at once:

```cpp
std::vector<Book> books = ar::query<Book>().where("year > ?", 2000).all();
auto authors = ar::preload<&Book::author_id>(books); // one query per 1000 distinct authors
for (const Book& book : books) {
    if (auto found = authors.find(book.author_id); found != authors.end()) {
        std::cout << book.title << " by " << found->second.name << "\n";
    }
}
```

- **Input:** any range of the child model, read once: a vector, a `std::span`, a view.
- **The map** is keyed by the parent's primary key and holds copies of the parents.
- **Missing parents are absent**, so look them up with `find` (or `contains`), not `at`. NULL foreign keys are skipped.
- **Queries:** each distinct foreign key is sent once, in queries of at most 1000 ids. No foreign keys, or only NULLs, means no query at all, and not even a connection is needed.
- **Errors:** a persisted child without its foreign-key column throws before any query, as with `belongs_to`. A failing query throws, and nothing is returned.
- **No cache:** the children are not changed; `book.author()` still runs its own query.

`preload_children` is the other direction: the children of many parents at once, instead of one `has_many` query per parent.

```cpp
std::vector<Author> authors = ar::query<Author>().all();
auto books_by_author = ar::preload_children<&Book::author_id>(authors); // one query per 1000 authors
for (const Author& author : authors) {
    if (auto found = books_by_author.find(author.id); found != books_by_author.end()) {
        std::cout << author.name << " wrote " << found->second.size() << " books\n";
    }
}
```

- **The map** goes from each parent's id to its children, in ascending order of the child's primary key.
- **Parents without children are absent**, so use `find` here too.
- **Input:** any range of the parent model, read once.
  - Unsaved parents are skipped: they have no children.
  - A persisted parent whose primary key was not loaded throws before any query.
- **Queries:** same chunking and no-SQL rules as `preload`. No persisted parents means no query and no connection.
- **All children:** every child is loaded. To filter, order or limit them, use `has_many` per parent instead.

### Callbacks

A typed model reacts to its own lifecycle through public member functions with fixed names. `save()`, `destroy()` and `is_valid()` call the ones the model has; there is nothing to register:

<!-- doc-example: file -->
```cpp
#include <activerecord/typed_model.h>

std::string slugify(const std::string& title);       // your own helpers
void audit(std::string_view event, std::int64_t id);

struct Post : ar::typed_model<Post> {
    static constexpr auto table_name{ "posts" };
    static constexpr auto primary_key{ "id" };
    std::int64_t id{};
    std::string title{};
    std::string slug{};
    bool locked{ false };
    static constexpr auto columns() {
        return ar::columns(ar::col<&Post::id>("id"), ar::col<&Post::title>("title"),
                           ar::col<&Post::slug>("slug"), ar::col<&Post::locked>("locked"));
    }

    void before_save() { slug = slugify(title); }  // the change is saved
    bool before_destroy() { return !locked; }      // false cancels destroy()
    void after_create() { audit("created", id); }  // sees the new id
};
```

| Hook | Returns | When |
|---|---|---|
| `before_validation`, `after_validation` | before: `void` or `bool`; after: `void` | `save()` (unless `save(false)`), `is_valid()`, `is_invalid()` |
| `before_save`, `after_save` | before: `void` or `bool`; after: `void` | every `save()` |
| `before_create`, `after_create` | before: `void` or `bool`; after: `void` | `save()` of a new record |
| `before_update`, `after_update` | before: `void` or `bool`; after: `void` | `save()` of a persisted record |
| `before_destroy`, `after_destroy` | before: `void` or `bool`; after: `void` | `destroy()` of a persisted record |

- **Order of `save()`:** `before_validation`, the validations, `after_validation`, `before_save`, `before_create` or `before_update`, the SQL, `after_create` or `after_update`, `after_save`. This is Rails' order. PHP ActiveRecord runs `after_save` before `after_create` / `after_update`.
- **`after_validation`** runs even when the record is invalid; the save hooks then do not run.
- **Cancelling:** a `before_*` hook that returns `false` stops the operation. `save()`, `destroy()` or `is_valid()` returns `false` and no SQL is sent. A cancel adds no error by itself.
- **Errors:** any hook may add one with `mutable_errors().add("title", "is taken")`. An error added in `before_validation` or `after_validation` makes the record invalid.
- **Which functions count:** a public, non-static member function that takes no arguments, `const` or not, `noexcept` or not, possibly inherited.
  - **Compile errors:** a public member with a hook's name but the wrong shape does not compile: arguments, a ref-qualifier, the wrong return type, `static`, or a data member.
  - **Silently ignored:** a misspelled name, a private or protected hook (a `friend` declaration does not change this), and an overload set with no zero-argument version.
  - **Checking:** to be sure a hook is called, assert it: `static_assert(ar::has_hook<Post, ar::hook::before_save>);`.
- **No-op saves:** saving an unchanged record runs the save and update hooks but sends no SQL. A `before_save` or `before_update` hook that changes a member makes that save write it.
- **Changes in after hooks** are not saved by the current save; the next `save()` writes them.
- **Read-only records:** `save()` and `destroy()` throw `ex::readonly` before any hook runs. `is_valid()` still runs the validation hooks, since it writes nothing.
- **`destroy()`:** a new record returns `false` without hooks. The existing checks (read-only, primary key loaded) also come before `before_destroy`.
- **Exceptions:** an exception from a hook propagates out of `save()`, `destroy()` or `is_valid()`.
  - From a validation or `before_*` hook, nothing was written. Neither was anything from `after_update` or `after_save` after a no-op save.
  - From `after_create`, `after_update` or `after_save` after a save that wrote, or from `after_destroy`, the INSERT, UPDATE or DELETE has already run. Outside a [transaction](#transactions) it stays. Inside a transaction that does not commit, the database rolls it back, but the C++ object is not restored: after an insert it keeps its new id and is no longer a new record, after an update it keeps its new `updated_at` and `version`, and after a destroy it is a new record again. Reload or discard an updated or destroyed object. After a rolled-back **insert**, discard the object and its copies and build a new one: its id was never stored, and the database may give the same id to another row, which a reload or a later save would then touch.
- **Typed calls only:** hooks run when `save()` / `destroy()` are called on the typed model. A call through a `model&` skips them, as it skips validations. The classic `ar::model` has no callbacks.
- **No cost when unused:** hooks are found at compile time. A model without them sends the same SQL as before, and hooks add no data members, vtable or runtime check.

### Disabling Record Tracking

By default, `typed_model<T>` manages `created_at`, `updated_at`, and `version` columns if they exist. To disable:

```cpp
struct ImportRecord : ar::typed_model<ImportRecord, false> {
    // No automatic timestamp or version management
};
```

See [Timestamps and Locking](timestamps_and_locking.md) for details.

---

## Dirty Tracking

Both model styles track which attributes have been modified since the last load or save. Only dirty attributes are included in UPDATE statements.

### Classic Model

```cpp
User user;
user.set("name", "Alice");

user.is_dirty();                       // true
user.attribute_is_dirty("name");       // true
user.dirty_attributes();               // {"name"}

user.save();
user.is_dirty();                       // false
```

Every call to `set()` marks that attribute as dirty. `save()` clears the dirty set on success.

### Typed Model

`typed_model<T>` uses snapshot-based dirty detection. After a query result or save, a snapshot of all member values is taken. On the next `save()`, each member is compared against its snapshot — only members that actually changed are marked dirty.

```cpp
auto user = ar::query<User>().find(1);
// Snapshot taken: {id: 1, name: "Alice", email: "alice@example.com"}

user.name = "Alice";  // same value — NOT dirty
user.email = "new@example.com";  // different value — dirty

user.save();
// UPDATE `users` SET `email` = ? WHERE `id` = ?
// Only email is in the SET clause
```

---

## Primary Key Immutability

Once a record is persisted (loaded from the database or saved), its primary key cannot be changed. Attempting to do so throws `ex::readonly`:

```cpp
auto user = ar::query<User>().find(1);
user.set("id", 999);  // throws ex::readonly
```

For `typed_model<T>`, the check happens during `sync_to_attributes()` when `save()` is called:

```cpp
auto user = ar::query<User>().find(1);
user.id = 999;
user.save();  // throws ex::readonly
```

This prevents accidental primary key corruption. On a new (unsaved) record the check does not apply, but the primary key is not written either: the insert leaves it out, and the record takes the key the database generates.

**Do not set the key of a new record yourself.** If the database reports no generated key, for example for a MySQL table without `AUTO_INCREMENT`, the record keeps the key you set even if the inserted row has a different key, and a later `save()` or `destroy()` can reach another row. Discard such a record. PostgreSQL and SQLite are not affected: the insert returns the key.

---

## Read-Only Mode

Mark a model as read-only to prevent writes:

```cpp
auto user = ar::query<User>().find(1);
user.readonly(true);

user.save();     // throws ex::readonly
user.destroy();  // throws ex::readonly
```

Check the flag with `user.is_readonly()`. On a typed model, the check comes before any [callback](#callbacks).

---

## Transactions

`ar::transaction` (`<activerecord/transaction.h>`) groups saves so that either all of them are kept or none are. It begins a transaction on the default connection (or the connection you pass), and rolls back when it goes out of scope unless you call `commit()`:

```cpp
{
    Account from = ar::query<Account>().find(1);
    Account to = ar::query<Account>().find(2);
    ar::transaction tx;
    from.balance -= 100;
    to.balance += 100;
    if (from.save() && to.save()) {
        tx.commit();
    }
} // without commit(), both updates are rolled back here
```

`save()` returns `false` without throwing when validation fails, so commit only when every save succeeded. The rollback is attempted when the transaction leaves its scope without a successful `commit()`, whether because a save returned `false` or because one threw. An error from that rollback is not reported.

- **Ending it early:** `rollback()` ends the transaction at once. Calling `commit()` or `rollback()` again does nothing.
- **Nesting:** there are no nested transactions or savepoints. Starting a second transaction while one is open on the same connection throws `ex::activerecord` and leaves the open one as it was.
- **After a database error:** let the exception leave the scope, so that the transaction rolls back, and then retry the whole transaction if that makes sense, but never when the message says that the work was committed (possible on SQL Server). The server may already have rolled everything back (after a deadlock, for example); when the adapter detects that, `commit()` throws instead of reporting success (see [Adapters](adapters.md#when-the-server-ends-a-transaction)).
- **After a failed `commit()`:** the exception is the answer. Do not call `commit()` again to find out whether it worked. The one useful retry is SQLite's "database is locked", which leaves the transaction open.
- **Ended by something else:** if the transaction has already ended (MySQL commits it on DDL) and a newer one has begun on the connection, the old `ar::transaction` leaves the newer one alone: its `commit()` and `rollback()` throw, and its destructor does nothing.
- **Copying:** a transaction cannot be copied or moved.
- **Table creation:** inside a transaction, the database's rules for DDL apply (see [Creating Tables](tables.md#how-create_table-works)).
- **The connection API:** `begin_transaction()`, `commit()` and `rollback()` on a connection do the same without the automatic rollback (see [Adapters](adapters.md#transactions)).
