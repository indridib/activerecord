# Attributes

An `attribute` is the value type used throughout the library. It wraps a `std::variant` that can hold a string, integer, double, bool, datetime, or null.

---

## Attribute Types

| Type | Enum | Stored As |
|------|------|-----------|
| Null | `type_null` | `std::monostate` |
| String | `type_string` | `std::string` |
| Integer | `type_integer` | `int64_t` |
| Decimal | `type_decimal` | `double` |
| Boolean | `type_bool` | `bool` |
| Date/Time | `type_date` | `ar::datetime` |

Check the type at runtime:

```cpp
ar::attribute value = "hello";

value.type();     // ar::type_string
value.is_null();  // false
```

---

## Creating Attributes

`attribute` has implicit constructors from all common types. You rarely need to write `attribute(...)` explicitly:

```cpp
ar::attribute a1 = "hello";           // string
ar::attribute a2 = 42;               // integer (int → int64_t)
ar::attribute a3 = 3.14;             // decimal
ar::attribute a4 = true;             // bool
ar::attribute a5 = ar::datetime::now(); // datetime
ar::attribute a6;                     // null
```

This is why `model::set()` accepts values directly:

```cpp
user.set("name", "Alice");     // no wrapping needed
user.set("age", 30);
user.set("active", true);
user.set("joined", ar::datetime::now());
user.set("nickname", ar::attribute());  // explicit NULL
```

`const char*` with `nullptr` creates a null attribute:

```cpp
ar::attribute null_val(nullptr);  // type_null, not type_string
```

---

## Reading Attributes

### Type-Safe Getters

Each getter returns the value, or throws `std::bad_variant_access` if the type does not fit:

```cpp
ar::attribute name = "Alice";

name.as_string();   // "Alice"
name.as_integer();  // throws — it's a string, not an integer
```

| Method | Returns | Accepts |
|--------|---------|---------|
| `as_string()` | `std::string` | string |
| `as_integer()` | `int64_t` | integer, bool (1 or 0), double without a fraction and within the 64-bit range |
| `as_real()` | `double` | double, integer (rounded beyond 2^53), bool (1 or 0) |
| `as_bool()` | `bool` | bool, integer, double (0 is false) |
| `as_date()` | `ar::datetime` | datetime, integer, string, null — see below |

Bools and numbers convert because databases return the same column differently: a bool column is an integer on SQLite and MySQL, and a whole number in a `NUMERIC` column is an integer on SQLite and a double elsewhere. You can also save a bool to an integer column. For a string that holds a number, or to drop a fraction, use [`as_numeric()`](#conversion-methods).

`as_date()` is lenient about the stored type. It accepts a `datetime`, an integer (Unix timestamp) or a string, which it parses; a string it cannot parse throws `std::invalid_argument`. Parsing does not check the calendar: `"2024-02-31"` becomes 2024-03-02. An empty string and null return a default `datetime` without throwing: its `timestamp()` is 0 and its `to_string()` is empty. A bool or double throws `std::invalid_argument`:

```cpp
ar::attribute ts = int64_t(1718451000);
ts.as_date();  // datetime from Unix timestamp

ar::attribute ds = "2024-06-15 14:30:00";
ds.as_date();  // datetime parsed from string
```

### Conversion Methods

These convert across types instead of requiring an exact match:

**`to_string()`** — converts any type to its string representation:

```cpp
ar::attribute age = 30;
age.to_string();  // "30"

ar::attribute flag = true;
flag.to_string();  // "1"

ar::attribute null_val;
null_val.to_string();  // ""
```

**`as_numeric()`** — converts to `int64_t`:

```cpp
ar::attribute pi = 3.14;
pi.as_numeric();  // 3 (truncated)

ar::attribute flag = true;
flag.as_numeric();  // 1

ar::attribute null_val;
null_val.as_numeric();  // 0

ar::attribute str = "42";
str.as_numeric();  // 42 (parsed)
```

`as_numeric()` throws `std::invalid_argument` on empty strings or unconvertible values, and `std::out_of_range` for a number outside the `int64_t` range, including a NaN or too large floating-point value.

---

## NULL Handling

Check for null before accessing the value:

```cpp
ar::attribute value = user.get("nickname");

if (value.is_null()) {
    std::cout << "no nickname set\n";
} else {
    std::cout << value.as_string() << '\n';
}
```

Create a NULL attribute:

```cpp
ar::attribute null_val;           // default constructor
ar::attribute also_null(nullptr); // const char* nullptr
```

---

## Attribute Collections

Two collection types are used throughout the library:

<!-- doc-example: skip — lists the two collection types, not code -->
```cpp
ar::attribute_map   // std::map<std::string, attribute> — column name → value
ar::attribute_vector // std::vector<attribute> — ordered list (bind values)
```

`attribute_map` is what each model instance stores internally. `attribute_vector` is used for query bind values and parameter lists.

---

## datetime

`ar::datetime` is a lightweight date/time class backed by a Unix timestamp.

### Creating

```cpp
ar::datetime now = ar::datetime::now();
ar::datetime epoch;                        // 1970-01-01 00:00:00
ar::datetime ts(1718451000);               // from time_t
ar::datetime parsed("2024-06-15 14:30:00"); // from string
ar::datetime components(2024, 6, 15, 14, 30, 0);  // year, month, day, hour, min, sec
```

Month is 1-based (January = 1). Hour/minute/second default to 0.

### Formatting

```cpp
ar::datetime dt(2024, 6, 15, 14, 30, 0);

dt.to_string();       // "2024-06-15 14:30:00"
dt.to_date_string();  // "2024-06-15"
dt.to_time_string();  // "14:30:00"
```

### Components

```cpp
dt.year();    // 2024
dt.month();   // 6
dt.day();     // 15
dt.hour();    // 14
dt.minute();  // 30
dt.second();  // 0
```

### Comparison

All comparison operators are supported, based on the underlying timestamp:

```cpp
ar::datetime a(2024, 1, 1);
ar::datetime b(2024, 6, 15);

a < b;   // true
a == b;  // false
```

### Database Storage and Time Zones

This is the reference for how dates are stored and read; other pages link here.

**Storage.** Every adapter writes a `datetime` as a Unix timestamp, so store it in an integer column: INTEGER on SQLite, BIGINT on MySQL, PostgreSQL and SQL Server. `create_table` makes such columns for `datetime` members. `as_date()` and `datetime` members of `typed_model<T>` convert the integer back.

**Native date/time columns** (DATE, DATETIME, TIMESTAMP and similar, and SQL Server `datetimeoffset`) on MySQL, PostgreSQL and SQL Server can be read: their values arrive as `datetime`. A `datetime` holds the years 1970 to 9999, so reading an earlier value, such as SQL Server's `1900-01-01` default, throws `std::invalid_argument` on every adapter. Time-of-day columns (MySQL `TIME`, PostgreSQL `time`/`timetz`, SQL Server `time`) arrive as strings, exactly as the server sends them, as in PHP ActiveRecord: a time of day, or a MySQL `TIME` duration, is not a point in time. Writing a `datetime` to them is not supported. The library sends the integer, and depending on the server and its settings, the server may convert it, warn, or reject it. On SQL Server, `TIMESTAMP` is a row version, not a date. SQLite has no native date/time type: a column declared DATETIME stores the integer timestamp and reads back as `datetime`, and date text in it is parsed.

**Time zones.** A `datetime`'s components (year to second, `to_string()` and the constructors) are in the process's local time zone. Reading a native column gives wall-clock components, which are interpreted in that local zone:

- MySQL `DATETIME`, PostgreSQL `timestamp` (without time zone) and SQL Server `datetime`/`datetime2` carry no zone; their components are used as they are.
- MySQL `TIMESTAMP` and PostgreSQL `timestamptz` are rendered by the server in the database session's time zone, and any offset in the text is dropped, as it is for SQL Server `datetimeoffset`. If the session zone differs from the process's, the resulting instant can differ.
- In the hour repeated when daylight saving time ends, a wall-clock time is ambiguous, so the instant read back may be an hour off.

Integer columns avoid all of this: they store the instant itself.
