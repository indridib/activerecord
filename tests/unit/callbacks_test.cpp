// ============================================================================
// callbacks_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Unit tests for the lifecycle hooks of typed_model<T> (SQLite in memory)
//

#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/config.h>
#include <activerecord/datetime.h>
#include <activerecord/hooks.h>
#include <activerecord/schema.h>
#include <activerecord/transaction.h>
#include <activerecord/typed_model.h>
#include <activerecord/validations.h>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace ar;

namespace {

// ==============================================================================
// Detection: every row of the RFC table, for a before and an after hook
// ==============================================================================

struct Plain {
	void before_save() {}
};
struct ConstBool {
	bool before_save() const { return true; }
};
struct Noexcept {
	void before_save() noexcept {}
};
struct Base {
	void before_save() {}
};
struct Derived : Base {};
struct GoodOverload {
	void before_save() {}
	void before_save(int) {}
};
struct BadOverload {
	void before_save(int) {}
	void before_save(double) {}
};
struct Args {
	void before_save(int) {}
};
struct DefaultArg {
	void before_save(int = 0) {}
};
struct WrongReturn {
	int before_save() { return 0; }
};
struct Static {
	static void before_save() {}
};
struct Data {
	int before_save{ 0 };
};
struct Callable {
	struct F {
		void operator()() const {}
	};
	F before_save{};
};
class Private {
	void before_save() {}
};
struct None {};
struct RefQualified {
	void before_save() & {}
};
struct AfterBool {
	bool after_save() { return true; }
};
struct AfterVoid {
	void after_save() const {}
};
class FriendTag {
	friend struct ar::hook::before_save;
	void before_save() {}
};
class FriendTagAfter {
	friend struct ar::hook::after_save;
	void after_save() {}
};
class FriendStatus {
	template <class, class> friend consteval ar::detail::hook_result ar::detail::hook_status();
	void before_save() {}
};

using ar::detail::hook_result;
template <class T> constexpr hook_result before_save_status{ ar::detail::hook_status<T, hook::before_save>() };
template <class T> constexpr hook_result after_save_status{ ar::detail::hook_status<T, hook::after_save>() };

static_assert(before_save_status<Plain> == hook_result::called);
static_assert(before_save_status<ConstBool> == hook_result::called);
static_assert(before_save_status<Noexcept> == hook_result::called);
static_assert(before_save_status<Derived> == hook_result::called);
static_assert(before_save_status<GoodOverload> == hook_result::called);
static_assert(before_save_status<BadOverload> == hook_result::absent);
static_assert(before_save_status<Args> == hook_result::wrong_arguments);
static_assert(before_save_status<DefaultArg> == hook_result::wrong_arguments);
static_assert(before_save_status<RefQualified> == hook_result::wrong_arguments);
static_assert(before_save_status<WrongReturn> == hook_result::wrong_return);
static_assert(before_save_status<Static> == hook_result::static_member);
static_assert(before_save_status<Data> == hook_result::not_a_function);
static_assert(before_save_status<Callable> == hook_result::not_a_function);
static_assert(before_save_status<Private> == hook_result::absent);
static_assert(before_save_status<FriendTag> == hook_result::absent);
static_assert(before_save_status<FriendStatus> == hook_result::absent);
static_assert(before_save_status<None> == hook_result::absent);
static_assert(before_save_status<AfterVoid> == hook_result::absent);

static_assert(after_save_status<AfterVoid> == hook_result::called);
static_assert(after_save_status<AfterBool> == hook_result::wrong_return);
static_assert(after_save_status<FriendTagAfter> == hook_result::absent);
static_assert(after_save_status<Plain> == hook_result::absent);

// ==============================================================================
// Models
// ==============================================================================

// Logs every hook; the static settings make one named hook cancel, throw, add an error or change the title
struct CbPost : typed_model<CbPost> {
	static constexpr auto table_name{ "cb_posts" };
	static constexpr auto primary_key{ "id" };
	std::int64_t id{};
	std::string title{};
	std::string slug{};
	datetime updated_at{};
	std::int64_t version{};
	static constexpr auto columns() {
		return ar::columns(col<&CbPost::id>("id"), col<&CbPost::title>("title"), col<&CbPost::slug>("slug"),
						   col<&CbPost::updated_at>("updated_at"), col<&CbPost::version>("version"));
	}
	static auto validations() { return ar::validate(ar::presence("title")); }

	inline static std::vector<std::string> hooks_run{};
	inline static std::string cancel_at{};
	inline static std::string throw_at{};
	inline static std::string error_at{};
	inline static std::string retitle_at{};
	inline static std::int64_t id_seen{ 0 };

	static void reset() {
		hooks_run.clear();
		cancel_at.clear();
		throw_at.clear();
		error_at.clear();
		retitle_at.clear();
		id_seen = 0;
	}

	bool before_validation() { return step("before_validation"); }
	void after_validation() { step("after_validation"); }
	bool before_save() {
		slug = title + "-slug";
		return step("before_save");
	}
	void after_save() { step("after_save"); }
	bool before_create() { return step("before_create"); }
	void after_create() {
		id_seen = id;
		step("after_create");
	}
	bool before_update() { return step("before_update"); }
	void after_update() { step("after_update"); }
	bool before_destroy() { return step("before_destroy"); }
	void after_destroy() { step("after_destroy"); }

  private:
	bool step(const std::string& name) {
		hooks_run.push_back(name);
		if (throw_at == name) {
			throw std::runtime_error(name);
		}
		if (error_at == name) {
			mutable_errors().add("title", "added by " + name);
		}
		if (retitle_at == name) {
			title = "retitled";
		}
		return cancel_at != name;
	}
};

// No hooks
struct CbPlain : typed_model<CbPlain> {
	static constexpr auto table_name{ "cb_plain" };
	static constexpr auto primary_key{ "id" };
	std::int64_t id{};
	std::string title{};
	static constexpr auto columns() { return ar::columns(col<&CbPlain::id>("id"), col<&CbPlain::title>("title")); }
};

// The same members as CbPlain, with all ten hooks
struct CbHooked : typed_model<CbHooked> {
	static constexpr auto table_name{ "cb_plain" };
	static constexpr auto primary_key{ "id" };
	std::int64_t id{};
	std::string title{};
	static constexpr auto columns() { return ar::columns(col<&CbHooked::id>("id"), col<&CbHooked::title>("title")); }
	void before_validation() {}
	void after_validation() {}
	void before_save() {}
	void after_save() {}
	void before_create() {}
	void after_create() {}
	void before_update() {}
	void after_update() {}
	void before_destroy() {}
	void after_destroy() {}
};

// A primary key name that is empty
struct CbNoKey : typed_model<CbNoKey> {
	static constexpr auto table_name{ "cb_nokey" };
	static constexpr auto primary_key{ "" };
	std::int64_t id{};
	std::string name{};
	static constexpr auto columns() { return ar::columns(col<&CbNoKey::id>("id"), col<&CbNoKey::name>("name")); }
	bool before_destroy() {
		CbPost::hooks_run.emplace_back("CbNoKey::before_destroy");
		return true;
	}
};

static_assert(sizeof(CbPlain) == sizeof(CbHooked));

static_assert(has_hook<CbPost, hook::before_validation> && has_hook<CbPost, hook::after_validation>);
static_assert(has_hook<CbPost, hook::before_save> && has_hook<CbPost, hook::after_save>);
static_assert(has_hook<CbPost, hook::before_create> && has_hook<CbPost, hook::after_create>);
static_assert(has_hook<CbPost, hook::before_update> && has_hook<CbPost, hook::after_update>);
static_assert(has_hook<CbPost, hook::before_destroy> && has_hook<CbPost, hook::after_destroy>);
static_assert(!has_hook<CbPlain, hook::before_save> && !has_hook<CbPlain, hook::after_destroy>);

using hook_log = std::vector<std::string>;

// Records every query
class recording_sqlite : public sqlite_adapter {
  public:
	recording_sqlite() : sqlite_adapter(":memory:") {}
	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) override {
		sql_run.push_back(sql);
		return sqlite_adapter::query(sql, values);
	}
	std::vector<std::string> sql_run{};
};

class CallbacksTest : public ::testing::Test {
  protected:
	void SetUp() override {
		conn_ = std::make_shared<recording_sqlite>();
		config::instance().set_connections({ { "default", conn_ } }, "default");
		create_tables<CbPost, CbPlain>();
		conn_->query("CREATE TABLE cb_nokey (id INTEGER, name TEXT)");
		CbPost::reset();
	}

	void TearDown() override {
		CbPost::reset();
		config::instance().set_connections({}, "");
	}

	// A persisted post; the hook log and SQL count start empty
	CbPost saved_post(const std::string& title = "first") {
		CbPost post;
		post.title = title;
		EXPECT_TRUE(post.save());
		CbPost::hooks_run.clear();
		mark();
		return post;
	}

	void mark() { mark_ = conn_->sql_run.size(); }
	std::size_t sql_since_mark() const { return conn_->sql_run.size() - mark_; }
	std::string last_sql() const { return conn_->sql_run.empty() ? std::string{} : conn_->sql_run.back(); }

	// The statements sent to insert, update, validate and destroy one record
	template <class M> std::vector<std::string> create_update_destroy() {
		const auto from{ static_cast<std::ptrdiff_t>(conn_->sql_run.size()) };
		M record;
		record.title = "a";
		EXPECT_TRUE(record.save());
		record.title = "b";
		EXPECT_TRUE(record.save());
		EXPECT_TRUE(record.is_valid());
		EXPECT_TRUE(record.destroy());
		return { conn_->sql_run.begin() + from, conn_->sql_run.end() };
	}

	static std::int64_t rows() { return query<CbPost>().count(); }
	static std::string stored_title(std::int64_t id) { return query<CbPost>().find(id).title; }

	std::shared_ptr<recording_sqlite> conn_{};
	std::size_t mark_{ 0 };
};

// ==============================================================================
// Order
// ==============================================================================

TEST_F(CallbacksTest, CreateRunsHooksInRailsOrder) {
	CbPost post;
	post.title = "hello";
	mark();
	ASSERT_TRUE(post.save());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_validation", "after_validation", "before_save", "before_create",
											"after_create", "after_save" }));
	EXPECT_EQ(sql_since_mark(), 1U);
}

TEST_F(CallbacksTest, UpdateRunsHooksInRailsOrder) {
	CbPost post{ saved_post() };
	post.title = "changed";
	ASSERT_TRUE(post.save());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_validation", "after_validation", "before_save", "before_update",
											"after_update", "after_save" }));
	EXPECT_EQ(sql_since_mark(), 1U);
	EXPECT_EQ(stored_title(post.id), "changed");
}

TEST_F(CallbacksTest, CleanUpdateRunsHooksWithoutSql) {
	CbPost post{ saved_post() };
	ASSERT_TRUE(post.save());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_validation", "after_validation", "before_save", "before_update",
											"after_update", "after_save" }));
	EXPECT_EQ(sql_since_mark(), 0U);
}

TEST_F(CallbacksTest, BeforeSaveChangeMakesCleanUpdateWrite) {
	CbPost post{ saved_post() };
	CbPost::retitle_at = "before_save";
	ASSERT_TRUE(post.save());
	EXPECT_EQ(sql_since_mark(), 1U);
	EXPECT_EQ(stored_title(post.id), "retitled");
}

TEST_F(CallbacksTest, DestroyRunsItsHooks) {
	CbPost post{ saved_post() };
	ASSERT_TRUE(post.destroy());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_destroy", "after_destroy" }));
	EXPECT_EQ(rows(), 0);
}

TEST_F(CallbacksTest, SaveWithoutValidationSkipsValidationHooks) {
	CbPost post;
	ASSERT_TRUE(post.save(false));
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_save", "before_create", "after_create", "after_save" }));
}

TEST_F(CallbacksTest, InvalidRecordRunsOnlyValidationHooks) {
	CbPost post;
	mark();
	EXPECT_FALSE(post.save());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_validation", "after_validation" }));
	EXPECT_EQ(sql_since_mark(), 0U);
}

// ==============================================================================
// Cancels and errors
// ==============================================================================

TEST_F(CallbacksTest, EachBeforeHookCancelsWithoutSql) {
	const std::vector<std::pair<std::string, bool>> cases{ { "before_validation", true },
														   { "before_save", true },
														   { "before_create", true },
														   { "before_update", false },
														   { "before_destroy", false } };
	for (const auto& [name, creating] : cases) {
		SCOPED_TRACE(name);
		CbPost post{ creating ? CbPost{} : saved_post() };
		post.title = "edited";
		CbPost::hooks_run.clear();
		CbPost::cancel_at = name;
		mark();
		const bool done{ name == "before_destroy" ? post.destroy() : post.save() };
		EXPECT_FALSE(done);
		ASSERT_FALSE(CbPost::hooks_run.empty());
		EXPECT_EQ(CbPost::hooks_run.back(), name);
		EXPECT_EQ(sql_since_mark(), 0U);
		EXPECT_FALSE(post.has_errors());
		CbPost::cancel_at.clear();
	}
}

TEST_F(CallbacksTest, BeforeValidationCancelLeavesNoStaleErrors) {
	const std::vector<std::string> hook_error{ "added by before_validation" };
	for (const bool hook_adds_error : { false, true }) {
		SCOPED_TRACE(hook_adds_error ? "hook adds an error" : "hook adds no error");
		CbPost::reset();
		CbPost post;
		ASSERT_FALSE(post.save());
		ASSERT_EQ(post.errors().on("title").size(), 1U);
		ASSERT_NE(post.errors().on("title"), hook_error);
		CbPost::cancel_at = "before_validation";
		CbPost::error_at = hook_adds_error ? "before_validation" : "";
		EXPECT_FALSE(post.save());
		if (hook_adds_error) {
			EXPECT_EQ(post.errors().on("title"), hook_error);
		} else {
			EXPECT_FALSE(post.has_errors());
		}
	}
}

TEST_F(CallbacksTest, ValidationHookErrorsMakeRecordInvalid) {
	const std::vector<std::pair<std::string, bool>> cases{ { "before_validation", false },
														   { "before_validation", true },
														   { "after_validation", false } };
	for (const auto& [name, cancel] : cases) {
		SCOPED_TRACE(name + (cancel ? " cancelling" : ""));
		CbPost::error_at = name;
		CbPost::cancel_at = cancel ? name : std::string{};
		CbPost post;
		post.title = "valid";
		mark();
		EXPECT_FALSE(post.save());
		EXPECT_EQ(post.errors().on("title"), (std::vector<std::string>{ "added by " + name }));
		EXPECT_FALSE(post.is_valid());
		EXPECT_EQ(post.errors().on("title"), (std::vector<std::string>{ "added by " + name }));
		EXPECT_EQ(sql_since_mark(), 0U);
	}
}

// ==============================================================================
// Read-only records and destroy preconditions
// ==============================================================================

TEST_F(CallbacksTest, ReadOnlySaveThrowsBeforeAnyHook) {
	for (const bool persisted : { false, true }) {
		for (const bool valid : { false, true }) {
			SCOPED_TRACE(std::string{ persisted ? "persisted" : "new" } + (valid ? " valid" : " invalid"));
			CbPost post{ persisted ? saved_post() : CbPost{} };
			post.title = valid ? "valid" : "";
			post.readonly(true);
			CbPost::hooks_run.clear();
			mark();
			EXPECT_THROW(post.save(), ex::readonly);
			EXPECT_TRUE(CbPost::hooks_run.empty());
			EXPECT_EQ(sql_since_mark(), 0U);
		}
	}
}

TEST_F(CallbacksTest, ReadOnlyIsValidRunsValidationHooks) {
	CbPost post;
	post.title = "valid";
	post.readonly(true);
	EXPECT_TRUE(post.is_valid());
	EXPECT_EQ(CbPost::hooks_run, (hook_log{ "before_validation", "after_validation" }));
}

TEST_F(CallbacksTest, DestroyPreconditionsRunBeforeAnyHook) {
	CbPost fresh;
	EXPECT_FALSE(fresh.destroy());

	CbPost readonly_new;
	readonly_new.readonly(true);
	EXPECT_THROW(readonly_new.destroy(), ex::readonly);

	CbPost readonly_saved{ saved_post() };
	readonly_saved.readonly(true);
	EXPECT_THROW(readonly_saved.destroy(), ex::readonly);

	conn_->query("INSERT INTO cb_nokey (id, name) VALUES (1, 'a')");
	auto no_key{ query<CbNoKey>().all() };
	ASSERT_EQ(no_key.size(), 1U);
	ASSERT_FALSE(no_key.front().is_new_record());
	EXPECT_THROW(no_key.front().destroy(), ex::activerecord);

	auto without_pk{ query<CbPost>().select("title").all() };
	ASSERT_EQ(without_pk.size(), 1U);
	ASSERT_FALSE(without_pk.front().is_new_record());
	EXPECT_THROW(without_pk.front().destroy(), ex::attribute_not_found);

	EXPECT_TRUE(CbPost::hooks_run.empty());
	EXPECT_EQ(rows(), 1);
}

// ==============================================================================
// Data seen and saved by hooks
// ==============================================================================

TEST_F(CallbacksTest, BeforeSaveChangeIsSavedAndAfterCreateSeesId) {
	CbPost post;
	post.title = "hello";
	ASSERT_TRUE(post.save());
	EXPECT_GT(post.id, 0);
	EXPECT_EQ(CbPost::id_seen, post.id);
	EXPECT_EQ(query<CbPost>().find(post.id).slug, "hello-slug");
}

// ==============================================================================
// Exceptions
// ==============================================================================

TEST_F(CallbacksTest, ExceptionBeforeSqlRunsNoSql) {
	const std::vector<std::pair<std::string, bool>> cases{ { "before_validation", true }, { "after_validation", true },
														   { "before_save", true },		  { "before_create", true },
														   { "before_update", false },	  { "before_destroy", false } };
	for (const auto& [name, creating] : cases) {
		SCOPED_TRACE(name);
		CbPost post{ creating ? CbPost{} : saved_post() };
		post.title = "edited";
		CbPost::throw_at = name;
		mark();
		EXPECT_THROW(name == "before_destroy" ? post.destroy() : post.save(), std::runtime_error);
		EXPECT_EQ(sql_since_mark(), 0U);
		CbPost::throw_at.clear();
	}
}

TEST_F(CallbacksTest, AfterSaveExceptionOnCleanUpdateRunsNoSql) {
	CbPost post{ saved_post() };
	CbPost::throw_at = "after_save";
	EXPECT_THROW(post.save(), std::runtime_error);
	EXPECT_EQ(sql_since_mark(), 0U);
}

TEST_F(CallbacksTest, AfterCreateExceptionKeepsRowWithoutTransaction) {
	CbPost::throw_at = "after_create";
	CbPost post;
	post.title = "hello";
	EXPECT_THROW(post.save(), std::runtime_error);
	EXPECT_EQ(rows(), 1);
	EXPECT_FALSE(post.is_new_record());
}

TEST_F(CallbacksTest, AfterCreateExceptionRollsBackInTransaction) {
	CbPost::throw_at = "after_create";
	CbPost post;
	post.title = "hello";
	{
		transaction tx;
		EXPECT_THROW(post.save(), std::runtime_error);
	}
	EXPECT_EQ(rows(), 0);
	EXPECT_GT(post.id, 0);
	EXPECT_FALSE(post.is_new_record());
}

TEST_F(CallbacksTest, AfterUpdateExceptionWithAndWithoutTransaction) {
	CbPost kept{ saved_post("first") };
	CbPost::throw_at = "after_update";
	kept.title = "kept";
	EXPECT_THROW(kept.save(), std::runtime_error);
	EXPECT_EQ(stored_title(kept.id), "kept");
	EXPECT_EQ(query<CbPost>().find(kept.id).version, 2);

	const datetime old_stamp{ 2001, 1, 1, 0, 0, 0 };
	const std::int64_t second_id{ saved_post("second").id };
	conn_->query("UPDATE cb_posts SET updated_at = ? WHERE id = ?",
				 attribute_vector{ attribute{ old_stamp }, attribute{ second_id } });
	CbPost undone{ query<CbPost>().find(second_id) };
	ASSERT_EQ(undone.updated_at.timestamp(), old_stamp.timestamp());
	ASSERT_EQ(undone.version, 1);
	undone.title = "undone";
	{
		transaction tx;
		EXPECT_THROW(undone.save(), std::runtime_error);
	}
	const CbPost stored{ query<CbPost>().find(second_id) };
	EXPECT_EQ(stored.title, "second");
	EXPECT_EQ(stored.updated_at.timestamp(), old_stamp.timestamp());
	EXPECT_EQ(stored.version, 1);
	EXPECT_EQ(undone.title, "undone");
	EXPECT_GT(undone.updated_at.timestamp(), old_stamp.timestamp());
	EXPECT_EQ(undone.version, 2);
	EXPECT_FALSE(undone.is_dirty());
}

TEST_F(CallbacksTest, AfterDestroyExceptionWithAndWithoutTransaction) {
	CbPost gone{ saved_post("gone") };
	CbPost back{ saved_post("back") };
	CbPost::throw_at = "after_destroy";
	EXPECT_THROW(gone.destroy(), std::runtime_error);
	EXPECT_EQ(rows(), 1);
	EXPECT_TRUE(gone.is_new_record());
	{
		transaction tx;
		EXPECT_THROW(back.destroy(), std::runtime_error);
	}
	EXPECT_EQ(rows(), 1);
	EXPECT_EQ(stored_title(back.id), "back");
	EXPECT_TRUE(back.is_new_record());
}

// ==============================================================================
// A model without hooks
// ==============================================================================

TEST_F(CallbacksTest, ModelWithoutHooksSendsOneStatementPerOperation) {
	CbPlain plain;
	plain.title = "a";
	mark();
	ASSERT_TRUE(plain.save());
	EXPECT_EQ(sql_since_mark(), 1U);
	EXPECT_TRUE(last_sql().starts_with("INSERT INTO `cb_plain`"));

	plain.title = "b";
	mark();
	ASSERT_TRUE(plain.save());
	EXPECT_EQ(sql_since_mark(), 1U);
	EXPECT_TRUE(last_sql().starts_with("UPDATE `cb_plain`"));

	mark();
	ASSERT_TRUE(plain.destroy());
	EXPECT_EQ(sql_since_mark(), 1U);
	EXPECT_TRUE(last_sql().starts_with("DELETE FROM `cb_plain`"));
}

TEST_F(CallbacksTest, EmptyHooksSendTheSameStatements) {
	const std::vector<std::string> plain{ create_update_destroy<CbPlain>() };
	const std::vector<std::string> hooked{ create_update_destroy<CbHooked>() };
	ASSERT_EQ(plain.size(), 3U);
	EXPECT_EQ(hooked, plain);
}

} // namespace

// A model whose key member is narrower than the generated id
struct CbNarrow : typed_model<CbNarrow> {
	static constexpr auto table_name{ "cb_narrow" };
	static constexpr auto primary_key{ "id" };
	std::int32_t id{};
	std::string name{};
	static constexpr auto columns() { return ar::columns(col<&CbNarrow::id>("id"), col<&CbNarrow::name>("name")); }

	inline static int after_hooks_run{ 0 };
	void after_create() { ++after_hooks_run; }
	void after_save() { ++after_hooks_run; }
};

TEST_F(CallbacksTest, GeneratedIdThatDoesNotFitTheMemberKeepsTheRow) {
	constexpr std::int64_t int32_max{ std::numeric_limits<std::int32_t>::max() };
	conn_->query("CREATE TABLE cb_narrow (id INTEGER PRIMARY KEY, name TEXT)");
	conn_->query("INSERT INTO cb_narrow (id, name) VALUES (?, ?)",
				 { attribute{ int32_max }, attribute{ std::string{ "seed" } } });
	CbNarrow::after_hooks_run = 0;

	CbNarrow record;
	record.name = "next";
	EXPECT_THROW(record.save(), ex::activerecord);
	EXPECT_FALSE(record.is_new_record());
	EXPECT_EQ(0, CbNarrow::after_hooks_run);

	const auto stmt{ conn_->query("SELECT name FROM cb_narrow WHERE id = ?", { attribute{ int32_max + 1 } }) };
	ASSERT_TRUE(stmt->fetch());
	attribute_map row;
	stmt->get_attributes(row);
	EXPECT_EQ("next", row["name"].as_string());
}
