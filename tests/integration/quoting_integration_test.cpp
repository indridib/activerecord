// ============================================================================
// quoting_integration_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Generated SQL quotes table and primary-key names: reserved words and mixed-case names on every enabled adapter
//

#include "test_adapters.h"

#include <activerecord/model.h>
#include <activerecord/relations.h>
#include <activerecord/schema.h>
#include <activerecord/typed_model.h>
#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

#ifdef AR_SQLITE
#include <activerecord/adapters/sqlite_adapter.h>
#endif

using namespace ar;
using namespace ar::test;

namespace {

// Reserved words as table, primary-key and column names
struct QOrder : typed_model<QOrder> {
	static constexpr auto table_name{ "order" };
	static constexpr auto primary_key{ "user" };
	std::int64_t user{};
	std::string name{};
	static constexpr auto columns() {
		return ar::columns(col<&QOrder::user>("user"), col<&QOrder::name>("name").limit(50));
	}
};

struct QGroup : typed_model<QGroup> {
	static constexpr auto table_name{ "group" };
	static constexpr auto primary_key{ "user" };
	std::int64_t user{};
	std::int64_t order_id{};
	static constexpr auto columns() {
		return ar::columns(col<&QGroup::user>("user"), col<&QGroup::order_id>("order_id").references<QOrder>());
	}
};

// Only a primary key, and no tracked metadata: a new record inserts with no values
struct QTable : typed_model<QTable, false> {
	static constexpr auto table_name{ "table" };
	static constexpr auto primary_key{ "user" };
	std::int64_t user{};
	static constexpr auto columns() { return ar::columns(col<&QTable::user>("user")); }
};

// Mixed-case names; create_table() accepts only lowercase, so these tables are created with raw SQL
struct QCase : typed_model<QCase> {
	static constexpr auto table_name{ "QuoteCase" };
	static constexpr auto primary_key{ "Id" };
	std::int64_t id{};
	std::string name{};
	static constexpr auto columns() { return ar::columns(col<&QCase::id>("Id"), col<&QCase::name>("Name").limit(50)); }
};

struct QChild : typed_model<QChild> {
	static constexpr auto table_name{ "QuoteChild" };
	static constexpr auto primary_key{ "Id" };
	std::int64_t id{};
	std::int64_t case_id{};
	static constexpr auto columns() {
		return ar::columns(col<&QChild::id>("Id"), col<&QChild::case_id>("QuoteCaseId").references<QCase>());
	}
};

// Classic model with created_at, updated_at and version tracking
class QCheck : public model {
  public:
	QCheck() : model("check", "user") { init_record_tracking(true); }
};

class QuotingTest : public AdapterTest {
  protected:
	table_list table_definitions(AdapterType /*type*/) const override { return {}; }

	void SetUp() override {
		AdapterTest::SetUp();
		if (HasFatalFailure()) {
			return;
		}
		// Record every query; on SQLite this is a fresh database, so the tables are created on it
		adapter_ = make_counting(adapter_type(), statements_);
		config::instance().set_connections({ { "default", adapter_ } }, "default");
#ifdef AR_SQLITE
		if (adapter_type() == AdapterType::SQLite) {
			dynamic_cast<sqlite_adapter&>(*adapter_).foreign_keys(true);
		}
#endif
		for (const char* name : { "QuoteChild", "QuoteCase", "qi_items", "check", "table", "group", "order" }) {
			drop_table(adapter_->escape(name));
		}
		for (const char* name : { "order", "group", "table", "check", "qi_items", "QuoteCase", "QuoteChild" }) {
			tables_.push_back(adapter_->escape(name));
		}
		create_tables<QOrder, QGroup, QTable>();
		create_table(classic_schema("check"));
		create_table(classic_schema("qi_items"));
		const std::string pk{ adapter_->primary_key_sql() };
		const std::string name{ adapter_->column_type_sql(column_schema{ .type = column_type::string, .length = 50 }) };
		const std::string fk{ adapter_->column_type_sql(column_schema{ .type = column_type::bigint }) };
		adapter_->query(std::format("CREATE TABLE {} ({} {}, {} {})", q("QuoteCase"), q("Id"), pk, q("Name"), name),
						{});
		adapter_->query(
			std::format("CREATE TABLE {} ({} {}, {} {})", q("QuoteChild"), q("Id"), pk, q("QuoteCaseId"), fk), {});
	}

	static table_schema classic_schema(const std::string& table) {
		const auto column = [](const char* name, column_type type) {
			return column_schema{ .name = name, .type = type, .length = 50, .nullable = true };
		};
		return table_schema{ .name = table,
							 .primary_key = "user",
							 .columns = { column_schema{ .name = "user" }, column("name", column_type::string),
										  column("created_at", column_type::datetime),
										  column("updated_at", column_type::datetime),
										  column("version", column_type::bigint) } };
	}

	std::string q(const char* name) const { return adapter_->escape(name); }

	bool sent(const std::string& sql) const { return std::ranges::find(*statements_, sql) != statements_->end(); }

	bool sent_containing(const std::string& fragment) const {
		return std::ranges::any_of(*statements_, [&](const std::string& sql) { return sql.contains(fragment); });
	}

	// Value of one column of the row with this id, read with hand-written SQL
	attribute read(const char* table, const char* key, std::int64_t id, const char* column) const {
		auto stmt{ adapter_->query(std::format("SELECT {} FROM {} WHERE {} = ?", q(column), q(table), q(key)),
								   attribute_vector{ attribute{ id } }) };
		attribute_map row;
		if (stmt->fetch()) {
			stmt->get_attributes(row);
		}
		return row.contains(column) ? row.at(column) : attribute{};
	}

	std::int64_t rows(const char* table) const {
		auto stmt{ adapter_->query(std::format("SELECT COUNT(*) AS n FROM {}", q(table)), {}) };
		attribute_map row;
		if (stmt->fetch()) {
			stmt->get_attributes(row);
		}
		return row.contains("n") ? row.at("n").as_integer() : -1;
	}

	// Parent and child models through every generated query; Parent has a string member `name`
	template <class Parent, class Child, auto Fk> void exercise(const char* name_column) {
		Parent ann;
		ann.name = "Ann";
		ASSERT_TRUE(ann.save());
		Parent bob;
		bob.name = "Bob";
		ASSERT_TRUE(bob.save());
		const std::int64_t ann_id{ ann.get(Parent::primary_key).as_integer() };
		const std::int64_t bob_id{ bob.get(Parent::primary_key).as_integer() };

		ann.name = "Anna";
		ASSERT_TRUE(ann.save());
		EXPECT_EQ("Anna", read(Parent::table_name, Parent::primary_key, ann_id, name_column).as_string());

		EXPECT_EQ("Anna", query<Parent>().find(ann_id).name);
		EXPECT_TRUE(
			sent_containing(std::format(" FROM {} WHERE {} = ?", q(Parent::table_name), q(Parent::primary_key))));
		EXPECT_EQ("Bob", query<Parent>().find_optional(bob_id)->name);
		EXPECT_EQ(2U, query<Parent>().find(std::vector<std::int64_t>{ ann_id, bob_id }).size());
		EXPECT_TRUE(sent_containing(std::format("{} IN (?,?)", q(Parent::primary_key))));
		EXPECT_EQ("Bob", query<Parent>().last()->name);
		EXPECT_TRUE(sent_containing(std::format("ORDER BY {} DESC", q(Parent::primary_key))));

		Child child;
		child.*Fk = ann_id;
		ASSERT_TRUE(child.save());
		EXPECT_EQ(1, ar::has_many<Fk>(ann).count());
		EXPECT_EQ("Anna", ar::belongs_to<Fk>(child)->name);
		EXPECT_TRUE(ar::preload<Fk>(query<Child>().all()).contains(ann_id));
		EXPECT_EQ(1U, ar::preload_children<Fk>(query<Parent>().all())[ann_id].size());

		EXPECT_TRUE(child.destroy());
		EXPECT_TRUE(bob.destroy());
		EXPECT_EQ(1, query<Parent>().count());
		EXPECT_FALSE(query<Parent>().find_optional(bob_id).has_value());
	}

	const std::vector<std::string>* statements_{ nullptr };
};

TEST_P(QuotingTest, ReservedWordsThroughTypedCalls) {
	exercise<QOrder, QGroup, &QGroup::order_id>("name");
}

TEST_P(QuotingTest, MixedCaseNamesKeepTheirCase) {
	exercise<QCase, QChild, &QChild::case_id>("Name");
}

TEST_P(QuotingTest, EmptyInsertUsesTheQuotedTable) {
	QTable first;
	ASSERT_TRUE(first.save());
	const bool returns_key{ adapter_type() == AdapterType::PostgreSQL || adapter_type() == AdapterType::SQLite };
	EXPECT_TRUE(sent(std::format("INSERT INTO {} {}{}", q("table"), adapter_->default_values_insert_clause(),
								 returns_key ? " RETURNING " + q("user") : "")));
	QTable second;
	ASSERT_TRUE(second.save());
	EXPECT_LT(0, first.user);
	EXPECT_NE(first.user, second.user);
	EXPECT_EQ(second.user, query<QTable>().find(second.user).user);
	EXPECT_EQ(2, rows("table"));
}

TEST_P(QuotingTest, ClassicModelLocksWithQuotedNames) {
	QCheck live;
	live.set("name", "Ann");
	ASSERT_TRUE(live.save());
	EXPECT_EQ(1, live.get("version").as_integer());
	QCheck stale{ live };

	live.set("name", "Bob");
	ASSERT_TRUE(live.save());
	EXPECT_TRUE(statements_->back().ends_with(std::format(" WHERE {} = ? AND {} = ?", q("user"), q("version"))))
		<< statements_->back();
	EXPECT_EQ("Bob", read("check", "user", live.get("user").as_integer(), "name").as_string());

	stale.set("name", "Cy");
	EXPECT_THROW(stale.save(), ex::stale_record);
	EXPECT_THROW(stale.destroy(), ex::stale_record);
	EXPECT_EQ(1, rows("check"));

	EXPECT_TRUE(live.destroy());
	EXPECT_EQ(std::format("DELETE FROM {} WHERE {} = ? AND {} = ?", q("check"), q("user"), q("version")),
			  statements_->back());
	EXPECT_EQ(0, rows("check"));
}

TEST_P(QuotingTest, EscapeDoublesTheClosingQuoteAndPassesQuotedNamesThrough) {
	const auto [open, close] = [this]() -> std::pair<char, char> {
		switch (adapter_type()) {
		case AdapterType::PostgreSQL:
			return { '"', '"' };
		case AdapterType::MSSQL:
			return { '[', ']' };
		default:
			return { '`', '`' };
		}
	}();
	const std::string plain{ "qi_items" };
	const std::string inner{ std::format("a{}b", close) };
	EXPECT_EQ(std::format("{}qi_items{}", open, close), adapter_->escape(plain));
	EXPECT_EQ(std::format("{0}a{1}{1}b{1}", open, close), adapter_->escape(inner));
	EXPECT_EQ(adapter_->escape(plain), adapter_->escape(adapter_->escape(plain)));
	EXPECT_EQ(adapter_->escape(inner), adapter_->escape(adapter_->escape(inner)));
	const std::string one_sided{ std::format("{}x", open) };
	EXPECT_NE(one_sided, adapter_->escape(one_sided));
	EXPECT_TRUE(adapter_->escape(one_sided).ends_with(close));

	const std::string table{ adapter_->escape(plain) }; // outlives the model, which keeps a view of it
	model item{ table, "user" };
	item.set("name", "Ann");
	ASSERT_TRUE(item.save());
	EXPECT_TRUE(sent_containing(std::format("INSERT INTO {}(", table)));
	item.set("name", "Bob");
	ASSERT_TRUE(item.save());
	EXPECT_EQ("Bob", read("qi_items", "user", item.get("user").as_integer(), "name").as_string());
	EXPECT_TRUE(item.destroy());
	EXPECT_EQ(0, rows("qi_items"));
}

} // namespace

INSTANTIATE_TEST_SUITE_P(AllAdapters, QuotingTest, ::testing::ValuesIn(enabled_adapters()), adapter_param_name);
