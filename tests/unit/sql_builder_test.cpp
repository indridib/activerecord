// ============================================================================
// sql_builder_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Unit tests for the sql_builder class
//

#include <activerecord/activerecord.h>
#include <activerecord/sql_builder.h>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

using namespace ar;

// Mock connection for testing (satisfies the interface without real DB)
namespace {

class mock_connection : public connection {
  public:
	std::unique_ptr<statement> query(const std::string&, const attribute_vector&) override { return nullptr; }

	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override {
		if (limit >= 0) {
			sql += " LIMIT " + std::to_string(limit);
			if (offset >= 0) {
				sql += " OFFSET " + std::to_string(offset);
			}
		}
	}

	std::size_t insert_id() const override { return 0; }

	void begin_transaction() override {}
	void commit() override {}
	void rollback() override {}
};

} // namespace

class delete_sql_builder_for_test : public sql_builder {
  public:
	delete_sql_builder_for_test(config::connection_ptr con, std::string_view table)
		: sql_builder(std::move(con), table) {}

	std::string build_delete_public() const { return build_delete(); }
};

// Needs an ORDER BY for a limit, like SQL Server
class ordered_limit_connection : public mock_connection {
  public:
	std::string_view limit_order(bool distinct) const noexcept override { return distinct ? "1" : "(SELECT 0)"; }
};

// Quotes like SQL Server, to show the builder uses the connection's escape()
class bracket_connection : public mock_connection {
  public:
	std::string escape(std::string_view str) const override { return std::format("[{}]", str); }
};

class mock_delete_limit_connection : public mock_connection {
  public:
	bool accepts_limit_and_order_for_update_and_delete() const override { return true; }
};

// ==============================================================================
// SELECT Statement Tests
// ==============================================================================

TEST(SqlBuilderTest, BasicSelect) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("SELECT *"));
	EXPECT_NE(std::string::npos, sql.find("FROM `users`"));
}

TEST(SqlBuilderTest, SelectWithColumns) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("id, name, email");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("SELECT id, name, email"));
}

TEST(SqlBuilderTest, SelectWithWhere) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	builder.add_where("id = ?", { 5 });
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("WHERE"));
	EXPECT_NE(std::string::npos, sql.find("id = ?"));

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(1, bind_values.size());
	EXPECT_EQ(5, bind_values[0].as_integer());
}

TEST(SqlBuilderTest, SelectWithMultipleWhereValues) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	attribute_vector values = { "John", 25 };
	builder.add_where("name = ? AND age > ?", values);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("WHERE"));
	EXPECT_NE(std::string::npos, sql.find("name = ? AND age > ?"));

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(2, bind_values.size());
	EXPECT_EQ("John", bind_values[0].as_string());
	EXPECT_EQ(25, bind_values[1].as_integer());
}

TEST(SqlBuilderTest, ChainedWhereClausesAreCombinedWithAnd) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	builder.add_where("active = ?", { true });
	builder.add_where("age > ?", { 21 });
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("WHERE (active = ?) AND (age > ?)"));

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(2, bind_values.size());
	EXPECT_TRUE(bind_values[0].as_bool());
	EXPECT_EQ(21, bind_values[1].as_integer());
}

TEST(SqlBuilderTest, SelectWithOrderBy) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	builder.add_order("name ASC");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("ORDER BY name ASC"));
}

TEST(SqlBuilderTest, SelectWithGroupBy) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "orders");

	builder.add_select("customer_id, COUNT(*)");
	builder.add_group("customer_id");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("GROUP BY customer_id"));
}

TEST(SqlBuilderTest, SelectWithHaving) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "orders");

	builder.add_select("customer_id, COUNT(*)");
	builder.add_group("customer_id");
	builder.add_having("COUNT(*) > 5");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("HAVING COUNT(*) > 5"));
}

TEST(SqlBuilderTest, SelectWithJoins) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("users.*, profiles.bio");
	builder.add_joins("INNER JOIN profiles ON users.id = profiles.user_id");
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("INNER JOIN profiles"));
}

TEST(SqlBuilderTest, SelectWithLimit) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	builder.set_limit(10);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("LIMIT 10"));
}

TEST(SqlBuilderTest, SelectWithLimitAndOffset) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("*");
	builder.set_limit(10);
	builder.set_offset(20);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("LIMIT 10"));
	EXPECT_NE(std::string::npos, sql.find("OFFSET 20"));
}

TEST(SqlBuilderTest, LimitOrderOnlyWithLimitAndNoOrder) {
	auto conn = std::make_shared<ordered_limit_connection>();
	sql_builder builder(conn, "users");
	EXPECT_EQ("SELECT * FROM `users`", builder.to_string());

	builder.set_limit(5);
	EXPECT_EQ("SELECT * FROM `users` ORDER BY (SELECT 0) LIMIT 5", builder.to_string());

	builder.add_select("DISTINCT name");
	EXPECT_EQ("SELECT DISTINCT name FROM `users` ORDER BY 1 LIMIT 5", builder.to_string());

	builder.add_order("name");
	EXPECT_EQ("SELECT DISTINCT name FROM `users` ORDER BY name LIMIT 5", builder.to_string());
}

TEST(SqlBuilderTest, LimitAndOffsetAboveInt32) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");
	constexpr std::int64_t limit{ std::int64_t{ INT32_MAX } + 1 };
	constexpr std::int64_t offset{ std::int64_t{ INT32_MAX } + 2 };
	builder.set_limit(limit);
	builder.set_offset(offset);
	EXPECT_EQ("SELECT * FROM `users` LIMIT 2147483648 OFFSET 2147483649", builder.to_string());
}

TEST(SqlBuilderTest, CompleteSelectQuery) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	builder.add_select("id, name");
	builder.add_where("age > ?", { 18 });
	builder.add_order("name ASC");
	builder.set_limit(10);
	builder.set_offset(5);

	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("SELECT id, name"));
	EXPECT_NE(std::string::npos, sql.find("FROM `users`"));
	EXPECT_NE(std::string::npos, sql.find("WHERE age > ?"));
	EXPECT_NE(std::string::npos, sql.find("ORDER BY name ASC"));
	EXPECT_NE(std::string::npos, sql.find("LIMIT 10"));
	EXPECT_NE(std::string::npos, sql.find("OFFSET 5"));
}

// ==============================================================================
// INSERT Statement Tests
// ==============================================================================

TEST(SqlBuilderTest, BasicInsert) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	string_vector names = { "name", "email", "age" };
	attribute_vector values = { "John", "john@example.com", 30 };

	builder.insert(names, values);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("INSERT INTO `users`"));
	EXPECT_NE(std::string::npos, sql.find("name"));
	EXPECT_NE(std::string::npos, sql.find("email"));
	EXPECT_NE(std::string::npos, sql.find("age"));
	EXPECT_NE(std::string::npos, sql.find("VALUES"));
	EXPECT_NE(std::string::npos, sql.find('?'));

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(3, bind_values.size());
	EXPECT_EQ("John", bind_values[0].as_string());
	EXPECT_EQ("john@example.com", bind_values[1].as_string());
	EXPECT_EQ(30, bind_values[2].as_integer());
}

TEST(SqlBuilderTest, InsertSingleColumn) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	string_vector names = { "name" };
	attribute_vector values = { "John" };

	builder.insert(names, values);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("INSERT INTO `users`"));
	EXPECT_NE(std::string::npos, sql.find("(`name`)"));
	EXPECT_NE(std::string::npos, sql.find("VALUES(?)"));
}

// ==============================================================================
// UPDATE Statement Tests
// ==============================================================================

TEST(SqlBuilderTest, BasicUpdate) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	string_vector names = { "name", "age" };
	attribute_vector values = { "Jane", 25 };

	builder.update(names, values);
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("UPDATE `users`"));
	EXPECT_NE(std::string::npos, sql.find("SET"));
	EXPECT_NE(std::string::npos, sql.find('?'));
}

TEST(SqlBuilderTest, UpdateWithWhere) {
	auto conn = std::make_shared<mock_connection>();
	sql_builder builder(conn, "users");

	string_vector names = { "name" };
	attribute_vector values = { "Jane" };

	builder.update(names, values);
	builder.add_where("id = ?", { 5 });
	std::string sql = builder.to_string();

	EXPECT_NE(std::string::npos, sql.find("UPDATE `users`"));
	EXPECT_NE(std::string::npos, sql.find("WHERE id = ?"));

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(2, bind_values.size());
	EXPECT_EQ("Jane", bind_values[0].as_string()); // UPDATE value first
	EXPECT_EQ(5, bind_values[1].as_integer());	   // WHERE value second
}

// ==============================================================================
// DELETE Statement Tests
// ==============================================================================

TEST(SqlBuilderTest, DeleteWithWhereUsesBindValues) {
	auto conn = std::make_shared<mock_connection>();
	delete_sql_builder_for_test builder(conn, "users");

	builder.add_where("id = ?", { 7 });
	std::string sql = builder.build_delete_public();

	EXPECT_EQ("DELETE FROM `users` WHERE id = ?", sql);
	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(1, bind_values.size());
	EXPECT_EQ(7, bind_values[0].as_integer());
}

TEST(SqlBuilderTest, DeleteWithOrderAndLimitOnAcceptingAdapter) {
	auto conn = std::make_shared<mock_delete_limit_connection>();
	delete_sql_builder_for_test builder(conn, "users");

	builder.add_where("active = ?", { true });
	builder.add_order("id DESC");
	builder.set_limit(2);

	std::string sql = builder.build_delete_public();
	EXPECT_EQ("DELETE FROM `users` WHERE active = ? ORDER BY id DESC LIMIT 2", sql);

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(1, bind_values.size());
	EXPECT_TRUE(bind_values[0].as_bool());
}

TEST(SqlBuilderTest, UpdateWithOrderAndLimitOnAcceptingAdapter) {
	auto conn = std::make_shared<mock_delete_limit_connection>();
	sql_builder builder(conn, "users");

	builder.update({ "name" }, { "Jane" });
	builder.add_where("active = ?", { true });
	builder.add_order("id DESC");
	builder.set_limit(1);

	std::string sql = builder.to_string();
	EXPECT_TRUE(sql.ends_with(" WHERE active = ? ORDER BY id DESC LIMIT 1")) << sql;

	const attribute_vector& bind_values = builder.get_bind_values();
	ASSERT_EQ(2, bind_values.size());
	EXPECT_EQ("Jane", bind_values[0].as_string());
	EXPECT_TRUE(bind_values[1].as_bool());
}

TEST(SqlBuilderTest, DmlOmitsOrderOnNonAcceptingAdapter) {
	auto conn = std::make_shared<mock_connection>();

	sql_builder remove(conn, "users");
	remove.remove();
	remove.add_where("active = ?", { false });
	remove.add_order("id");
	EXPECT_EQ("DELETE FROM `users` WHERE active = ?", remove.to_string());

	sql_builder update(conn, "users");
	update.update({ "name" }, { "Jane" });
	update.add_where("active = ?", { false });
	update.add_order("id");
	EXPECT_TRUE(update.to_string().ends_with(" WHERE active = ?"));
}

namespace {

// Builds the same DELETE and UPDATE with the given bounds; -1 means unset.
void expect_dml_bounds_throw(const config::connection_ptr& conn, std::int64_t limit, std::int64_t offset) {
	sql_builder remove(conn, "users");
	remove.remove();
	remove.set_limit(limit);
	remove.set_offset(offset);
	EXPECT_THROW((void)remove.to_string(), ex::activerecord) << "DELETE limit=" << limit << " offset=" << offset;

	sql_builder update(conn, "users");
	update.update({ "name" }, { "Jane" });
	update.set_limit(limit);
	update.set_offset(offset);
	EXPECT_THROW((void)update.to_string(), ex::activerecord) << "UPDATE limit=" << limit << " offset=" << offset;
}

} // namespace

TEST(SqlBuilderTest, DmlBoundsThrowOnNonAcceptingAdapter) {
	auto conn = std::make_shared<mock_connection>();
	expect_dml_bounds_throw(conn, 0, -1);
	expect_dml_bounds_throw(conn, 3, -1);
	expect_dml_bounds_throw(conn, -1, 0);
	expect_dml_bounds_throw(conn, -1, 2);
	expect_dml_bounds_throw(conn, 3, 2);
}

TEST(SqlBuilderTest, DmlOffsetThrowsOnAcceptingAdapter) {
	auto conn = std::make_shared<mock_delete_limit_connection>();
	expect_dml_bounds_throw(conn, -1, 0);
	expect_dml_bounds_throw(conn, -1, 2);
	expect_dml_bounds_throw(conn, 0, 0);
	expect_dml_bounds_throw(conn, 3, 2);
}

TEST(SqlBuilderTest, GeneratedStatementsQuoteTheTable) {
	sql_builder builder(std::make_shared<bracket_connection>(), "order");
	EXPECT_EQ("SELECT * FROM [order]", builder.to_string());

	builder.insert({}, {});
	EXPECT_EQ("INSERT INTO [order] DEFAULT VALUES", builder.to_string());
	builder.insert({ "user" }, { 1 });
	EXPECT_EQ("INSERT INTO [order]([user]) VALUES(?)", builder.to_string());

	builder.update({ "user" }, { 1 });
	EXPECT_EQ("UPDATE [order] SET [user] = ?", builder.to_string());

	builder.remove();
	EXPECT_EQ("DELETE FROM [order]", builder.to_string());
}

TEST(SqlBuilderTest, PreQuotedTablePassesThrough) {
	const sql_builder builder(std::make_shared<mock_connection>(), "`sales`.`orders`");
	EXPECT_EQ("SELECT * FROM `sales`.`orders`", builder.to_string());
}
