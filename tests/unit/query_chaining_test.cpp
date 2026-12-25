// ============================================================================
// query_chaining_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Unit tests for chaining query<T> calls on named and temporary queries
//

#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/config.h>
#include <activerecord/datetime.h>
#include <activerecord/schema.h>
#include <activerecord/sql_builder.h>
#include <activerecord/typed_model.h>
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <memory>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

using namespace ar;

namespace {

struct User : typed_model<User> {
	static constexpr auto table_name{ "qc_users" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::string name{};
	bool active{};
	datetime created_at{};

	static constexpr auto columns() {
		return ar::columns(col<&User::id>("id"), col<&User::name>("name"), col<&User::active>("active"),
						   col<&User::created_at>("created_at"));
	}
};

class QueryChainingTest : public ::testing::Test {
  protected:
	void SetUp() override {
		conn_ = std::make_shared<sqlite_adapter>(":memory:");
		config::instance().set_connections({ { "default", conn_ } }, "default");
		create_table<User>({});
	}

	void TearDown() override { config::instance().set_connections({}, ""); }

	static void add_user(const std::string& name, bool active) {
		User user;
		user.name = name;
		user.active = active;
		ASSERT_TRUE(user.save());
	}

	// Each row gets its own created_at, one second apart; the save() path would set it to now
	void add_users_with_times(int count) const {
		for (int i = 0; i < count; ++i) {
			conn_->query("INSERT INTO qc_users (name, active, created_at) VALUES (?, ?, ?)",
						 { std::format("u{:03}", i), true, std::int64_t{ 1'700'000'000 } + i });
		}
	}

	std::shared_ptr<sqlite_adapter> conn_{};
};

} // namespace

// docs/query_api.md, Lazy Iteration: the first loop exactly as documented
TEST_F(QueryChainingTest, FirstDocumentedLoop) {
	add_user("Ann", true);
	add_user("Bob", false);
	add_user("Cy", true);

	std::vector<std::string> names;
	for (const User& user : ar::query<User>().where("active = ?", true)) {
		names.push_back(user.get("name").as_string());
	}
	std::ranges::sort(names); // the documented loop has no ORDER BY
	EXPECT_EQ((std::vector<std::string>{ "Ann", "Cy" }), names);
}

// docs/query_api.md, Lazy Iteration: the second loop exactly as documented
TEST_F(QueryChainingTest, SecondDocumentedLoop) {
	add_users_with_times(120);

	std::vector<std::string> names;
	int count = 0;
	for (const User& user : ar::query<User>().order("created_at DESC")) {
		names.push_back(user.name);
		if (++count >= 100)
			break;
	}
	std::vector<std::string> expected;
	for (int i = 119; i >= 20; --i) {
		expected.push_back(std::format("u{:03}", i));
	}
	EXPECT_EQ(expected, names);
}

TEST_F(QueryChainingTest, LongChainOnTemporary) {
	add_users_with_times(10);

	std::vector<std::string> names;
	for (const User& user :
		 ar::query<User>().select("id, name").where("active = ?", true).order("name DESC").limit(3)) {
		names.push_back(user.name);
	}
	EXPECT_EQ((std::vector<std::string>{ "u009", "u008", "u007" }), names);
}

TEST_F(QueryChainingTest, StoredViewOverChainedTemporary) {
	add_user("Ann", true);
	add_user("Bob", false);

	auto names =
		ar::query<User>().where("active = ?", true) | std::views::transform([](const User& u) { return u.name; });
	std::vector<std::string> result;
	for (const std::string& name : names) {
		result.push_back(name);
	}
	EXPECT_EQ((std::vector<std::string>{ "Ann" }), result);
}

TEST_F(QueryChainingTest, NamedChainReturnsSameObject) {
	ar::query<User> q;
	EXPECT_EQ(&q, &q.where("active = ?", true).order("name"));
	EXPECT_NE(std::string::npos, q.to_sql().find("WHERE"));
	EXPECT_NE(std::string::npos, q.to_sql().find("ORDER BY name"));
}

namespace {

// A query subclass that hides a builder helper; chaining must still use the base query's
struct DerivedQuery : ar::query<User> {
	void add_where() = delete;
};

} // namespace

using Q = ar::query<User>;
static_assert(std::same_as<decltype(std::declval<Q&>().where("x")), Q&>);
static_assert(std::same_as<decltype(std::declval<Q&>().order("x")), Q&>);
static_assert(std::same_as<decltype(std::declval<Q>().where("x")), Q>);
static_assert(std::same_as<decltype(std::declval<Q>().order("x")), Q>);
static_assert(std::same_as<decltype(std::declval<Q>().distinct()), Q>);
static_assert(std::same_as<decltype(std::declval<DerivedQuery&>().where("x")), Q&>);
static_assert(std::same_as<decltype(std::declval<DerivedQuery>().where("x")), Q>);

template <class X>
concept can_chain = requires(X x) { x.where("x"); };
static_assert(can_chain<Q&>);
static_assert(!can_chain<const Q&>);

TEST_F(QueryChainingTest, DerivedQueryChainsThroughBase) {
	DerivedQuery d;
	ar::query<User>& result = d.where("active = ?", true);
	EXPECT_EQ(static_cast<ar::query<User>*>(&d), &result);
	EXPECT_NE(std::string::npos, d.to_sql().find("WHERE"));
}
