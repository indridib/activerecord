# Supported Versions and Thread Safety

## Supported Versions

ActiveRecord for C++ requires **C++23**. "Supported" means tested: every combination below passes the [hardening checks](hardening.md) before a release. The compilers must be at least the versions listed (GCC 14+, Clang 18+), since older ones lack C++23 features the library uses; newer ones are not tested. No minimum database server versions are claimed: older servers may work, but they are not tested.

| Platform | Compilers | Databases tested | Linking |
|----------|-----------|------------------|---------|
| Windows 11 | MSVC (Visual Studio 2022) | SQLite (vcpkg), SQL Server 2025 through ODBC Driver 17 for SQL Server, MySQL 8.0, PostgreSQL 16 | Static library; static runtime (`x64-windows-static`) or dynamic runtime (`x64-windows`) |
| Ubuntu 24.04 | GCC 14, Clang 18 with libstdc++ | SQLite (vcpkg), MySQL 8.0, PostgreSQL 16 | Static library |

- The server versions are the ones the release checks ran against, read from the servers themselves. On Windows the MySQL and PostgreSQL tests run against the same servers as on Ubuntu, in WSL.
- SQL Server on Linux (unixODBC) is compiled and analyzed by clang-tidy, but its tests are not run. unixODBC must use a 2-byte `SQLWCHAR` (its default); a build with `SQL_WCHART_CONVERT` does not compile.
- The SQLite, MySQL and PostgreSQL client libraries come from the bundled vcpkg revision, the commit of the repository's `vcpkg` submodule. The [overlay port](../README.md#installing-with-vcpkg) does not choose your vcpkg baseline: with it, your own vcpkg revision supplies them.
- Other platforms and compilers, including MinGW, are not supported. See [Compilers](compilers.md) for building with each compiler.

## Thread Safety

The library has no locking of its own. It is safe to use from several threads under these rules:

- **Configuration:** set up `ar::config` completely before starting threads, and do not change it while they run.
- **Connections:** a connection, with every statement and transaction on it, belongs to one thread at a time. Different connection names can share one connection object, so it is the object that counts, not the name.
- **Queries, typed models and `ar::transaction`** use the default connection; only a classic `ar::model` or a transaction given a connection can use another. Threads that use them at the same time share that connection, so they need one lock held across all their database work, transactions included. A transaction belongs to its connection: another thread's queries on that connection run inside it and are committed or rolled back with it. Threads that each use a classic model on its own connection need no lock.
- **Model objects and queries** are not shared between threads. Different threads can use different objects of the same model class.
