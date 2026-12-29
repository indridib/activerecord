// ============================================================================
// adapter_tests.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Parameterized integration tests that run against multiple database adapters
// This ensures all adapters behave consistently
//

#include "test_adapters.h"

#include <activerecord/activerecord.h>
#include <activerecord/config.h>
#include <activerecord/model.h>
#include <activerecord/sql_builder.h>
#include <activerecord/transaction.h>
#include <activerecord/typed_model.h>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

using namespace ar;
using namespace ar::test;

// ==============================================================================
// Test Model
// ==============================================================================

namespace {

class User : public model {
  public:
	static const char* st_table_name() { return "users"; }
	static const char* st_primary_key() { return "id"; }

	User() : model(st_table_name(), st_primary_key()) {}
};

} // namespace

// ==============================================================================
// Parameterized Test Fixture
// ==============================================================================

class DatabaseAdapterTest : public AdapterTest {
  protected:
	table_list table_definitions(AdapterType type) const override { return { { "users", users_columns(type) } }; }
};

// ==============================================================================
// Shared Integration Tests
// ==============================================================================

TEST_P(DatabaseAdapterTest, InsertAndRetrieve) {
	User user;
	user.set("name", "John Doe");
	user.set("email", "john@example.com");
	user.set("age", 30);

	EXPECT_TRUE(user.save());

	// Retrieve and verify
	query<User> q;
	auto users = q.where("name = ?", "John Doe").all();
	ASSERT_EQ(1, users.size());
	EXPECT_EQ("John Doe", users[0]["name"].as_string());
	EXPECT_EQ("john@example.com", users[0]["email"].as_string());
	EXPECT_EQ(30, users[0]["age"].as_integer());
}

TEST_P(DatabaseAdapterTest, UpdateRecord) {
	User user;
	user.set("name", "Jane");
	user.set("age", 25);
	user.save();

	user.set("age", 26);
	EXPECT_TRUE(user.save());

	query<User> q;
	auto users = q.where("name = ?", "Jane").all();
	ASSERT_EQ(1, users.size());
	EXPECT_EQ(26, users[0]["age"].as_integer());
}

TEST_P(DatabaseAdapterTest, QueryWithWhere) {
	// Insert multiple users
	for (int i = 0; i < 5; ++i) {
		User u;
		u.set("name", "User" + std::to_string(i));
		u.set("age", 20 + i * 5);
		u.save();
	}

	// Query users older than 25
	query<User> q;
	auto users = q.where("age > ?", 25).all();
	EXPECT_GE(users.size(), 2);
}

TEST_P(DatabaseAdapterTest, QueryWithOrderBy) {
	User u1, u2, u3;
	u1.set("name", "Charlie");
	u1.set("age", 30);
	u1.save();

	u2.set("name", "Alice");
	u2.set("age", 25);
	u2.save();

	u3.set("name", "Bob");
	u3.set("age", 35);
	u3.save();

	query<User> q;
	auto users = q.order("name ASC").all();
	ASSERT_GE(users.size(), 3);
	EXPECT_EQ("Alice", users[0]["name"].as_string());
}

TEST_P(DatabaseAdapterTest, QueryWithLimit) {
	for (int i = 0; i < 10; ++i) {
		User u;
		u.set("name", "User" + std::to_string(i));
		u.save();
	}

	query<User> q;
	auto users = q.limit(5).all();
	EXPECT_EQ(5, users.size());
}

// SQL Server accepts a limit only after an ORDER BY of the query itself
TEST_P(DatabaseAdapterTest, LimitWithOrderByElsewhereInTheQuery) {
	for (int i = 0; i < 4; ++i) {
		User u;
		u.set("name", i == 0 ? "order by" : "User");
		u.set("age", 20 + i);
		u.save();
	}

	const std::string numbered{ "name, ROW_NUMBER() OVER (ORDER BY id) AS row_num" };
	EXPECT_EQ(2U, query<User>().select(numbered).limit(2).all().size());
	EXPECT_EQ(1U, query<User>().select(numbered).offset(3).limit(2).all().size());
	EXPECT_TRUE(query<User>().select(numbered).first().has_value());
	EXPECT_EQ(2U, query<User>().where("name <> 'order by'").limit(2).all().size());

	const auto ordered{ query<User>().select(numbered + ", age").order("age DESC").limit(2).all() };
	ASSERT_EQ(2U, ordered.size());
	EXPECT_EQ(23, ordered[0]["age"].as_integer());
	EXPECT_EQ(22, ordered[1]["age"].as_integer());
}

TEST_P(DatabaseAdapterTest, DistinctWithLimitAndNoOrder) {
	for (int i = 0; i < 6; ++i) {
		User u;
		u.set("name", "User" + std::to_string(i));
		u.set("age", 20 + i / 2);
		u.save();
	}

	EXPECT_EQ(2U, query<User>().select("age").distinct().limit(2).all().size());
	EXPECT_EQ(1U, query<User>().select("age").distinct().offset(2).limit(2).all().size());
	EXPECT_EQ(1U, query<User>().select("age").distinct().offset(2).all().size());
	EXPECT_TRUE(query<User>().distinct().first().has_value());
}

TEST_P(DatabaseAdapterTest, QueryCount) {
	for (int i = 0; i < 7; ++i) {
		User u;
		u.set("name", "User" + std::to_string(i));
		u.save();
	}

	query<User> q;
	EXPECT_EQ(7, q.count());
}

TEST_P(DatabaseAdapterTest, ParameterBinding) {
	User u;
	u.set("name", "Test's Name"); // Name with apostrophe
	u.set("email", "test@example.com");
	EXPECT_TRUE(u.save());

	query<User> q;
	auto users = q.where("name = ?", "Test's Name").all();
	ASSERT_EQ(1, users.size());
	EXPECT_EQ("Test's Name", users[0]["name"].as_string());
}

TEST_P(DatabaseAdapterTest, NullValues) {
	User u;
	u.set("name", "NoEmail");
	u.set("email", attribute()); // NULL
	u.save();

	query<User> q;
	auto users = q.where("name = ?", "NoEmail").all();
	ASSERT_EQ(1, users.size());
	EXPECT_TRUE(users[0]["email"].is_null());
}

TEST_P(DatabaseAdapterTest, BooleanValues) {
	User u;
	u.set("name", "Active User");
	u.set("active", true);
	u.save();

	query<User> q;
	auto users = q.where("name = ?", "Active User").all();
	ASSERT_EQ(1, users.size());
	// Note: Boolean handling may vary by database
}

// ==============================================================================
// One statement executed several times
// ==============================================================================

TEST_P(DatabaseAdapterTest, StatementExecutedAgainReadsOnlyTheNewResult) {
	const auto stmt{ adapter_->query("SELECT 1 AS a") };
	stmt->execute("SELECT 2 AS b, 3 AS c", {});
	ASSERT_TRUE(stmt->fetch());
	attribute_map row;
	stmt->get_attributes(row);
	EXPECT_EQ(2U, row.size());
	EXPECT_EQ(2, row["b"].as_integer());
	EXPECT_EQ(3, row["c"].as_integer());
	EXPECT_FALSE(stmt->fetch());

	stmt->execute("INSERT INTO users (name) VALUES (?), (?)", { "Ann", "Bob" });
	EXPECT_EQ(2U, stmt->affected_rows());
	EXPECT_FALSE(stmt->fetch());
	row.clear();
	stmt->get_attributes(row);
	EXPECT_TRUE(row.empty());

	stmt->execute("SELECT name FROM users WHERE name = ?", { "Bob" });
	ASSERT_TRUE(stmt->fetch());
	stmt->get_attributes(row);
	EXPECT_EQ("Bob", row["name"].as_string());
}

TEST_P(DatabaseAdapterTest, InsertStatementCanBeExecutedAgain) {
	const auto stmt{ adapter_->query("INSERT INTO users (name) VALUES (?)", { "Ann" }) };
	stmt->execute("SELECT name FROM users", {});
	ASSERT_TRUE(stmt->fetch());
	attribute_map row;
	stmt->get_attributes(row);
	EXPECT_EQ("Ann", row["name"].as_string());
	EXPECT_FALSE(stmt->fetch());
}

TEST_P(DatabaseAdapterTest, StatementThatFailsWhenExecutedAgainKeepsNothing) {
	for (const char* first : { "SELECT 1 AS a", "INSERT INTO users (name) VALUES ('Ann')" }) {
		SCOPED_TRACE(first);
		const auto stmt{ adapter_->query(first) };
		EXPECT_THROW(stmt->execute("SELECT * FROM no_such_table", {}), ex::activerecord);
		EXPECT_EQ(0U, stmt->affected_rows());
		EXPECT_NO_THROW(EXPECT_FALSE(stmt->fetch()));
		attribute_map row;
		stmt->get_attributes(row);
		EXPECT_TRUE(row.empty());
		EXPECT_TRUE(adapter_->query("SELECT 1 AS a")->fetch()) << "the kept statement blocks the connection";

		stmt->execute("SELECT 5 AS n", {});
		ASSERT_TRUE(stmt->fetch());
		stmt->get_attributes(row);
		EXPECT_EQ(5, row["n"].as_integer());
	}
}

// ==============================================================================
// Statements that outlive their adapter
// ==============================================================================

namespace {

void expect_closed(statement& stmt) {
	try {
		stmt.execute("SELECT 3 AS n", {});
		ADD_FAILURE() << "execute() must throw";
	} catch (const ex::activerecord& e) {
		EXPECT_STREQ(e.what(), "The connection of this statement is closed");
	}
}

} // namespace

TEST_P(DatabaseAdapterTest, StatementCannotRunAfterItsAdapterIsGone) {
	const std::string sql{ "SELECT 1 AS n UNION ALL SELECT 2" };
	for (const bool in_transaction : { false, true }) {
		auto conn{ create_connection(adapter_type()) };
		if (in_transaction) {
			conn->begin_transaction();
		}
		const auto stmt{ conn->query(sql) };
		EXPECT_TRUE(stmt->fetch());
		conn.reset();
		expect_closed(*stmt);
		attribute_map row;
		if (adapter_type() == AdapterType::MSSQL) { // its rows are still on the server
			EXPECT_THROW(stmt->get_attributes(row), ex::activerecord);
			EXPECT_THROW(stmt->fetch(), ex::activerecord);
			continue;
		}
		stmt->get_attributes(row);
		EXPECT_EQ(1, row["n"].as_integer());
		row.clear();
		EXPECT_TRUE(stmt->fetch());
		stmt->get_attributes(row);
		EXPECT_EQ(2, row["n"].as_integer());
		EXPECT_FALSE(stmt->fetch());
		expect_closed(*stmt);
	}
}

TEST_P(DatabaseAdapterTest, UnreadStatementMayBeDestroyedAfterItsAdapter) {
	for (const bool in_transaction : { false, true }) {
		auto conn{ create_connection(adapter_type()) };
		if (in_transaction) {
			conn->begin_transaction();
		}
		auto stmt{ conn->query("SELECT 1 AS n UNION ALL SELECT 2") };
		conn.reset();
		EXPECT_NO_FATAL_FAILURE(stmt.reset());
	}
}

TEST_P(DatabaseAdapterTest, FailedStatementCannotRunAfterItsAdapterIsGone) {
	auto conn{ create_connection(adapter_type()) };
	const auto stmt{ conn->query("SELECT 1 AS n") };
	EXPECT_THROW(stmt->execute("NOT SQL", {}), ex::activerecord);
	conn.reset();
	expect_closed(*stmt);
}

// ==============================================================================
// Adapters and statements own driver handles, so they must not be copied
// ==============================================================================

template <class T> void expect_not_copyable() {
	EXPECT_FALSE(std::is_copy_constructible_v<T>);
	EXPECT_FALSE(std::is_copy_assignable_v<T>);
	EXPECT_FALSE(std::is_move_constructible_v<T>);
	EXPECT_FALSE(std::is_move_assignable_v<T>);
}

TEST(AdapterCopyTest, AdaptersAndStatementsAreNotCopyable) {
#ifdef AR_SQLITE
	expect_not_copyable<sqlite_adapter>();
	expect_not_copyable<sqlite_statement>();
#endif
#ifdef AR_MYSQL
	expect_not_copyable<mysql_adapter>();
	expect_not_copyable<mysql_statement>();
#endif
#ifdef AR_POSTGRES
	expect_not_copyable<postgres_adapter>();
	expect_not_copyable<postgres_statement>();
#endif
#ifdef AR_MSSQL
	expect_not_copyable<mssql_adapter>();
	expect_not_copyable<mssql_statement>();
#endif
}

#ifdef AR_MSSQL
// ==============================================================================
// MS-SQL: the id read back after an INSERT must be the inserted row's, even when an
// INSERT trigger inserts into another identity table (@@IDENTITY would return that id)
// ==============================================================================

class MssqlInsertIdTest : public ::testing::Test {
  protected:
	void SetUp() override {
		adapter_ = create_connection(AdapterType::MSSQL);
		config::instance().set_connections({ { "default", adapter_ } }, "default");
		TearDown();
		adapter_->query("CREATE TABLE users (" + users_columns(AdapterType::MSSQL) + ")", {});
		// Seeded at 100 so a trigger identity can't coincide with the users id
		adapter_->query("CREATE TABLE users_audit (id INT IDENTITY(100,1) PRIMARY KEY, user_id INT)", {});
		adapter_->query("CREATE TRIGGER users_audit_trg ON users AFTER INSERT AS "
						"INSERT INTO users_audit (user_id) SELECT id FROM inserted",
						{});
	}

	void TearDown() override {
		if (adapter_) {
			adapter_->query("DROP TABLE IF EXISTS users", {}); // drops the trigger too
			adapter_->query("DROP TABLE IF EXISTS users_audit", {});
		}
	}

	std::shared_ptr<connection> adapter_;
};

TEST_F(MssqlInsertIdTest, IgnoresTriggerIdentity) {
	User user;
	user.set("name", "Trigger");
	ASSERT_TRUE(user.save());

	query<User> q;
	auto users = q.where("name = ?", "Trigger").all();
	ASSERT_EQ(1, users.size());
	EXPECT_EQ(users[0]["id"].as_integer(), user["id"].as_integer());
	EXPECT_LT(user["id"].as_integer(), 100); // not the users_audit identity
}

TEST_F(MssqlInsertIdTest, UnreadableIdThrowsUntilTheNextInsert) {
	adapter_->query("DROP TABLE IF EXISTS id_rows");
	adapter_->query("DROP TABLE IF EXISTS plain_rows");
	adapter_->query("CREATE TABLE id_rows (id INT IDENTITY PRIMARY KEY, name VARCHAR(20) NOT NULL)");
	adapter_->query("CREATE TABLE plain_rows (name VARCHAR(20))");
	const auto count = [this] {
		const auto stmt{ adapter_->query("SELECT COUNT(*) AS n, MAX(id) AS last_id FROM id_rows") };
		attribute_map row;
		EXPECT_TRUE(stmt->fetch());
		stmt->get_attributes(row);
		return row;
	};
	const auto make_unreadable = [this] { // the first result is the text, which is not a number
		adapter_->query("INSERT INTO id_rows (name) OUTPUT INSERTED.name VALUES ('abc')");
	};

	make_unreadable();
	EXPECT_THROW(adapter_->insert_id(), ex::activerecord);
	EXPECT_EQ(1, count()["n"].as_integer());
	EXPECT_THROW(adapter_->insert_id(), ex::activerecord);

	EXPECT_THROW(adapter_->query("INSERT INTO id_rows (name) VALUES (NULL)"), ex::activerecord);
	EXPECT_EQ(0U, adapter_->insert_id());

	make_unreadable();
	adapter_->query("INSERT INTO id_rows (name) VALUES ('good')");
	EXPECT_LT(0U, adapter_->insert_id());
	EXPECT_EQ(count()["last_id"].as_integer(), static_cast<std::int64_t>(adapter_->insert_id()));

	EXPECT_THROW(adapter_->query("INSERT INTO id_rows (name) VALUES (NULL)"), ex::activerecord);
	EXPECT_EQ(0U, adapter_->insert_id());

	make_unreadable();
	adapter_->query("INSERT INTO plain_rows (name) VALUES ('no identity')");
	EXPECT_EQ(0U, adapter_->insert_id());

	adapter_->query("DROP TABLE id_rows");
	adapter_->query("DROP TABLE plain_rows");
}

TEST_F(MssqlInsertIdTest, IdCannotBeReadAfterTheAdapterIsGone) {
	auto conn{ create_connection(AdapterType::MSSQL) };
	const auto stmt{ conn->query("SELECT 1 AS n") };
	conn.reset();
	EXPECT_THROW(dynamic_cast<mssql_statement&>(*stmt).read_insert_id(), ex::activerecord);
}

TEST_F(MssqlInsertIdTest, StatementReadsAnIdOrThrows) {
	const auto read = [this](const char* sql) {
		const auto stmt{ adapter_->query(sql) };
		const std::size_t id = dynamic_cast<mssql_statement&>(*stmt).read_insert_id();
		return id;
	};
	EXPECT_EQ(7U, read("SELECT CAST(7 AS BIGINT)"));
	EXPECT_EQ(0U, read("SELECT CAST(NULL AS BIGINT)"));
	EXPECT_THROW(read("SELECT 'abc'"), ex::activerecord);
}
#endif

// ==============================================================================
// PostgreSQL: a saved record holds the key that its own INSERT returned
// ==============================================================================

namespace {

class KeyRow : public model {
  public:
	static const char* st_table_name() { return "key_rows"; }
	static const char* st_primary_key() { return "id"; }

	KeyRow() : model(st_table_name(), st_primary_key()) {}

	using model::attributes_;
};

class KeylessRow : public model {
  public:
	KeylessRow() : model("key_rows", "") {}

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

class PostgresInsertKeyTest : public AdapterTest {
  protected:
	struct key_case {
		const char* type{ "" };
		const char* key{ "" };
		const char* neighbor{ "" };
	};

	table_list table_definitions(AdapterType /*type*/) const override { return {}; }

	void SetUp() override {
		AdapterTest::SetUp();
		if (HasFatalFailure()) {
			return;
		}
		drop_all();
		adapter_->query("CREATE SEQUENCE key_seq");
	}

	void TearDown() override {
		if (adapter_) {
			drop_all();
		}
		AdapterTest::TearDown();
	}

	void create_rows(std::string_view key) const {
		adapter_->query(std::format("CREATE TABLE key_rows (id {} PRIMARY KEY, name TEXT)", key));
	}

	void add_trigger(std::string_view when, std::string_view body) const {
		adapter_->query(
			std::format("CREATE FUNCTION key_trigger() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN {} END $$", body));
		adapter_->query(
			std::format("CREATE TRIGGER t {} INSERT ON key_rows FOR EACH ROW EXECUTE FUNCTION key_trigger()", when));
	}

	void insert_raw(std::string_view key, std::string_view name) const {
		adapter_->query(std::format("INSERT INTO key_rows (id, name) VALUES ('{}', '{}')", key, name));
	}

	attribute value(const std::string& sql) const {
		const auto stmt{ adapter_->query(sql) };
		attribute_map row;
		if (stmt->fetch()) {
			stmt->get_attributes(row);
		}
		return row.contains("v") ? row.at("v") : attribute{};
	}

	// Stored name of the row with this key, or "" if there is none
	std::string name_of(std::string_view key) const {
		const attribute name{ value(std::format("SELECT name AS v FROM key_rows WHERE id = '{}'", key)) };
		return name.is_null() ? "" : name.as_string();
	}

	std::int64_t rows() const { return value("SELECT COUNT(*) AS v FROM key_rows").as_integer(); }

	// Changes and deletes a new record; each must reach its own row and leave the neighbor alone
	void expect_only_own_row(const key_case& c) const {
		SCOPED_TRACE(c.key);
		KeyRow row;
		row.set("name", "new");
		ASSERT_TRUE(row.save());
		row.set("name", "changed");
		ASSERT_TRUE(row.save());
		EXPECT_EQ("changed", name_of(c.key));
		EXPECT_EQ("neighbor", name_of(c.neighbor));
		EXPECT_TRUE(row.destroy());
		EXPECT_EQ("", name_of(c.key));
		EXPECT_EQ("neighbor", name_of(c.neighbor));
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

	// The row is stored, but the record has no key and cannot reach any row
	void expect_key_refused() const {
		KeyRow row;
		row.set("name", "new");
		expect_save_warns(row);
		EXPECT_FALSE(row.attributes_.contains("id"));
		row.set("name", "changed");
		EXPECT_ANY_THROW(row.save());
		EXPECT_ANY_THROW(row.destroy());
		EXPECT_EQ(2, rows());
		EXPECT_EQ(0, value("SELECT COUNT(*) AS v FROM key_rows WHERE name = 'changed'").as_integer());
	}

  private:
	void drop_all() const {
		adapter_->query("DROP TABLE IF EXISTS key_rows");
		adapter_->query("DROP TABLE IF EXISTS key_audit");
		adapter_->query("DROP FUNCTION IF EXISTS key_trigger()");
		adapter_->query("DROP SEQUENCE IF EXISTS key_seq");
		adapter_->query("DROP TYPE IF EXISTS key_enum");
	}
};

} // namespace

TEST_P(PostgresInsertKeyTest, IgnoresSequenceUsedByTrigger) {
	create_rows("BIGSERIAL");
	insert_raw("1000", "neighbor");
	adapter_->query("CREATE TABLE key_audit (id BIGSERIAL PRIMARY KEY, row_id BIGINT)");
	adapter_->query("ALTER SEQUENCE key_audit_id_seq RESTART 1000");
	add_trigger("AFTER", "INSERT INTO key_audit (row_id) VALUES (NEW.id); RETURN NEW;");

	KeyRow row;
	row.set("name", "new");
	ASSERT_TRUE(row.save());
	EXPECT_EQ(1, row.get("id").as_integer());
	row.set("name", "changed");
	ASSERT_TRUE(row.save());
	EXPECT_EQ("changed", name_of("1"));
	EXPECT_EQ("neighbor", name_of("1000"));
}

TEST_P(PostgresInsertKeyTest, UuidKeyInTransactionOnNewConnection) {
	create_rows("UUID DEFAULT gen_random_uuid()");
	config::instance().set_connections({ { "default", create_connection(adapter_type()) } }, "default");
	KeyRow row;
	row.set("name", "new");
	{
		transaction tx;
		ASSERT_TRUE(row.save());
		ASSERT_NO_THROW(tx.commit());
	}
	const std::string key{ row.get("id").as_string() };
	EXPECT_EQ(36U, key.size());
	EXPECT_EQ("new", name_of(key));

	row.set("name", "changed");
	ASSERT_TRUE(row.save());
	EXPECT_EQ("changed", name_of(key));
	EXPECT_TRUE(row.destroy());
	EXPECT_EQ(0, rows());
}

TEST_P(PostgresInsertKeyTest, UuidKeyAfterAnotherSequenceWasUsed) {
	create_rows("UUID DEFAULT gen_random_uuid()");
	adapter_->query("SELECT nextval('key_seq')");
	KeyRow row;
	row.set("name", "new");
	ASSERT_TRUE(row.save());
	EXPECT_EQ("new", name_of(row.get("id").to_string()));
}

TEST_P(PostgresInsertKeyTest, KeylessModelInTransactionOnNewConnection) {
	create_rows("UUID DEFAULT gen_random_uuid()");
	config::instance().set_connections({ { "default", create_connection(adapter_type()) } }, "default");
	KeylessRow row;
	row.set("name", "new");
	{
		transaction tx;
		ASSERT_TRUE(row.save());
		ASSERT_NO_THROW(tx.commit());
	}
	EXPECT_EQ(1, rows());
	EXPECT_FALSE(row.attributes_.contains(""));
}

TEST_P(PostgresInsertKeyTest, SuppressedInsertThrowsAndKeepsNoKey) {
	create_rows("BIGSERIAL");
	insert_raw("42", "neighbor");
	add_trigger("BEFORE", "RETURN NULL;");

	KeyRow classic;
	classic.set("id", 42);
	classic.set("name", "new");
	expect_save_warns(classic);
	classic.set("name", "changed");
	EXPECT_ANY_THROW(classic.save());
	EXPECT_ANY_THROW(classic.destroy());

	TypedKeyRow<std::int64_t> typed;
	typed.id = 42;
	typed.name = "new";
	expect_save_warns(typed);
	EXPECT_EQ(0, typed.success_hooks);
	typed.name = "changed";
	EXPECT_THROW(typed.save(), ex::readonly);
	EXPECT_ANY_THROW(typed.destroy());

	EXPECT_EQ("neighbor", name_of("42"));
	EXPECT_EQ(1, rows());
}

TEST_P(PostgresInsertKeyTest, ExactKeysReachOnlyTheirOwnRow) {
	for (const key_case& c : {
			 key_case{ "NUMERIC", "1.00000000000000001", "1" },
			 key_case{ "NUMERIC", "9007199254740993", "9007199254740992" },
			 key_case{ "NUMERIC", "-9007199254740993", "-9007199254740992" },
			 key_case{ "NUMERIC", "9223372036854775808", "9223372036854775807" },
			 key_case{ "NUMERIC", "1e400", "1" },
			 key_case{ "BIGINT", "0", "1" },
			 key_case{ "BIGINT", "-9223372036854775808", "-9223372036854775807" },
			 key_case{ "SMALLINT", "-7", "7" },
			 key_case{ "TIMESTAMPTZ", "2026-01-02 03:04:05.123456+00", "2026-01-02 03:04:05.123457+00" },
			 key_case{ "TIMESTAMP", "2026-01-02 03:04:05.1", "2026-01-02 03:04:05" },
			 key_case{ "DATE", "1900-01-01", "1900-01-02" },
			 key_case{ "VARCHAR(20)", "42", "042" },
			 key_case{ "CHAR(5)", "ab", "abc" },
		 }) {
		create_rows(std::format("{} DEFAULT '{}'", c.type, c.key));
		insert_raw(c.neighbor, "neighbor");
		expect_only_own_row(c);
		adapter_->query("DROP TABLE key_rows");
	}
}

TEST_P(PostgresInsertKeyTest, KeysThatMayNotRoundTripAreRefused) {
	adapter_->query("SET extra_float_digits = 0");
	adapter_->query("SET DateStyle = 'SQL, DMY'");
	adapter_->query("CREATE TYPE key_enum AS ENUM ('a', 'b')");
	for (const key_case& c : {
			 key_case{ "FLOAT8", "0.30000000000000004", "0.3" },
			 key_case{ "FLOAT8[]", "{0.30000000000000004}", "{0.3}" },
			 key_case{ "DATE", "2026-01-02", "2026-02-01" },
			 key_case{ "TIMESTAMPTZ", "2026-01-02 03:04:05+00", "2026-02-01 03:04:05+00" },
			 key_case{ "key_enum", "a", "b" },
		 }) {
		SCOPED_TRACE(c.type);
		create_rows(std::format("{} DEFAULT '{}'", c.type, c.key));
		insert_raw(c.neighbor, "neighbor");
		expect_key_refused();
		EXPECT_EQ("neighbor", name_of(c.neighbor));
		adapter_->query("DROP TABLE key_rows");
	}
}

TEST_P(PostgresInsertKeyTest, SelectOnTheKeyColumnIsRequired) {
	create_rows("BIGSERIAL");
	adapter_->query("REVOKE SELECT ON key_rows FROM CURRENT_USER");
	KeyRow row;
	row.set("name", "new");
	try {
		row.save();
		ADD_FAILURE() << "save() did not throw";
	} catch (const ex::activerecord& e) {
		EXPECT_TRUE(std::string_view{ e.what() }.contains("permission denied")) << e.what();
	}
	EXPECT_TRUE(row.is_new_record());

	adapter_->query("GRANT SELECT (id) ON key_rows TO CURRENT_USER");
	EXPECT_TRUE(row.save());
	adapter_->query("GRANT SELECT ON key_rows TO CURRENT_USER");
	EXPECT_EQ(1, rows());
	EXPECT_EQ("new", name_of(row.get("id").to_string()));
}

TEST_P(PostgresInsertKeyTest, TypedKeyMemberOfTheWrongKindThrowsBeforeTheHooks) {
	const auto expect_refused = [this]<class Key>(std::string_view type, TypedKeyRow<Key> row) {
		SCOPED_TRACE(type);
		create_rows(type);
		row.name = "new";
		expect_save_warns(row);
		EXPECT_EQ(0, row.success_hooks);
		EXPECT_EQ(1, rows());
		adapter_->query("DROP TABLE key_rows");
	};
	expect_refused("UUID DEFAULT '42345678-1234-1234-1234-123456789012'", TypedKeyRow<std::int64_t>{});
	expect_refused("TEXT DEFAULT '42'", TypedKeyRow<std::int64_t>{});
	expect_refused("BIGSERIAL", TypedKeyRow<std::string>{});
}

TEST_P(PostgresInsertKeyTest, TypedKeyMemberOfTheRightKindSavesTwice) {
	const auto expect_saved = [this]<class Key>(std::string_view type, TypedKeyRow<Key> row) {
		SCOPED_TRACE(type);
		create_rows(type);
		row.name = "new";
		ASSERT_TRUE(row.save());
		EXPECT_EQ(2, row.success_hooks);
		row.name = "changed";
		ASSERT_TRUE(row.save());
		EXPECT_EQ("changed", name_of(std::format("{}", row.id)));
		adapter_->query("DROP TABLE key_rows");
	};
	expect_saved("UUID DEFAULT gen_random_uuid()", TypedKeyRow<std::string>{});
	expect_saved("TEXT DEFAULT nextval('key_seq')::text", TypedKeyRow<std::string>{});
	expect_saved("NUMERIC(12,2) DEFAULT nextval('key_seq')", TypedKeyRow<std::int64_t>{});
	expect_saved("BIGSERIAL", TypedKeyRow<std::int64_t>{});
}

TEST_P(PostgresInsertKeyTest, DateKeyUsesTheDateStyleOfItsOwnResult) {
	auto conn{ create_connection(adapter_type()) };
	const std::string sql{ "SELECT DATE '2026-01-02' AS id" };
	conn->query("SET DateStyle = 'SQL, DMY'");
	const auto other_style{ conn->query(sql) };
	conn->query("SET DateStyle = 'ISO'");
	EXPECT_THROW(other_style->returned_key(), ex::activerecord);

	const auto iso_style{ conn->query(sql) };
	conn->query("SET DateStyle = 'SQL, DMY'");
	EXPECT_EQ("2026-01-02", iso_style->returned_key().as_string());
	conn.reset();
	EXPECT_EQ("2026-01-02", iso_style->returned_key().as_string());
}

TEST_P(PostgresInsertKeyTest, StatementExecutedAgainReturnsOnlyTheNewKey) {
	const std::string sql{ "SELECT DATE '2026-01-02' AS id" };
	const auto stmt{ adapter_->query(sql) };
	EXPECT_EQ("2026-01-02", stmt->returned_key().as_string());

	adapter_->query("SET DateStyle = 'SQL, DMY'");
	stmt->execute(sql, {});
	EXPECT_THROW(stmt->returned_key(), ex::activerecord);

	adapter_->query("SET DateStyle = 'ISO'");
	stmt->execute(sql, {});
	EXPECT_EQ("2026-01-02", stmt->returned_key().as_string());

	EXPECT_THROW(stmt->execute("SELECT * FROM no_such_table", {}), ex::activerecord);
	EXPECT_THROW(stmt->returned_key(), ex::activerecord);
}

TEST_P(PostgresInsertKeyTest, ReturnedKeyNeedsExactlyOneValue) {
	EXPECT_EQ(7, adapter_->query("SELECT 7 AS id")->returned_key().as_integer());
	for (const char* sql : { "SELECT 7 AS id WHERE false", "SELECT NULL::BIGINT AS id", "SELECT 7 AS id, 8 AS other",
							 "SELECT generate_series(1, 2) AS id", "SET DateStyle = 'ISO'" }) {
		EXPECT_THROW(adapter_->query(sql)->returned_key(), ex::activerecord) << sql;
	}
}

// ==============================================================================
// Test Instantiation
// ==============================================================================

INSTANTIATE_TEST_SUITE_P(AllAdapters, DatabaseAdapterTest, ::testing::ValuesIn(enabled_adapters()), adapter_param_name);
#ifdef AR_POSTGRES
INSTANTIATE_TEST_SUITE_P(AllAdapters, PostgresInsertKeyTest, ::testing::Values(AdapterType::PostgreSQL),
						 adapter_param_name);
#endif
GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(PostgresInsertKeyTest);
