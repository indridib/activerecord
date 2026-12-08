// ============================================================================
// callbacks_integration_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Lifecycle hooks of typed_model<T> against every enabled adapter
//

#include "test_adapters.h"

#include <activerecord/schema.h>
#include <activerecord/transaction.h>
#include <activerecord/typed_model.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ar;
using namespace ar::test;

namespace {

struct CiItem : typed_model<CiItem> {
	static constexpr auto table_name{ "ci_items" };
	static constexpr auto primary_key{ "id" };
	std::int64_t id{};
	std::string title{};
	std::string slug{};
	static constexpr auto columns() {
		return ar::columns(col<&CiItem::id>("id"), col<&CiItem::title>("title").limit(50),
						   col<&CiItem::slug>("slug").limit(60));
	}

	inline static std::vector<std::string> hooks_run{};
	inline static bool throw_after_create{ false };

	bool before_save() {
		slug = title + "-slug";
		hooks_run.emplace_back("before_save");
		return true;
	}
	void after_save() { hooks_run.emplace_back("after_save"); }
	void before_create() { hooks_run.emplace_back("before_create"); }
	void after_create() {
		hooks_run.emplace_back("after_create");
		if (throw_after_create) {
			throw std::runtime_error("after_create");
		}
	}
	void before_update() { hooks_run.emplace_back("before_update"); }
	void after_update() { hooks_run.emplace_back("after_update"); }
	bool before_destroy() {
		hooks_run.emplace_back("before_destroy");
		return true;
	}
	void after_destroy() { hooks_run.emplace_back("after_destroy"); }
};

using hook_log = std::vector<std::string>;

class CallbacksIntegrationTest : public AdapterTest {
  protected:
	table_list table_definitions(AdapterType /*type*/) const override { return {}; }

	void SetUp() override {
		AdapterTest::SetUp();
		if (HasFatalFailure()) {
			return;
		}
		drop_table("ci_items");
		tables_ = { "ci_items" };
		create_tables<CiItem>();
		CiItem::hooks_run.clear();
		CiItem::throw_after_create = false;
	}

	void TearDown() override {
		CiItem::hooks_run.clear();
		CiItem::throw_after_create = false;
		AdapterTest::TearDown();
	}
};

TEST_P(CallbacksIntegrationTest, CreateUpdateDestroyRunHooks) {
	CiItem item;
	item.title = "first";
	ASSERT_TRUE(item.save());
	EXPECT_EQ(CiItem::hooks_run, (hook_log{ "before_save", "before_create", "after_create", "after_save" }));

	CiItem::hooks_run.clear();
	item.title = "second";
	ASSERT_TRUE(item.save());
	EXPECT_EQ(CiItem::hooks_run, (hook_log{ "before_save", "before_update", "after_update", "after_save" }));
	EXPECT_EQ(query<CiItem>().find(item.id).title, "second");

	CiItem::hooks_run.clear();
	ASSERT_TRUE(item.destroy());
	EXPECT_EQ(CiItem::hooks_run, (hook_log{ "before_destroy", "after_destroy" }));
	EXPECT_EQ(query<CiItem>().count(), 0);
}

TEST_P(CallbacksIntegrationTest, BeforeSaveChangeIsPersisted) {
	CiItem item;
	item.title = "hello";
	ASSERT_TRUE(item.save());
	EXPECT_EQ(query<CiItem>().find(item.id).slug, "hello-slug");

	item.title = "again";
	ASSERT_TRUE(item.save());
	EXPECT_EQ(query<CiItem>().find(item.id).slug, "again-slug");
}

TEST_P(CallbacksIntegrationTest, AfterCreateExceptionRollsBackInTransaction) {
	CiItem::throw_after_create = true;
	CiItem item;
	item.title = "undone";
	{
		transaction tx;
		EXPECT_THROW(item.save(), std::runtime_error);
	}
	EXPECT_EQ(query<CiItem>().count(), 0);
	EXPECT_FALSE(item.is_new_record());
}

INSTANTIATE_TEST_SUITE_P(AllAdapters, CallbacksIntegrationTest, ::testing::ValuesIn(enabled_adapters()),
						 adapter_param_name);

} // namespace
