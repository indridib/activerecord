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
#include <activerecord/transaction.h>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>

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
