# ActiveRecord for C++

A C++ implementation of the [Active Record pattern](https://en.wikipedia.org/wiki/Active_record_pattern), influenced by [Ruby on Rails](https://guides.rubyonrails.org/active_record_basics.html) and [PHP ActiveRecord](https://github.com/jpfuentes2/php-activerecord).

> **Status:** stable (1.0.1). Breaking API changes wait for a new major version. Tested on Windows (MSVC) and Linux (GCC, Clang); see [Supported Versions](docs/support.md).

## Overview

ActiveRecord maps database rows to C++ objects. Each model knows its table and can query, insert, update, and delete itself — keeping domain data and persistence logic together instead of scattering raw SQL across your codebase.

The library offers two model styles: a classic dynamic model with string-based attribute access, and a `typed_model<T>` with direct struct member access. Both share the same query engine, adapter layer, and auto-managed timestamps and optimistic locking.

**Language standard:** C++23 (designed with C++26 reflection in mind)

## Features

- **Multi-database support** — SQLite, MySQL, PostgreSQL, and MS-SQL Server
- **Two model styles** — dynamic `model` (string-based) and `typed_model<T>` (direct member access via CRTP)
- **Lazy query iteration** — models built one row at a time, early termination supported
- **`std::optional` results** — `first()` returns optional, `first_or_throw()` for strict access
- **`std::ranges` compatible** — compose queries with views and pipelines
- **Auto-timestamps & optimistic locking** — convention-based `created_at`, `updated_at`, `version`
- **Parameter binding** — values are bound, never spliced into SQL, on every adapter. Pass untrusted input through `?` placeholders; `where()` fragments themselves are written as SQL
- **Type-safe attribute system** — string, integer, float, bool, datetime, null; dates are stored as Unix timestamps and read in local time (see [Database Storage and Time Zones](docs/attributes.md#database-storage-and-time-zones))
- **Dirty tracking** — only changed attributes are included in UPDATE statements
- **Typed model validations** — declarative rules with per-attribute error collection
- **Table creation** — `create_table<T>()` builds the table from a typed model, with column types, defaults, indexes and foreign keys
- **Relationships** — `belongs_to`, `has_many`, `has_one` and `build` between typed models, following their foreign keys; `preload` and `preload_children` load the related records of many records with one query per 1000 ids
- **Lifecycle callbacks** — `before_save`, `after_create`, `before_destroy` and seven more, as plain member functions of a typed model; a `before_*` hook can cancel, and models without hooks pay nothing
- **Transactions** — an RAII `ar::transaction` that rolls back unless committed, on every adapter
- **Cross-platform** — Windows (MSVC, static linking), Linux (GCC, Clang)
- **Comprehensive test suite** — unit and integration tests via GoogleTest

## Quick Start

vcpkg is included as a Git submodule — no separate installation needed.

**1. Clone with submodules:**
```bash
git clone --recurse-submodules https://github.com/indridib/activerecord.git
cd activerecord
```

**2. Setup (bootstraps vcpkg):**
```bash
# Windows
.\setup.bat

# Linux
chmod +x setup.sh && ./setup.sh
```

**3. Build and test:**
```bash
# Windows
.\build.bat

# Linux
chmod +x build.sh && ./build.sh

# Or manual CMake (Windows and Linux)
cmake -B build -DAR_BUILD_TESTS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

**4. Run examples:**
```bash
# Windows
.\build\examples\Release\sqlite_example.exe
.\build\examples\Release\typed_model_showcase.exe

# Linux
./build/examples/sqlite_example
./build/examples/typed_model_showcase
```

SQLite3 installs via the `vcpkg.json` manifest; GoogleTest is downloaded by CMake when tests are enabled.

## Installing with vcpkg

To use the library in your own project, install it with vcpkg through the overlay port in [ports/activerecord](ports/activerecord). The port is not in the official vcpkg registry yet. Take `ports/` from the `main` branch: soon after each release it names that release, while the port inside a release tag names the release before it.

```bash
git clone https://github.com/indridib/activerecord.git    # only ports/ is used

# Windows (MSVC)
vcpkg install "activerecord[mysql]" --overlay-ports=activerecord/ports --triplet x64-windows-static
# Linux
vcpkg install "activerecord[mysql]" --overlay-ports=activerecord/ports
```

On Windows the `mysql` feature needs a port that names 1.0.1 or later.

In manifest mode, add `activerecord` to your `vcpkg.json` (for example `{ "name": "activerecord", "features": ["mysql"] }`) and list the port directory in `vcpkg-configuration.json`:

```json
{ "overlay-ports": [ "../activerecord/ports" ] }
```

Then in CMake:

```cmake
find_package(activerecord CONFIG REQUIRED)
target_link_libraries(app PRIVATE activerecord::activerecord)
```

| Feature | Adapter | Platforms |
|---------|---------|-----------|
| `sqlite` (default) | SQLite | Windows, Linux |
| `mysql` | MySQL (`libmysql`) | Windows, Linux |
| `postgresql` | PostgreSQL (`libpq`) | Windows, Linux |
| `mssql` | MS-SQL Server (system ODBC) | Windows |

- The library is always built static. Supported triplets: `x64-windows-static`, `x64-windows` and `x64-linux`.
- With MSVC, your project's runtime must match the triplet. For `x64-windows-static` set `CMAKE_MSVC_RUNTIME_LIBRARY` to `MultiThreaded$<$<CONFIG:Debug>:Debug>` before your first target; `x64-windows` uses CMake's default (`/MD`).
- vcpkg builds with the newest Visual Studio it finds, and your project must link with a toolset at least that new. If a newer Visual Studio is installed next to VS 2022, either build your project with it, or set the environment variable `VCPKG_VISUAL_STUDIO_PATH` to the VS 2022 installation before `vcpkg install`.
- On Linux, vcpkg builds with the default `c++`, which must be GCC 14+ or Clang 18+. Otherwise set `CXX`, for example `CXX=g++-14`.

## Database Adapters

| Adapter | Backend | Default |
|---------|---------|---------|
| **SQLite** | Embedded, zero configuration | Yes |
| **MySQL** | `libmysqlclient` | No |
| **PostgreSQL** | `libpq` | No |
| **MS-SQL Server** | ODBC | No |

Enable adapters with CMake flags: `-DAR_MYSQL=ON`, `-DAR_POSTGRES=ON`, `-DAR_MSSQL=ON`.

## Usage

A quick taste of both model styles. For full details, see the [documentation](docs/).

### Classic Model

<!-- doc-example: file -->
```cpp
#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/config.h>
#include <activerecord/model.h>
#include <activerecord/schema.h>
#include <activerecord/sql_builder.h>
#include <iostream>

class User : public ar::model {
  public:
    static constexpr std::string_view st_table_name() { return "users"; }
    static constexpr std::string_view st_primary_key() { return "id"; }
    User() : model(st_table_name(), st_primary_key()) {}
};

int main() {
    ar::config::instance().set_connections({ { "default", std::make_shared<ar::sqlite_adapter>("app.db") } }, "default");

    // The classic model does not describe its columns, so its table is described by hand (see docs/tables.md)
    ar::create_table({ .name = "users",
                       .primary_key = "id",
                       .columns = { { .name = "id" },
                                    { .name = "name", .type = ar::column_type::string, .length = 100 },
                                    { .name = "email", .type = ar::column_type::string, .length = 255 } } },
                     { .if_not_exists = true });

    User alice;
    alice.set("name", "Alice");
    alice.set("email", "alice@example.com");
    alice.save();

    auto user = ar::query<User>().where("name = ?", "Alice").first_or_throw();
    std::cout << user.get("name").as_string() << '\n';
}
```

### typed_model\<T\>

<!-- doc-example: file -->
```cpp
#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/config.h>
#include <activerecord/schema.h>
#include <activerecord/sql_builder.h>
#include <activerecord/typed_model.h>

struct User : ar::typed_model<User> {
    static constexpr auto table_name{"users"};
    static constexpr auto primary_key{"id"};

    std::int64_t id{};
    std::string name{};
    std::string email{};

    static constexpr auto columns() {
        return ar::columns(
            ar::col<&User::id>("id"),
            ar::col<&User::name>("name"),
            ar::col<&User::email>("email")
        );
    }
};

int main() {
    ar::config::instance().set_connections({ { "default", std::make_shared<ar::sqlite_adapter>("app.db") } }, "default");
    ar::create_table<User>({ .if_not_exists = true });   // the table comes from columns()

    User bob;
    bob.name = "Bob";
    bob.email = "bob@example.com";
    bob.save();                                          // bob.id is set by the insert

    auto user = ar::query<User>().find(bob.id);
    user.email = "new@example.com";
    user.save();
}
```

See the [documentation](docs/) for the full query API, validations, timestamps, optimistic locking, serialization, and more.

## Building & Testing

### Prerequisites

- CMake 3.20+
- C++23 compiler:
  - **MSVC**: Visual Studio 2022 (Windows)
  - **GCC** 14+ (Linux)
  - **Clang** 18+ (Linux)

  These are the tested combinations; see [Supported Versions](docs/support.md#supported-versions) for platforms and database servers, and [Thread Safety](docs/support.md#thread-safety).
- Git

### Running Tests

```bash
cmake -B build -DAR_BUILD_TESTS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure

# Unit tests only
ctest --test-dir build -C Release -R AllUnitTests --output-on-failure
```

### Sanitizer Builds (GCC/Clang)

```bash
cmake -B build-sanitized -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=g++ \
  -DAR_BUILD_TESTS=ON \
  -DAR_SQLITE=ON \
  -DAR_SANITIZE_ADDRESS=ON \
  -DAR_SANITIZE_UNDEFINED=ON

cmake --build build-sanitized
export ASAN_OPTIONS=halt_on_error=1:detect_leaks=1
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
ctest --test-dir build-sanitized --output-on-failure
```

Use `-DCMAKE_CXX_COMPILER=clang++` for Clang. The `UBSAN_OPTIONS` setting is required: without `halt_on_error=1`, UBSan only prints a report and the tests still pass.

### Hardening Checks

Compiler warnings and clang-tidy findings are errors in every build. [docs/hardening.md](docs/hardening.md) is the runbook for the full set of pre-release checks: MSVC, GCC and Clang builds, clang-tidy, ASan + UBSan, and compiling the C++ examples in the docs. It also logs every waived finding.

## Conventions

Following Active Record conventions:

| Concept | Convention | Example |
|---------|-----------|---------|
| **Model class** | Singular, PascalCase | `BookClub` |
| **Database table** | Plural, snake_case | `book_clubs` |
| **Primary key** | `id` by default | `id INTEGER PRIMARY KEY` |
| **Foreign key** | `{singular_table}_id` | `item_id`, `order_id` |

## Roadmap

- **Validation:** uniqueness checks, validation contexts (`on_create`/`on_update`), and richer custom validators.

- **Migrations:** versioned schema changes and `ALTER TABLE` on top of the table creation in 0.10.0.

- **Package managers:** after the vcpkg overlay port, the official vcpkg registry after 1.0. Conan support may follow later.

- **Indexed storage:** migrate internal storage from `std::map<string, attribute>` to `std::vector<attribute>` with a shared column index, reducing per-instance memory and enabling bitset-based dirty tracking.

- **Thread-safe transactions:** `ar::transaction` works on the shared connection, so another thread's queries on that connection run inside the same transaction and are committed or rolled back with it (see [Thread Safety](docs/support.md#thread-safety)). Typed models could get their own connection per thread, or a transaction could be tied to the thread that started it.

- **After 1.0, if worthwhile — reflection:** a `reflected_model<T>` that discovers struct members by itself, so most of the `columns()` mapping goes away. This would wait for C++26 reflection on all supported compilers, and happen only if users need it. `typed_model<T>` with `columns()` stays the supported model.

## Contributing

Issues and pull requests are welcome; see [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in [CHANGELOG.md](CHANGELOG.md).

## Security

Please report vulnerabilities privately; see [SECURITY.md](SECURITY.md).

## License

MIT — see [LICENSE](LICENSE) for details.
