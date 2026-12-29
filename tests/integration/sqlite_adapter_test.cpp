// ============================================================================
// sqlite_adapter_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Integration tests for SQLite adapter
//

#include <activerecord/activerecord.h>
#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/config.h>
#include <activerecord/model.h>
#include <activerecord/transaction.h>
#include <activerecord/typed_model.h>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace ar;

// ==============================================================================
// Test Fixture
// ==============================================================================

class SQLiteAdapterTest : public ::testing::Test {
  protected:
	void SetUp() override {
		// Create in-memory database for testing
		adapter = std::make_shared<sqlite_adapter>(":memory:");

		// Create test table
		adapter->query("CREATE TABLE users ("
					   "id INTEGER PRIMARY KEY AUTOINCREMENT, "
					   "name TEXT NOT NULL, "
					   "age INTEGER, "
					   "email TEXT, "
					   "active BOOLEAN, "
					   "score REAL"
					   ")",
					   {});
	}

	void TearDown() override { adapter.reset(); }

	std::shared_ptr<sqlite_adapter> adapter;
};

// ==============================================================================
// Connection Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, ConnectionSucceeds) {
	EXPECT_NE(nullptr, adapter);
}

TEST(SQLiteAdapterConnectionTest, InvalidPathThrows) {
	// Try to open a database in a non-existent directory
	EXPECT_THROW(sqlite_adapter("/nonexistent/path/database.db"), ex::activerecord);
}

// ==============================================================================
// INSERT Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, InsertSingleRow) {
	attribute_vector values = { "John Doe", 30, "john@example.com", true, 95.5 };

	auto stmt = adapter->query("INSERT INTO users (name, age, email, active, score) VALUES (?, ?, ?, ?, ?)", values);

	EXPECT_NE(nullptr, stmt);
	EXPECT_EQ(1u, stmt->affected_rows());
}

TEST_F(SQLiteAdapterTest, InsertMultipleRows) {
	for (int i = 0; i < 5; i++) {
		attribute_vector values = { "User " + std::to_string(i), 20 + i, "user" + std::to_string(i) + "@example.com" };

		adapter->query("INSERT INTO users (name, age, email) VALUES (?, ?, ?)", values);
	}

	// Verify count
	auto stmt = adapter->query("SELECT COUNT(*) as count FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(5, attrs["count"].as_integer());
}

// ==============================================================================
// SELECT Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, SelectAllRows) {
	// Insert test data
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Alice", 25 });
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Bob", 30 });

	// Select all
	auto stmt = adapter->query("SELECT * FROM users ORDER BY id", {});

	// First row
	EXPECT_TRUE(stmt->fetch());
	attribute_map attrs1;
	stmt->get_attributes(attrs1);
	EXPECT_EQ("Alice", attrs1["name"].as_string());
	EXPECT_EQ(25, attrs1["age"].as_integer());

	// Second row
	EXPECT_TRUE(stmt->fetch());
	attribute_map attrs2;
	stmt->get_attributes(attrs2);
	EXPECT_EQ("Bob", attrs2["name"].as_string());
	EXPECT_EQ(30, attrs2["age"].as_integer());

	// No more rows
	EXPECT_FALSE(stmt->fetch());
}

TEST_F(SQLiteAdapterTest, SelectWithWhere) {
	// Insert test data
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Alice", 25 });
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Bob", 30 });
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Charlie", 35 });

	// Select with WHERE clause
	auto stmt = adapter->query("SELECT * FROM users WHERE age > ?", { 26 });

	int count = 0;
	while (stmt->fetch()) {
		count++;
	}

	EXPECT_EQ(2, count); // Bob and Charlie
}

// ==============================================================================
// Parameter Binding Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, BindIntegerParameter) {
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Test", 42 });

	auto stmt = adapter->query("SELECT age FROM users WHERE name = ?", { "Test" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(42, attrs["age"].as_integer());
}

TEST_F(SQLiteAdapterTest, BindStringParameter) {
	adapter->query("INSERT INTO users (name) VALUES (?)", { "Test User" });

	auto stmt = adapter->query("SELECT name FROM users WHERE name = ?", { "Test User" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ("Test User", attrs["name"].as_string());
}

TEST_F(SQLiteAdapterTest, BindNullParameter) {
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Test", attribute() });

	auto stmt = adapter->query("SELECT age FROM users WHERE name = ?", { "Test" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_TRUE(attrs["age"].is_null());
}

TEST_F(SQLiteAdapterTest, BindBoolParameter) {
	adapter->query("INSERT INTO users (name, active) VALUES (?, ?)", { "Test", true });

	auto stmt = adapter->query("SELECT active FROM users WHERE name = ?", { "Test" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(1, attrs["active"].as_integer()); // SQLite stores bool as int
}

TEST_F(SQLiteAdapterTest, BindDoubleParameter) {
	adapter->query("INSERT INTO users (name, score) VALUES (?, ?)", { "Test", 98.7 });

	auto stmt = adapter->query("SELECT score FROM users WHERE name = ?", { "Test" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_DOUBLE_EQ(98.7, attrs["score"].as_real());
}

TEST_F(SQLiteAdapterTest, BindMultipleParameters) {
	adapter->query("INSERT INTO users (name, age, email) VALUES (?, ?, ?)", { "Test", 25, "test@example.com" });

	auto stmt = adapter->query("SELECT * FROM users WHERE name = ? AND age = ?", { "Test", 25 });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ("test@example.com", attrs["email"].as_string());
}

// ==============================================================================
// UPDATE Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, UpdateRow) {
	// Insert
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "John", 30 });

	// Update
	auto update_stmt = adapter->query("UPDATE users SET age = ? WHERE name = ?", { 31, "John" });
	EXPECT_EQ(1u, update_stmt->affected_rows());

	// Verify
	auto stmt = adapter->query("SELECT age FROM users WHERE name = ?", { "John" });
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(31, attrs["age"].as_integer());
}

TEST_F(SQLiteAdapterTest, UpdateNonMatchingRowHasZeroAffectedRows) {
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "John", 30 });

	auto update_stmt = adapter->query("UPDATE users SET age = ? WHERE name = ?", { 31, "NoMatch" });
	EXPECT_EQ(0u, update_stmt->affected_rows());
}

// ==============================================================================
// DELETE Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, DeleteRow) {
	// Insert
	adapter->query("INSERT INTO users (name) VALUES (?)", { "ToDelete" });
	adapter->query("INSERT INTO users (name) VALUES (?)", { "ToKeep" });

	// Delete
	auto delete_stmt = adapter->query("DELETE FROM users WHERE name = ?", { "ToDelete" });
	EXPECT_EQ(1u, delete_stmt->affected_rows());

	// Verify count
	auto stmt = adapter->query("SELECT COUNT(*) as count FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(1, attrs["count"].as_integer());
}

TEST_F(SQLiteAdapterTest, SelectHasZeroAffectedRows) {
	auto insert_stmt = adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Alice", 25 });
	EXPECT_EQ(1u, insert_stmt->affected_rows());

	auto select_stmt = adapter->query("SELECT * FROM users WHERE name = ?", { "Alice" });
	EXPECT_EQ(0u, select_stmt->affected_rows());
	EXPECT_TRUE(select_stmt->fetch());
}

// ==============================================================================
// LIMIT/OFFSET Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, LimitClause) {
	std::string sql = "SELECT * FROM users";
	adapter->limit(sql, -1, 5);

	EXPECT_NE(std::string::npos, sql.find("LIMIT 5"));
	EXPECT_EQ(std::string::npos, sql.find("OFFSET"));
}

TEST_F(SQLiteAdapterTest, LimitWithOffset) {
	std::string sql = "SELECT * FROM users";
	adapter->limit(sql, 10, 5);

	EXPECT_NE(std::string::npos, sql.find("LIMIT 5"));
	EXPECT_NE(std::string::npos, sql.find("OFFSET 10"));
}

TEST_F(SQLiteAdapterTest, LimitInQuery) {
	// Insert 10 rows
	for (int i = 0; i < 10; i++) {
		adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "User" + std::to_string(i), 20 + i });
	}

	// Query with LIMIT
	auto stmt = adapter->query("SELECT * FROM users LIMIT 3", {});

	int count = 0;
	while (stmt->fetch()) {
		count++;
	}

	EXPECT_EQ(3, count);
}

// ==============================================================================
// Field Type Conversion Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, IntegerFieldConversion) {
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Test", 42 });

	auto stmt = adapter->query("SELECT age FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(type_integer, attrs["age"].type());
	EXPECT_EQ(42, attrs["age"].as_integer());
}

TEST_F(SQLiteAdapterTest, TextFieldConversion) {
	adapter->query("INSERT INTO users (name) VALUES (?)", { "Test Name" });

	auto stmt = adapter->query("SELECT name FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(type_string, attrs["name"].type());
	EXPECT_EQ("Test Name", attrs["name"].as_string());
}

TEST_F(SQLiteAdapterTest, RealFieldConversion) {
	adapter->query("INSERT INTO users (name, score) VALUES (?, ?)", { "Test", 95.5 });

	auto stmt = adapter->query("SELECT score FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(type_decimal, attrs["score"].type());
	EXPECT_DOUBLE_EQ(95.5, attrs["score"].as_real());
}

TEST_F(SQLiteAdapterTest, NullFieldConversion) {
	adapter->query("INSERT INTO users (name, age) VALUES (?, ?)", { "Test", attribute() });

	auto stmt = adapter->query("SELECT age FROM users", {});
	EXPECT_TRUE(stmt->fetch());

	attribute_map attrs;
	stmt->get_attributes(attrs);
	EXPECT_EQ(type_null, attrs["age"].type());
	EXPECT_TRUE(attrs["age"].is_null());
}

// ==============================================================================
// accepts_limit_and_order_for_update_and_delete Tests
// ==============================================================================

TEST_F(SQLiteAdapterTest, AcceptsLimitForUpdateAndDelete) {
	EXPECT_FALSE(adapter->accepts_limit_and_order_for_update_and_delete());
}

// ==============================================================================
// Errors and the end of a result in fetch()
// ==============================================================================

namespace {
// Error message, or empty when nothing was thrown
template <class F> std::string error_of(F&& action) {
	try {
		std::forward<F>(action)();
	} catch (const ex::activerecord& e) {
		return e.what();
	}
	return {};
}
} // namespace

TEST_F(SQLiteAdapterTest, FetchThrowsOnErrorInTheMiddleOfAResult) {
	for (int i{ 0 }; i < 5; ++i) {
		adapter->query("INSERT INTO users (name) VALUES ('U')");
	}
	// abs() of the smallest integer overflows in row 3
	const auto stmt{ adapter->query(
		"SELECT CASE WHEN id = 3 THEN abs(-9223372036854775807 - 1) ELSE id END AS v FROM users ORDER BY id") };
	EXPECT_TRUE(stmt->fetch());
	EXPECT_TRUE(stmt->fetch());
	const std::string first{ error_of([&] { stmt->fetch(); }) };
	EXPECT_NE(std::string::npos, first.find("integer overflow")) << first;
	EXPECT_EQ(first, error_of([&] { stmt->fetch(); }));

	EXPECT_NO_THROW(adapter->query("SELECT 1")); // outside a transaction nothing is blocked
}

TEST_F(SQLiteAdapterTest, FetchStaysAtTheEnd) {
	const auto empty{ adapter->query("SELECT id FROM users") };
	EXPECT_FALSE(empty->fetch());

	const auto insert{ adapter->query("INSERT INTO users (name) VALUES ('Once')") };
	EXPECT_FALSE(insert->fetch());
	EXPECT_FALSE(insert->fetch());
	EXPECT_FALSE(insert->fetch());
	EXPECT_FALSE(empty->fetch());

	const auto rows{ adapter->query("SELECT id FROM users") };
	EXPECT_TRUE(rows->fetch());
	EXPECT_FALSE(rows->fetch());
	EXPECT_FALSE(rows->fetch());
}

TEST_F(SQLiteAdapterTest, ExecuteAgainStartsOver) {
	const auto stmt{ adapter->query("SELECT 1 AS v") };
	EXPECT_TRUE(stmt->fetch());
	EXPECT_FALSE(stmt->fetch());
	EXPECT_THROW(stmt->execute("SELECT abs(-9223372036854775807 - 1)", {}), ex::activerecord);
	EXPECT_THROW(stmt->fetch(), ex::activerecord);
	stmt->execute("SELECT 2 AS v", {});
	EXPECT_TRUE(stmt->fetch());
	EXPECT_FALSE(stmt->fetch());
}

TEST_F(SQLiteAdapterTest, StatementMayOutliveItsAdapter) {
	adapter->query("INSERT INTO users (name) VALUES ('A')");
	adapter->query("INSERT INTO users (name) VALUES ('B')");
	const auto stmt{ adapter->query("SELECT id FROM users") };
	adapter.reset();
	EXPECT_TRUE(stmt->fetch());
	EXPECT_TRUE(stmt->fetch());
	EXPECT_FALSE(stmt->fetch());
}

TEST_F(SQLiteAdapterTest, StatementCannotRunAgainWithoutItsAdapter) {
	const auto kept{ adapter->query("SELECT 1 AS v UNION ALL SELECT 2") };
	const auto failed{ adapter->query("SELECT 1 AS v") };
	EXPECT_THROW(failed->execute("NOT SQL", {}), ex::activerecord);
	adapter.reset();
	for (statement* stmt : { kept.get(), failed.get() }) {
		try {
			stmt->execute("SELECT 3 AS v", {});
			ADD_FAILURE() << "execute() must throw";
		} catch (const ex::activerecord& e) {
			EXPECT_STREQ(e.what(), "The connection of this statement is closed");
		}
	}
	EXPECT_TRUE(kept->fetch());
	EXPECT_TRUE(kept->fetch());
	EXPECT_FALSE(kept->fetch());
}

// ==============================================================================
// Transactions SQLite ends by itself
// ==============================================================================

TEST_F(SQLiteAdapterTest, ConflictRollbackBlocksTheConnectionUntilRollback) {
	adapter->query("INSERT INTO users (id, name) VALUES (1, 'Before')");
	adapter->query("INSERT INTO users (id, name) VALUES (2, 'Before')");
	const auto cursor{ adapter->query("SELECT id FROM users") };
	EXPECT_TRUE(cursor->fetch());

	adapter->begin_transaction();
	adapter->query("INSERT INTO users (id, name) VALUES (3, 'Lost')");
	const std::string original{ error_of(
		[&] { adapter->query("INSERT OR ROLLBACK INTO users (id, name) VALUES (1, 'Duplicate')"); }) };
	EXPECT_NE(std::string::npos, original.find("UNIQUE")) << original;

	for (int i{ 0 }; i < 2; ++i) {
		EXPECT_THROW(adapter->query("INSERT INTO users (id, name) VALUES (4, 'Outside')"), ex::activerecord);
		EXPECT_THROW(cursor->execute("INSERT INTO users (id, name) VALUES (5, 'Outside')", {}), ex::activerecord);
		EXPECT_THROW(cursor->fetch(), ex::activerecord);
		EXPECT_THROW(adapter->begin_transaction(), ex::activerecord);
		EXPECT_THROW(adapter->commit(), ex::activerecord);
	}

	EXPECT_NO_THROW(adapter->rollback());
	adapter->begin_transaction();
	adapter->query("INSERT INTO users (id, name) VALUES (6, 'After')");
	adapter->commit();

	const auto stmt{ adapter->query("SELECT group_concat(id, ',') AS ids FROM (SELECT id FROM users ORDER BY id)") };
	attribute_map row;
	ASSERT_TRUE(stmt->fetch());
	stmt->get_attributes(row);
	EXPECT_EQ("1,2,6", row.at("ids").as_string());
}

TEST_F(SQLiteAdapterTest, ConflictAbortKeepsTheTransaction) {
	adapter->begin_transaction();
	adapter->query("INSERT INTO users (id, name) VALUES (1, 'Kept')");
	EXPECT_THROW(adapter->query("INSERT OR ABORT INTO users (id, name) VALUES (1, 'Duplicate')"), ex::activerecord);
	adapter->query("INSERT INTO users (id, name) VALUES (2, 'Kept')");
	adapter->commit();

	const auto stmt{ adapter->query("SELECT id FROM users") };
	EXPECT_TRUE(stmt->fetch());
	EXPECT_TRUE(stmt->fetch());
	EXPECT_FALSE(stmt->fetch());
}

TEST(SQLiteTransactionTest, BusyCommitCanBeRetried) {
	const auto file{ std::filesystem::temp_directory_path() / "ar_busy_commit_test.sqlite" };
	std::filesystem::remove(file);
	{
		const auto writer{ std::make_shared<sqlite_adapter>(file.string()) };
		writer->query("CREATE TABLE t (id INTEGER PRIMARY KEY)");
		writer->query("INSERT INTO t VALUES (1)");
		writer->query("INSERT INTO t VALUES (2)");

		sqlite_adapter reader{ file.string() };
		auto open_read{ reader.query("SELECT id FROM t") }; // its shared lock blocks the commit
		transaction tx{ writer };
		writer->query("INSERT INTO t VALUES (3)");
		EXPECT_THROW(tx.commit(), ex::activerecord);
		open_read.reset();
		EXPECT_NO_THROW(tx.commit());

		const auto stmt{ reader.query("SELECT id FROM t WHERE id = 3") };
		EXPECT_TRUE(stmt->fetch());
	}
	std::filesystem::remove(file);
}

// ==============================================================================
// A saved record holds the key that its own INSERT returned
// ==============================================================================

namespace {

class KeyRow : public model {
  public:
	explicit KeyRow(std::string_view primary_key = "id") : model("key_rows", primary_key) {}

	using model::attributes_;
};

template <class Key> struct TypedKeyRow : typed_model<TypedKeyRow<Key>> {
	static constexpr auto table_name{ "key_rows" };
	static constexpr auto primary_key{ "id" };

	Key id{};
	std::string name{};
	int success_hooks{ 0 };

	static constexpr auto columns() {
		return ar::columns(ar::col<&TypedKeyRow::id>("id"), ar::col<&TypedKeyRow::name>("name"));
	}

	void after_create() { ++success_hooks; }
	void after_save() { ++success_hooks; }
};

class SqliteKeyTest : public ::testing::Test {
  protected:
	void SetUp() override { use(std::make_shared<sqlite_adapter>(":memory:")); }
	void TearDown() override { config::instance().set_connections({}, ""); }

	void use(std::shared_ptr<sqlite_adapter> adapter) {
		adapter_ = std::move(adapter);
		config::instance().set_connections({ { "default", adapter_ } }, "default");
	}

	void create_rows(std::string_view key, std::string_view options = "") const {
		adapter_->query("DROP TABLE IF EXISTS key_rows");
		adapter_->query(std::format("CREATE TABLE key_rows (id {}, name TEXT) {}", key, options));
	}

	void insert_raw(std::string_view key, std::string_view name) const {
		adapter_->query(std::format("INSERT INTO key_rows (id, name) VALUES ({}, '{}')", key, name));
	}

	attribute value(const std::string& sql) const {
		const auto stmt{ adapter_->query(sql) };
		attribute_map row;
		if (stmt->fetch()) {
			stmt->get_attributes(row);
		}
		return row.contains("v") ? row.at("v") : attribute{};
	}

	std::int64_t rows(std::string_view name) const {
		return value(std::format("SELECT COUNT(*) AS v FROM key_rows WHERE name = '{}'", name)).as_integer();
	}

	// Changes and deletes a new record; each must reach its own row and leave the neighbor alone
	template <class Row> void expect_only_own_row(Row row, const std::function<void(Row&, const char*)>& rename) const {
		rename(row, "new");
		ASSERT_TRUE(row.save());
		EXPECT_EQ(1, rows("new"));
		rename(row, "changed");
		ASSERT_TRUE(row.save());
		EXPECT_EQ(1, rows("changed"));
		EXPECT_EQ(1, rows("neighbor"));
		EXPECT_TRUE(row.destroy());
		EXPECT_EQ(0, rows("changed"));
		EXPECT_EQ(1, rows("neighbor"));
	}

	void expect_only_own_row() const {
		expect_only_own_row<KeyRow>(KeyRow{}, [](KeyRow& row, const char* name) { row.set("name", name); });
	}

	template <class Row> static void expect_save_warns(Row& row) {
		try {
			row.save();
			ADD_FAILURE() << "save() did not throw";
		} catch (const ex::activerecord& e) {
			const std::string_view message{ e.what() };
			EXPECT_TRUE(message.contains("may already be stored")) << message;
			EXPECT_TRUE(message.contains("do not repeat")) << message;
		}
		EXPECT_FALSE(row.is_new_record());
	}

	// The record has no key and cannot reach any row
	void expect_key_refused() const {
		const std::int64_t neighbors{ rows("neighbor") };
		KeyRow row;
		row.set("id", 1);
		row.set("name", "new");
		expect_save_warns(row);
		EXPECT_FALSE(row.attributes_.contains("id"));
		const std::int64_t stored{ rows("new") };
		row.set("name", "changed");
		EXPECT_ANY_THROW(row.save());
		EXPECT_ANY_THROW(row.destroy());
		EXPECT_EQ(stored, rows("new"));
		EXPECT_EQ(0, rows("changed"));

		TypedKeyRow<std::int64_t> typed;
		typed.name = "typed";
		expect_save_warns(typed);
		EXPECT_EQ(0, typed.success_hooks);
		EXPECT_THROW(typed.save(), ex::readonly);
		EXPECT_EQ(neighbors, rows("neighbor"));
	}

	std::shared_ptr<sqlite_adapter> adapter_{};
};

// A file database, for tests with a second connection
class SqliteFileTest : public SqliteKeyTest {
  protected:
	void SetUp() override {
		std::filesystem::remove(file_);
		use(std::make_shared<sqlite_adapter>(file_.string()));
	}

	void TearDown() override {
		SqliteKeyTest::TearDown();
		adapter_.reset();
		std::filesystem::remove(file_);
	}

	const std::filesystem::path file_{ std::filesystem::temp_directory_path() / "ar_sqlite_key_test.sqlite" };
};

template <class Call> void expect_throws_with(std::string_view text, const Call& call) {
	try {
		call();
		ADD_FAILURE() << "expected an exception with: " << text;
	} catch (const ex::activerecord& e) {
		EXPECT_TRUE(std::string_view{ e.what() }.contains(text)) << e.what();
	}
}

} // namespace

TEST_F(SqliteKeyTest, KeysThatAreNotTheRowidReachOnlyTheirOwnRow) {
	for (const auto& [key, neighbor, options] : std::vector<std::array<std::string, 3>>{
			 { "TEXT PRIMARY KEY DEFAULT 'new'", "'2'", "" },
			 { "TEXT PRIMARY KEY DEFAULT 42", "'2'", "" },
			 { "TEXT PRIMARY KEY DEFAULT (lower(hex(randomblob(16))))", "'2'", "" },
			 { "TEXT PRIMARY KEY DEFAULT 'new'", "'2'", "WITHOUT ROWID" },
			 { "INT PRIMARY KEY DEFAULT 8", "2", "" },
			 { "INT PRIMARY KEY DEFAULT 0", "2", "" },
			 { "INT PRIMARY KEY DEFAULT -5", "2", "" },
			 { "REAL PRIMARY KEY DEFAULT 0.30000000000000004", "0.3", "" },
			 { "NUMERIC PRIMARY KEY DEFAULT '12'", "2", "" },
		 }) {
		SCOPED_TRACE(std::format("{} {}", key, options));
		create_rows(key, options);
		insert_raw(neighbor, "neighbor");
		expect_only_own_row();
	}
}

TEST_F(SqliteKeyTest, TypedKeysReachOnlyTheirOwnRow) {
	create_rows("TEXT PRIMARY KEY DEFAULT 'new'");
	insert_raw("'2'", "neighbor");
	expect_only_own_row<TypedKeyRow<std::string>>({}, [](auto& row, const char* name) { row.name = name; });

	create_rows("INT PRIMARY KEY DEFAULT 8");
	insert_raw("2", "neighbor");
	expect_only_own_row<TypedKeyRow<std::int64_t>>({}, [](auto& row, const char* name) { row.name = name; });

	create_rows("INTEGER PRIMARY KEY AUTOINCREMENT");
	insert_raw("2", "neighbor");
	expect_only_own_row<TypedKeyRow<int>>({}, [](auto& row, const char* name) { row.name = name; });
}

TEST_F(SqliteKeyTest, TypedKeyMemberOfTheWrongKindThrowsBeforeTheHooks) {
	const auto expect_refused = [this](std::string_view key, auto row) {
		SCOPED_TRACE(key);
		create_rows(key);
		row.name = "new";
		expect_save_warns(row);
		EXPECT_EQ(0, row.success_hooks);
		EXPECT_EQ(1, rows("new"));
	};
	expect_refused("INTEGER PRIMARY KEY", TypedKeyRow<std::string>{});
	expect_refused("TEXT PRIMARY KEY DEFAULT '42'", TypedKeyRow<std::int64_t>{});
}

TEST_F(SqliteKeyTest, IgnoresTheRowidOfATrigger) {
	create_rows("INTEGER PRIMARY KEY");
	adapter_->query("CREATE TABLE key_audit (id INTEGER PRIMARY KEY, name TEXT)");
	adapter_->query("INSERT INTO key_audit (id) VALUES (1000)");
	adapter_->query("CREATE TRIGGER t AFTER INSERT ON key_rows BEGIN INSERT INTO key_audit (name) VALUES ('x'); END");
	KeyRow row;
	row.set("name", "new");
	ASSERT_TRUE(row.save());
	EXPECT_EQ(1, row.get("id").as_integer());
}

TEST_F(SqliteKeyTest, UnusableKeysAreRefused) {
	for (const char* key :
		 { "BLOB PRIMARY KEY DEFAULT x'0102'", "INT PRIMARY KEY", "TEXT DEFAULT (CAST(x'610062' AS TEXT))" }) {
		SCOPED_TRACE(key);
		create_rows(key);
		insert_raw("7", "neighbor");
		if (std::string_view{ key }.contains("BLOB")) {
			KeyRow row;
			row.set("name", "new");
			expect_save_warns(row);
			EXPECT_FALSE(row.attributes_.contains("id"));
			EXPECT_ANY_THROW(row.destroy());
			EXPECT_EQ(1, rows("neighbor"));
		} else {
			expect_key_refused();
		}
	}
}

TEST_F(SqliteKeyTest, MinusOneIsRefusedWhateverWasInsertedBefore) {
	adapter_->query("CREATE TABLE rowids (n INTEGER PRIMARY KEY)");
	for (const int rowid : { -1, 7 }) {
		SCOPED_TRACE(rowid);
		create_rows("INT PRIMARY KEY DEFAULT -1", "WITHOUT ROWID"); // its inserts leave last_insert_rowid() alone
		adapter_->query("INSERT INTO rowids VALUES (?)", { rowid });
		const auto last{ adapter_->query("SELECT last_insert_rowid() AS n") };
		attribute_map attributes;
		ASSERT_TRUE(last->fetch());
		last->get_attributes(attributes);
		ASSERT_EQ(rowid, attributes["n"].as_integer());

		KeyRow row;
		row.set("name", "new");
		expect_save_warns(row);
		EXPECT_FALSE(row.attributes_.contains("id"));
		EXPECT_ANY_THROW(row.destroy());
		EXPECT_EQ(1, rows("new"));
	}
}

TEST_F(SqliteKeyTest, IgnoredInsertThrowsAndKeepsNoKey) {
	create_rows("INTEGER PRIMARY KEY");
	insert_raw("1", "neighbor");
	adapter_->query("CREATE TRIGGER t BEFORE INSERT ON key_rows BEGIN SELECT RAISE(IGNORE); END");
	expect_key_refused();
	EXPECT_EQ(0, rows("new"));
}

TEST_F(SqliteKeyTest, ViewWithATriggerThrowsAfterTheInsert) {
	adapter_->query("CREATE TABLE key_table (id INTEGER PRIMARY KEY, name TEXT)");
	adapter_->query("INSERT INTO key_table (name) VALUES ('neighbor')");
	adapter_->query("CREATE VIEW key_rows AS SELECT id, name FROM key_table");
	adapter_->query("CREATE TRIGGER t INSTEAD OF INSERT ON key_rows BEGIN "
					"INSERT INTO key_table (name) VALUES (NEW.name); END");
	expect_key_refused();
	EXPECT_EQ(1, rows("new"));
}

TEST_F(SqliteKeyTest, VirtualTableThrowsAfterTheInsert) {
	try {
		adapter_->query("CREATE VIRTUAL TABLE key_rows USING fts5(name)");
	} catch (const ex::activerecord& e) {
		ASSERT_TRUE(std::string_view{ e.what() }.contains("no such module")) << e.what();
		GTEST_SKIP() << e.what();
	}
	KeyRow row{ "rowid" };
	row.set("name", "new");
	expect_save_warns(row);
	EXPECT_FALSE(row.attributes_.contains("rowid"));
}

TEST_F(SqliteKeyTest, KeyColumnMustExist) {
	create_rows("INTEGER PRIMARY KEY");
	KeyRow row{ "uid" };
	row.set("name", "new");
	expect_throws_with("no such column", [&] { row.save(); });
	EXPECT_TRUE(row.is_new_record());
	EXPECT_EQ(0, rows("new"));
}

TEST_F(SqliteKeyTest, KeyThatLooksLikeADateColumnKeepsItsExactText) {
	for (const char* key : { "not-a-date", "2026-12-29T10:00:00.5Z" }) {
		adapter_->query("DROP TABLE IF EXISTS key_rows");
		adapter_->query(std::format("CREATE TABLE key_rows (made_at TEXT PRIMARY KEY DEFAULT '{}', name TEXT)", key));
		KeyRow row{ "made_at" };
		row.set("name", "new");
		ASSERT_TRUE(row.save());
		EXPECT_EQ(key, row.get("made_at").as_string());
		EXPECT_EQ(1, rows("new"));
		row.set("name", "changed");
		ASSERT_TRUE(row.save());
		EXPECT_EQ(1, rows("changed"));
	}
}

// ==============================================================================
// Statements that write run to their end in execute()
// ==============================================================================

TEST_F(SqliteFileTest, SaveThatFailsToCommitCanBeRepeated) {
	create_rows("INTEGER PRIMARY KEY");
	insert_raw("1", "neighbor");
	insert_raw("2", "neighbor");
	sqlite_adapter reader{ file_.string() };
	auto open_read{ reader.query("SELECT id FROM key_rows") }; // its shared lock blocks the commit

	KeyRow row;
	row.set("name", "new");
	expect_throws_with("locked", [&] { row.save(); });
	EXPECT_TRUE(row.is_new_record());
	open_read.reset();
	ASSERT_TRUE(row.save());
	EXPECT_EQ(3, row.get("id").as_integer());
	EXPECT_EQ(1, rows("new"));
}

TEST_F(SqliteFileTest, ReturningIsStoredWhileTheStatementIsKept) {
	create_rows("INTEGER PRIMARY KEY");
	const auto kept{ adapter_->query("INSERT INTO key_rows (name) VALUES ('new'), ('new') RETURNING id") };
	sqlite_adapter reader{ file_.string() };
	const auto stmt{ reader.query("SELECT COUNT(*) AS v FROM key_rows") };
	attribute_map row;
	ASSERT_TRUE(stmt->fetch());
	stmt->get_attributes(row);
	EXPECT_EQ(2, row.at("v").as_integer());
	EXPECT_EQ(2U, kept->affected_rows());
}

TEST_F(SqliteKeyTest, DeferredForeignKey) {
	adapter_->foreign_keys(true);
	adapter_->query("CREATE TABLE parents (id INTEGER PRIMARY KEY)");
	adapter_->query("CREATE TABLE key_rows (id INTEGER PRIMARY KEY, name TEXT, "
					"parent_id INTEGER REFERENCES parents DEFERRABLE INITIALLY DEFERRED)");
	KeyRow row;
	row.set("name", "new");
	row.set("parent_id", 9);
	expect_throws_with("FOREIGN KEY", [&] { row.save(); });
	EXPECT_TRUE(row.is_new_record());
	EXPECT_EQ(0, rows("new"));

	const std::string sql{ "INSERT INTO key_rows (parent_id) VALUES (9) RETURNING id" };
	const auto stmt{ adapter_->query("INSERT INTO key_rows (name) VALUES ('good') RETURNING id") };
	EXPECT_EQ(1, stmt->returned_key().as_integer());
	expect_throws_with("FOREIGN KEY", [&] { stmt->execute(sql, {}); });
	for (int i{ 0 }; i < 2; ++i) {
		expect_throws_with("FOREIGN KEY", [&] { stmt->fetch(); });
		expect_throws_with("FOREIGN KEY", [&] { stmt->returned_key(); });
	}
	attribute_map kept;
	stmt->get_attributes(kept);
	EXPECT_TRUE(kept.empty());
	EXPECT_EQ(0U, stmt->affected_rows());

	stmt->execute("INSERT INTO key_rows (name) VALUES ('good') RETURNING id", {});
	EXPECT_EQ(2, stmt->returned_key().as_integer());
	EXPECT_THROW(stmt->execute("NOT SQL", {}), ex::activerecord);
	EXPECT_THROW(stmt->returned_key(), ex::activerecord);
	EXPECT_FALSE(stmt->fetch());

	transaction tx;
	EXPECT_TRUE(row.save());
	expect_throws_with("FOREIGN KEY", [&] { tx.commit(); });
}

TEST_F(SqliteKeyTest, RawReturningGivesEveryRow) {
	create_rows("INTEGER PRIMARY KEY");
	const auto stmt{ adapter_->query("INSERT INTO key_rows (name) VALUES ('a'), ('2026-13'), ('c') RETURNING id AS n, "
									 "name AS made_at, id + 10 AS n") };
	EXPECT_EQ(3U, stmt->affected_rows());
	EXPECT_THROW(stmt->returned_key(), ex::activerecord);
	for (int i{ 1 }; i <= 3; ++i) {
		ASSERT_TRUE(stmt->fetch());
		attribute_map row;
		EXPECT_THROW(stmt->get_attributes(row), std::exception); // the text is no date; the rows are stored
		EXPECT_EQ(2, value("SELECT 2 AS v").as_integer());
	}
	EXPECT_FALSE(stmt->fetch());
	EXPECT_FALSE(stmt->fetch());
	attribute_map after_the_end;
	stmt->get_attributes(after_the_end);
	EXPECT_TRUE(after_the_end.empty());
	EXPECT_EQ(3, value("SELECT COUNT(*) AS v FROM key_rows").as_integer());

	const auto update{ adapter_->query("UPDATE key_rows SET name = 'x' RETURNING id AS n, name, id + 10 AS n") };
	attribute_map row;
	ASSERT_TRUE(update->fetch());
	update->get_attributes(row);
	EXPECT_EQ(2U, row.size());
	EXPECT_EQ(1, row.at("n").as_integer());
	EXPECT_EQ("x", row.at("name").as_string());
}

TEST_F(SqliteKeyTest, PragmaThatWritesStillReturnsItsRow) {
	const auto stmt{ adapter_->query("PRAGMA journal_mode = OFF") };
	attribute_map row;
	ASSERT_TRUE(stmt->fetch());
	stmt->get_attributes(row);
	EXPECT_EQ("off", row.at("journal_mode").as_string());
	EXPECT_FALSE(stmt->fetch());
}

TEST_F(SqliteKeyTest, SelectStillReadsRowByRow) {
	const auto stmt{ adapter_->query(
		"SELECT abs(x) AS v FROM (SELECT 1 AS x UNION ALL SELECT -9223372036854775807 - 1)") };
	EXPECT_TRUE(stmt->fetch());
	EXPECT_THROW(stmt->fetch(), ex::activerecord);
}
