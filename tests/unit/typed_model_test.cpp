// ============================================================================
// typed_model_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Unit tests for typed_model<T>
//

#include <activerecord/config.h>
#include <activerecord/sql_builder.h>
#include <activerecord/typed_model.h>
#include <concepts>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace ar;

class typed_test_statement : public statement {
  public:
	explicit typed_test_statement(std::vector<attribute_map> rows, std::size_t affected_rows = 1)
		: rows_(std::move(rows)), affected_rows_(affected_rows) {}

	void execute(const std::string&, const attribute_vector&) override {}

	bool fetch() override {
		if (index_ >= rows_.size()) {
			return false;
		}
		++index_;
		return true;
	}

	std::size_t affected_rows() const noexcept override { return affected_rows_; }

	void get_attributes(attribute_map& attrs) override {
		if (index_ == 0 || index_ > rows_.size()) {
			attrs.clear();
			return;
		}
		attrs = rows_[index_ - 1];
	}

  private:
	std::vector<attribute_map> rows_{};
	std::size_t index_{ 0 };
	std::size_t affected_rows_{ 0 };
};

class typed_test_connection : public connection {
  public:
	std::size_t insert_id() const override { return 1; }

	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector&) override {
		last_sql = sql;
		++calls;
		if (!queued_.empty()) {
			auto stmt = std::move(queued_.front());
			queued_.erase(queued_.begin());
			return stmt;
		}
		return std::make_unique<typed_test_statement>(std::vector<attribute_map>{}, 1);
	}

	void begin_transaction() override {}
	void commit() override {}
	void rollback() override {}

	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override {
		if (limit >= 0) {
			sql += std::format(" LIMIT {}", limit);
			if (offset >= 0) {
				sql += std::format(" OFFSET {}", offset);
			}
		}
	}

	void queue(std::unique_ptr<statement> stmt) { queued_.push_back(std::move(stmt)); }

	std::string last_sql{};
	int calls{ 0 };

  private:
	std::vector<std::unique_ptr<statement>> queued_{};
};

struct typed_user : typed_model<typed_user> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;
	using model::new_record_;

	long id{};
	std::string name{};
	std::string email{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_user::id>("id"), ar::col<&typed_user::name>("name"),
						   ar::col<&typed_user::email>("email"));
	}
};

struct typed_user_tracking_off : typed_model<typed_user_tracking_off, false> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;
	using model::new_record_;

	long id{};
	std::string name{};
	ar::datetime updated_at{};
	int64_t version{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_user_tracking_off::id>("id"), ar::col<&typed_user_tracking_off::name>("name"),
						   ar::col<&typed_user_tracking_off::updated_at>("updated_at"),
						   ar::col<&typed_user_tracking_off::version>("version"));
	}
};

// NOLINTNEXTLINE(performance-enum-size) -- int32_t base is deliberate: exercises enum <-> INTEGER mapping
enum class task_state : int32_t { pending = 0, running = 1, done = 2 };

struct typed_task : typed_model<typed_task> {
	static constexpr auto table_name{ "tasks" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;
	using model::new_record_;

	long id{};
	task_state state{ task_state::pending };

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_task::id>("id"), ar::col<&typed_task::state>("state"));
	}
};

class TypedModelTest : public ::testing::Test {
  protected:
	void SetUp() override {
		connection_ = std::make_shared<typed_test_connection>();
		config::connection_map connections;
		connections["default"] = connection_;
		config::instance().set_connections(connections, "default");
	}

	std::shared_ptr<typed_test_connection> connection_{};
};

TEST_F(TypedModelTest, QueryFirstSyncsMembersFromAttributes) {
	attribute_map row;
	row["id"] = 7;
	row["name"] = "Alice";
	row["email"] = "alice@example.com";
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row }));

	auto user = query<typed_user>().first();
	ASSERT_TRUE(user.has_value());
	EXPECT_EQ(7, user->id);
	EXPECT_EQ("Alice", user->name);
	EXPECT_EQ("alice@example.com", user->email);
}

TEST_F(TypedModelTest, QueryIteratorSyncsMembersFromAttributes) {
	attribute_map row1;
	row1["id"] = 1;
	row1["name"] = "A";
	row1["email"] = "a@example.com";
	attribute_map row2;
	row2["id"] = 2;
	row2["name"] = "B";
	row2["email"] = "b@example.com";
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row1, row2 }));

	auto users = query<typed_user>().all();
	ASSERT_EQ(2u, users.size());
	EXPECT_EQ(1, users[0].id);
	EXPECT_EQ("A", users[0].name);
	EXPECT_EQ(2, users[1].id);
	EXPECT_EQ("B", users[1].name);
}

TEST_F(TypedModelTest, SyncToAttributesOnlyMarksChangedMembersDirty) {
	typed_user user;
	user.attributes_["id"] = 10;
	user.attributes_["name"] = "Jane";
	user.attributes_["email"] = "jane@example.com";
	user.new_record_ = false;
	user.sync_from_attributes();
	user.reset_dirty();

	user.sync_to_attributes();
	EXPECT_FALSE(user.is_dirty());

	user.email = "new@example.com";
	user.sync_to_attributes();
	EXPECT_TRUE(user.attribute_is_dirty("email"));
	EXPECT_FALSE(user.attribute_is_dirty("name"));
	EXPECT_FALSE(user.attribute_is_dirty("id"));
}

TEST_F(TypedModelTest, PersistedPrimaryKeyMutationThrowsOnSave) {
	typed_user user;
	user.attributes_["id"] = 42;
	user.attributes_["name"] = "Jane";
	user.attributes_["email"] = "jane@example.com";
	user.new_record_ = false;
	user.sync_from_attributes();
	user.reset_dirty();

	user.id = 43;
	EXPECT_THROW(user.save(false), ex::readonly);
}

TEST_F(TypedModelTest, PersistedRecordWithoutLoadedPrimaryKeyCannotBeSaved) {
	attribute_map row;
	row["name"] = "Jane";
	row["email"] = "jane@example.com";
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row }));

	auto user = query<typed_user>().select("name, email").first_or_throw();
	EXPECT_FALSE(user.is_new_record());

	user.id = 2;
	user.name = "Changed";
	EXPECT_NO_THROW(user.sync_to_attributes());
	EXPECT_FALSE(user.attributes_.contains("id"));
	EXPECT_TRUE(user.is_valid());
	EXPECT_THROW(user.save(false), ex::readonly);
	EXPECT_FALSE(user.attributes_.contains("id"));
}

TEST_F(TypedModelTest, LoadedUnchangedPrimaryKeySavesNormally) {
	attribute_map row;
	row["id"] = 5;
	row["name"] = "Jane";
	row["email"] = "jane@example.com";
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row }));

	auto user = query<typed_user>().first_or_throw();
	user.name = "Changed";
	EXPECT_TRUE(user.save(false));
	EXPECT_EQ(5, user.id);
	EXPECT_EQ(5, user.get("id").as_integer());
}

TEST_F(TypedModelTest, SaveSyncsGeneratedPrimaryKeyBackToMembers) {
	typed_user user;
	user.name = "New User";
	user.email = "new@example.com";

	EXPECT_TRUE(user.save(false));
	EXPECT_EQ(1, user.id);

	// No member changes; should not throw due to stale member/snapshot state.
	EXPECT_NO_THROW(user.save(false));
}

TEST_F(TypedModelTest, TypedModelCanDisableRecordMetadataTracking) {
	typed_user_tracking_off user;
	user.attributes_["id"] = 11;
	user.attributes_["name"] = "Frozen";
	user.attributes_["updated_at"] = ar::datetime{ 2024, 6, 15, 10, 0, 0 };
	user.attributes_["version"] = static_cast<int64_t>(7);
	user.new_record_ = false;
	user.sync_from_attributes();
	user.reset_dirty();

	user.name = "Changed";

	// Simulate zero affected rows. With version tracking enabled this would throw stale_record.
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{}, 0));
	EXPECT_NO_THROW(user.save(false));
	EXPECT_EQ(7, user.version);
	const auto expected_updated_at = ar::datetime{ 2024, 6, 15, 10, 0, 0 }.timestamp();
	EXPECT_EQ(expected_updated_at, user.updated_at.timestamp());
}

TEST_F(TypedModelTest, QueryFirstSyncsEnumMembersFromAttributes) {
	attribute_map row;
	row["id"] = 3;
	row["state"] = static_cast<int64_t>(2);
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row }));

	auto task = query<typed_task>().first();
	ASSERT_TRUE(task.has_value());
	EXPECT_EQ(3, task->id);
	EXPECT_EQ(task_state::done, task->state);
}

TEST_F(TypedModelTest, SyncToAttributesConvertsEnumMembersToIntegerAttributes) {
	typed_task task;
	task.id = 9;
	task.state = task_state::running;

	task.sync_to_attributes();

	ASSERT_TRUE(task.isset("state"));
	EXPECT_EQ(1, task.attributes_["state"].as_integer());
}

// Integer range checks between members and attributes
enum class small_enum : std::int8_t { zero = 0 };
// NOLINTNEXTLINE(performance-enum-size) -- char16_t base is deliberate: character types are not std::in_range types
enum class wide_enum : char16_t { zero = 0 };
enum class flag_enum : bool { off = false, on = true };
// NOLINTNEXTLINE(performance-enum-size) -- uint64_t base is deliberate: values above INT64_MAX
enum class big_enum : std::uint64_t { zero = 0 };

struct typed_ints : typed_model<typed_ints> {
	static constexpr auto table_name{ "ints" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;

	std::int64_t id{};
	int i{};
	long l{};
	std::optional<int> oi{};
	small_enum e8{};
	unsigned u{};
	char c{};
	wide_enum w{};
	flag_enum f{};
	std::optional<flag_enum> of{};
	std::uint64_t u64{};
	std::optional<std::uint64_t> ou64{};
	big_enum eu64{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_ints::id>("id"), ar::col<&typed_ints::i>("i"), ar::col<&typed_ints::l>("l"),
						   ar::col<&typed_ints::oi>("oi"), ar::col<&typed_ints::e8>("e8"), ar::col<&typed_ints::u>("u"),
						   ar::col<&typed_ints::c>("c"), ar::col<&typed_ints::w>("w"), ar::col<&typed_ints::f>("f"),
						   ar::col<&typed_ints::of>("of"), ar::col<&typed_ints::u64>("u64"),
						   ar::col<&typed_ints::ou64>("ou64"), ar::col<&typed_ints::eu64>("eu64"));
	}

	// A record loaded with one column set to value
	static typed_ints read(const std::string& column, const attribute& value) {
		typed_ints record;
		record.attributes_[column] = value;
		record.sync_from_attributes();
		return record;
	}
};

struct typed_big_default : typed_model<typed_big_default> {
	static constexpr auto table_name{ "big_defaults" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;

	std::int64_t id{};
	std::uint64_t big{ std::numeric_limits<std::uint64_t>::max() };

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_big_default::id>("id"), ar::col<&typed_big_default::big>("big"));
	}
};

namespace {

constexpr std::int64_t int32_max{ std::numeric_limits<std::int32_t>::max() };
constexpr std::uint64_t int64_max{ std::numeric_limits<std::int64_t>::max() };
constexpr std::int64_t char_max{ std::numeric_limits<char>::max() };

// The ex::activerecord message thrown by f, or "" if it does not throw one
template <class F> std::string activerecord_error(F f) {
	try {
		f();
	} catch (const ex::activerecord& e) {
		return e.what();
	}
	return {};
}

} // namespace

TEST_F(TypedModelTest, IntegerReadsThatFitAreUnchanged) {
	EXPECT_EQ(std::numeric_limits<int>::max(), typed_ints::read("i", attribute{ int32_max }).i);
	EXPECT_EQ(std::numeric_limits<int>::min(), typed_ints::read("i", attribute{ -int32_max - 1 }).i);
	EXPECT_EQ(5, typed_ints::read("oi", attribute{ std::int64_t{ 5 } }).oi);
	EXPECT_FALSE(typed_ints::read("oi", attribute{}).oi.has_value());
	EXPECT_EQ(127, static_cast<int>(typed_ints::read("e8", attribute{ std::int64_t{ 127 } }).e8));
	EXPECT_EQ(std::numeric_limits<char>::max(), typed_ints::read("c", attribute{ char_max }).c);
	EXPECT_EQ(65535, static_cast<int>(typed_ints::read("w", attribute{ std::int64_t{ 65535 } }).w));
	EXPECT_EQ(2, typed_ints::read("i", attribute{ 2.7 }).i);
	EXPECT_EQ(42, typed_ints::read("i", attribute{ std::string{ "42" } }).i);
}

TEST_F(TypedModelTest, TextReadsIntoFloatingPointKeepTheFraction) {
	const auto read = []<class Member>(Member, const char* text) {
		return ar::detail::from_attribute<Member>(attribute{ text }, "ints", "d");
	};
	EXPECT_DOUBLE_EQ(2.5, read(0.0, "2.5"));
	EXPECT_FLOAT_EQ(2.5F, read(0.0F, "2.5"));
	EXPECT_DOUBLE_EQ(-1500.0, read(0.0, " -1.5e3"));
	EXPECT_DOUBLE_EQ(7.0, read(0.0, "+7"));
	EXPECT_DOUBLE_EQ(2.5, read(0.0, "2.5kg")); // the number it starts with, as for integer members

	for (const char* text : { "", "abc", "+-2.5", "nan", "info" }) {
		EXPECT_THROW(read(0.0, text), std::invalid_argument) << text;
	}
	EXPECT_THROW(read(0.0, "1e999"), std::out_of_range);
	EXPECT_THROW(read(0.0F, "1e40"), std::out_of_range);
	EXPECT_THROW(read(0.0F, "1e-50"), std::out_of_range);
	EXPECT_DOUBLE_EQ(1e40, read(0.0, "1e40"));
}

TEST_F(TypedModelTest, FractionsReadIntoBoolAsTrue) {
	const auto read = [](const attribute& value) { return ar::detail::from_attribute<bool>(value, "ints", "f"); };
	EXPECT_TRUE(read(attribute{ 0.5 }));
	EXPECT_TRUE(read(attribute{ "0.5" }));
	EXPECT_TRUE(read(attribute{ "1" }));
	EXPECT_TRUE(read(attribute{ "1e400" }));
	EXPECT_TRUE(read(attribute{ "1e-400" }));
	EXPECT_FALSE(read(attribute{ 0.0 }));
	EXPECT_FALSE(read(attribute{ "0" }));
	EXPECT_FALSE(read(attribute{ "0e400" }));
	EXPECT_THROW(read(attribute{ "abc" }), std::invalid_argument);
}

TEST_F(TypedModelTest, IntegerReadsThatDoNotFitThrowNamingTableAndColumn) {
	const auto read = [](const char* column, std::int64_t value) {
		return activerecord_error([&] { typed_ints::read(column, attribute{ value }); });
	};
	EXPECT_NE(std::string::npos, read("i", int32_max + 1).find("ints.i"));
	EXPECT_NE(std::string::npos, read("i", -int32_max - 2).find("ints.i"));
	EXPECT_NE(std::string::npos, read("oi", int32_max + 1).find("ints.oi"));
	EXPECT_NE(std::string::npos, read("e8", 128).find("ints.e8"));
	EXPECT_NE(std::string::npos, read("u", -1).find("ints.u"));
	EXPECT_NE(std::string::npos, read("c", char_max + 1).find("ints.c"));
	EXPECT_NE(std::string::npos, read("w", 65536).find("ints.w"));
	EXPECT_NE(std::string::npos, read("w", -1).find("ints.w"));
}

TEST_F(TypedModelTest, LongReadsCheckThePlatformsWidth) {
	if constexpr (sizeof(long) == 4) {
		EXPECT_NE(std::string::npos,
				  activerecord_error([] { typed_ints::read("l", attribute{ int32_max + 1 }); }).find("ints.l"));
	} else {
		EXPECT_EQ(int32_max + 1, typed_ints::read("l", attribute{ int32_max + 1 }).l);
	}
}

TEST_F(TypedModelTest, BoolEnumReadsNonzeroAsTrue) {
	EXPECT_EQ(flag_enum::off, typed_ints::read("f", attribute{ std::int64_t{ 0 } }).f);
	for (const std::int64_t value : { 1, 2, -1 }) {
		EXPECT_EQ(flag_enum::on, typed_ints::read("f", attribute{ value }).f) << value;
		EXPECT_EQ(flag_enum::on, typed_ints::read("of", attribute{ value }).of) << value;
	}
	EXPECT_EQ(flag_enum::off, typed_ints::read("of", attribute{ std::int64_t{ 0 } }).of);
}

TEST_F(TypedModelTest, DoublesOutsideInt64ThrowOnIntegerRead) {
	EXPECT_THROW(typed_ints::read("id", attribute{ std::numeric_limits<double>::quiet_NaN() }), std::out_of_range);
	EXPECT_THROW(typed_ints::read("id", attribute{ 0x1p63 }), std::out_of_range);
}

TEST_F(TypedModelTest, UnsignedWritesAboveInt64MaxThrowNamingTableAndColumn) {
	typed_ints fits;
	fits.u64 = int64_max;
	fits.ou64 = int64_max;
	fits.eu64 = static_cast<big_enum>(int64_max);
	fits.sync_to_attributes();
	EXPECT_EQ(std::numeric_limits<std::int64_t>::max(), fits.attributes_["u64"].as_integer());
	EXPECT_EQ(std::numeric_limits<std::int64_t>::max(), fits.attributes_["ou64"].as_integer());
	EXPECT_EQ(std::numeric_limits<std::int64_t>::max(), fits.attributes_["eu64"].as_integer());

	typed_ints plain;
	plain.u64 = int64_max + 1;
	EXPECT_NE(std::string::npos, activerecord_error([&] { plain.sync_to_attributes(); }).find("ints.u64"));
	EXPECT_THROW(plain.is_valid(), ex::activerecord);

	typed_ints optional;
	optional.ou64 = int64_max + 1;
	EXPECT_NE(std::string::npos, activerecord_error([&] { optional.sync_to_attributes(); }).find("ints.ou64"));

	typed_ints enumerated;
	enumerated.eu64 = static_cast<big_enum>(int64_max + 1);
	EXPECT_NE(std::string::npos, activerecord_error([&] { enumerated.sync_to_attributes(); }).find("ints.eu64"));
}

TEST_F(TypedModelTest, BoolEnumWritesZeroOrOne) {
	typed_ints record;
	record.f = flag_enum::on;
	record.of = flag_enum::on;
	record.sync_to_attributes();
	EXPECT_EQ(1, record.attributes_["f"].as_integer());
	EXPECT_EQ(1, record.attributes_["of"].as_integer());

	record.f = flag_enum::off;
	record.of = flag_enum::off;
	record.sync_to_attributes();
	EXPECT_EQ(0, record.attributes_["f"].as_integer());
	EXPECT_EQ(0, record.attributes_["of"].as_integer());
}

TEST_F(TypedModelTest, LoadingChecksMembersTheRowLeavesOut) {
	typed_big_default record;
	record.attributes_["id"] = std::int64_t{ 1 };
	EXPECT_NE(std::string::npos, activerecord_error([&] { record.sync_from_attributes(); }).find("big_defaults.big"));
}

TEST_F(TypedModelTest, CountReturnsInt64WithoutNarrowing) {
	static_assert(std::same_as<decltype(query<typed_user>().count()), std::int64_t>);
	attribute_map row;
	row["COUNT(*)"] = std::int64_t{ 3'000'000'000 };
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{ row }));
	EXPECT_EQ(std::int64_t{ 3'000'000'000 }, query<typed_user>().count());
}

TEST_F(TypedModelTest, DeleteAllReturnsTheAffectedRowCount) {
	static_assert(std::same_as<decltype(query<typed_user>().delete_all()), std::size_t>);
	const std::size_t rows{ 3'000'000'000U };
	connection_->queue(std::make_unique<typed_test_statement>(std::vector<attribute_map>{}, rows));
	EXPECT_EQ(rows, query<typed_user>().delete_all());
}

TEST_F(TypedModelTest, LimitAndOffsetAreSixtyFourBit) {
	(void)query<typed_user>().limit(int32_max + 1).offset(int32_max + 2).all();
	EXPECT_EQ(std::format("SELECT * FROM `users` LIMIT {} OFFSET {}", int32_max + 1, int32_max + 2),
			  connection_->last_sql);
}

TEST_F(TypedModelTest, FindPicksTheOverloadForItsArgument) {
	static_assert(std::same_as<decltype(query<typed_user>().find({ 1, 2, 3 })), std::vector<typed_user>>);
	static_assert(std::same_as<decltype(query<typed_user>().find(5)), typed_user>);
	const std::vector<std::int64_t> ids{ int32_max + 1, int32_max + 2 };
	EXPECT_TRUE(query<typed_user>().find(ids).empty());
}

TEST_F(TypedModelTest, GeneratedQueriesQuoteTableAndPrimaryKey) {
	EXPECT_FALSE(query<typed_user>().find_optional(1).has_value());
	EXPECT_EQ("SELECT * FROM `users` WHERE `id` = ? LIMIT 1", connection_->last_sql);

	EXPECT_THROW(query<typed_user>().find(1), ex::item_not_found);
	EXPECT_EQ("SELECT * FROM `users` WHERE `id` = ? LIMIT 1", connection_->last_sql);

	EXPECT_TRUE(query<typed_user>().find(std::vector<std::int64_t>{ 1, 2 }).empty());
	EXPECT_EQ("SELECT * FROM `users` WHERE `id` IN (?,?)", connection_->last_sql);

	EXPECT_FALSE(query<typed_user>().last().has_value());
	EXPECT_EQ("SELECT * FROM `users` ORDER BY `id` DESC LIMIT 1", connection_->last_sql);

	EXPECT_FALSE(query<typed_user>().order("name ASC").last().has_value());
	EXPECT_EQ("SELECT * FROM `users` ORDER BY name DESC LIMIT 1", connection_->last_sql);
}

// A locked model whose before_save hook counts calls and can raise the version
struct typed_locked : typed_model<typed_locked> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	using model::attributes_;
	using model::new_record_;

	long id{};
	std::string name{};
	ar::datetime updated_at{};
	int64_t version{};
	int before_save_calls{ 0 };
	bool raise_version{ false };

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_locked::id>("id"), ar::col<&typed_locked::name>("name"),
						   ar::col<&typed_locked::updated_at>("updated_at"),
						   ar::col<&typed_locked::version>("version"));
	}

	bool before_save() {
		++before_save_calls;
		if (raise_version) {
			version = std::numeric_limits<int64_t>::max();
		}
		return true;
	}

	void make_persisted(int64_t loaded_version) {
		attributes_["id"] = 1;
		attributes_["name"] = "Alice";
		attributes_["updated_at"] = ar::datetime{ 2024, 6, 15, 10, 0, 0 };
		attributes_["version"] = loaded_version;
		new_record_ = false;
		sync_from_attributes();
		reset_dirty();
	}
};

TEST_F(TypedModelTest, SaveRejectsVersionAtMaximum) {
	typed_locked user;
	user.make_persisted(std::numeric_limits<int64_t>::max());
	user.name = "Bob";
	const std::string before{ std::to_string(user.attributes_) };

	EXPECT_THROW(user.save(), ex::activerecord);
	EXPECT_EQ(0, user.before_save_calls);
	EXPECT_EQ(before, std::to_string(user.attributes_));
	EXPECT_EQ(0, connection_->calls);
}

TEST_F(TypedModelTest, SaveRejectsVersionRaisedToMaximum) {
	typed_locked user;
	user.make_persisted(5);
	user.name = "Bob";
	user.raise_version = true;
	const ar::attribute updated_at{ user.attributes_.at("updated_at") };

	EXPECT_THROW(user.save(), ex::activerecord);
	EXPECT_EQ(1, user.before_save_calls);
	EXPECT_EQ(updated_at.as_date().timestamp(), user.attributes_.at("updated_at").as_date().timestamp());
	EXPECT_EQ(0, connection_->calls);
}

// ==============================================================================
// Keys returned by the INSERT itself
// ==============================================================================

namespace {

class returning_typed_statement : public typed_test_statement {
  public:
	explicit returning_typed_statement(ar::attribute key)
		: typed_test_statement(std::vector<attribute_map>{}), key_(std::move(key)) {}

	ar::attribute returned_key() override { return key_; }

  private:
	ar::attribute key_{};
};

class returning_typed_connection : public typed_test_connection {
  public:
	std::string insert_returning_sql(std::string_view) const override { return " RETURNING id"; }
};

struct typed_unmapped_key : typed_model<typed_unmapped_key> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	std::string name{};

	static constexpr auto columns() { return ar::columns(ar::col<&typed_unmapped_key::name>("name")); }
};

struct typed_hooked : typed_model<typed_hooked> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::string name{};
	int success_hooks{ 0 };

	static constexpr auto columns() {
		return ar::columns(ar::col<&typed_hooked::id>("id"), ar::col<&typed_hooked::name>("name"));
	}

	void after_create() { ++success_hooks; }
	void after_save() { ++success_hooks; }
};

} // namespace

TEST_F(TypedModelTest, ReturnedKeyWithoutAMemberIsKept) {
	const auto connection{ std::make_shared<returning_typed_connection>() };
	config::instance().set_connections({ { "default", connection } }, "default");
	connection->queue(std::make_unique<returning_typed_statement>(ar::attribute{ "a-key" }));

	typed_unmapped_key row;
	row.name = "Ann";
	EXPECT_TRUE(row.save());
	EXPECT_EQ("a-key", row.get("id").as_string());
}

TEST_F(TypedModelTest, ReturnedKeyThatTheMemberCannotHoldThrowsBeforeTheHooks) {
	const auto connection{ std::make_shared<returning_typed_connection>() };
	config::instance().set_connections({ { "default", connection } }, "default");

	typed_hooked good;
	good.name = "Ann";
	connection->queue(std::make_unique<returning_typed_statement>(ar::attribute{ 5 }));
	EXPECT_TRUE(good.save());
	EXPECT_EQ(5, good.id);
	EXPECT_EQ(2, good.success_hooks);

	typed_hooked text_key;
	text_key.name = "Bob";
	connection->queue(std::make_unique<returning_typed_statement>(ar::attribute{ "42" }));
	EXPECT_THROW(text_key.save(), ex::activerecord);
	EXPECT_EQ(0, text_key.success_hooks);
	EXPECT_FALSE(text_key.is_new_record());
	EXPECT_THROW(text_key.save(), ex::readonly);

	// The plain test statement does not forward returned_key()
	typed_hooked no_key;
	no_key.id = 42;
	no_key.name = "Cy";
	EXPECT_THROW(no_key.save(), ex::activerecord);
	EXPECT_EQ(0, no_key.success_hooks);
	EXPECT_THROW(no_key.save(), ex::readonly);
}

TEST_F(TypedModelTest, InsertIdThatCannotBeReadThrowsBeforeTheHooks) {
	class throwing_connection : public typed_test_connection {
	  public:
		explicit throwing_connection(bool standard) : standard_(standard) {}

		std::size_t insert_id() const override {
			if (standard_) {
				throw ex::activerecord("no id");
			}
			throw 1; // a custom adapter may throw anything
		}

	  private:
		bool standard_{ true };
	};
	for (const bool standard : { true, false }) {
		config::instance().set_connections({ { "default", std::make_shared<throwing_connection>(standard) } },
										   "default");
		typed_hooked row;
		row.name = "Ann";
		EXPECT_THROW(row.save(), ex::activerecord);
		EXPECT_EQ(0, row.success_hooks);
		EXPECT_FALSE(row.is_new_record());
		EXPECT_THROW(row.save(), ex::readonly);
	}
}
