// ============================================================================
// transaction_integration_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Transactions on every enabled adapter: nested begins, failed statements, transactions the
// server ends by itself, and connections destroyed with an open transaction. Stored rows are
// always counted by a second connection.
//

#include "test_adapters.h"

#include <activerecord/transaction.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

using namespace ar;
using namespace ar::test;

namespace {

class TransactionAdapterTest : public AdapterTest {
  protected:
	table_list table_definitions(AdapterType /*type*/) const override { return {}; }

	void SetUp() override {
		AdapterTest::SetUp();
		if (HasFatalFailure()) {
			return;
		}
		file_ = std::filesystem::temp_directory_path() / "ar_transaction_test.sqlite";
		remove_file();
		adapter_ = open();
		config::instance().set_connections({ { "default", adapter_ } }, "default");
		run(*adapter_, "DROP TABLE IF EXISTS tx_rows");
		run(*adapter_, std::string{ "CREATE TABLE tx_rows (id INTEGER NOT NULL PRIMARY KEY, n INTEGER)" } +
						   (adapter_type() == AdapterType::MySQL ? " ENGINE=InnoDB" : ""));
	}

	void TearDown() override {
		config::instance().set_connections({});
		adapter_.reset(); // ends a transaction that a failed test left open
		if (!HasFatalFailure()) {
			EXPECT_NO_THROW(run(*open(), "DROP TABLE IF EXISTS tx_rows"));
		}
		remove_file();
	}

	// Another connection to the same database, on which no lock wait lasts longer than 10 seconds
	std::shared_ptr<connection> open() const {
#ifdef AR_SQLITE
		if (adapter_type() == AdapterType::SQLite) {
			return std::make_shared<sqlite_adapter>(file_.string());
		}
#endif
		auto conn{ create_connection(adapter_type()) };
		if (adapter_type() == AdapterType::MySQL) {
			conn->query("SET innodb_lock_wait_timeout = 10, lock_wait_timeout = 10");
		} else if (adapter_type() == AdapterType::PostgreSQL) {
			conn->query("SET lock_timeout = '10s'");
		}
		return conn;
	}

	// On SQL Server the timeout goes in the same batch, since a prepared SET does not outlive its statement
	std::unique_ptr<statement> run(connection& conn, const std::string& sql) const {
		return conn.query(adapter_type() == AdapterType::MSSQL ? "SET LOCK_TIMEOUT 10000; " + sql : sql);
	}

	void insert(connection& conn, int id) const {
		run(conn, std::format("INSERT INTO tx_rows (id, n) VALUES ({}, 0)", id));
	}

	std::vector<std::int64_t> stored_ids(std::string_view condition = "1 = 1") const {
		const auto observer{ open() };
		const auto stmt{ run(*observer, std::format("SELECT id FROM tx_rows WHERE {} ORDER BY id", condition)) };
		std::vector<std::int64_t> ids;
		while (stmt->fetch()) {
			attribute_map row;
			stmt->get_attributes(row);
			ids.push_back(row.at("id").as_integer());
		}
		return ids;
	}

	using ids = std::vector<std::int64_t>;

  private:
	void remove_file() const {
		std::error_code ignored;
		std::filesystem::remove(file_, ignored);
	}

	std::filesystem::path file_{};
};

class MySqlTransactionTest : public TransactionAdapterTest {};
class PostgresTransactionTest : public TransactionAdapterTest {};
class DeadlockTest : public TransactionAdapterTest {};

} // namespace

// ==============================================================================
// Nested begin
// ==============================================================================

TEST_P(TransactionAdapterTest, SecondBeginThrowsAndOuterCommits) {
	adapter_->begin_transaction();
	EXPECT_THROW(adapter_->begin_transaction(), ex::activerecord);
	insert(*adapter_, 1);
	EXPECT_THROW(adapter_->begin_transaction(), ex::activerecord);
	insert(*adapter_, 2);
	adapter_->commit();
	EXPECT_EQ((ids{ 1, 2 }), stored_ids());

	adapter_->begin_transaction();
	insert(*adapter_, 3);
	adapter_->rollback();
	EXPECT_EQ((ids{ 1, 2 }), stored_ids());

	adapter_->begin_transaction();
	adapter_->commit();
}

TEST_P(TransactionAdapterTest, SecondBeginThrowsAndOuterRollsBack) {
	adapter_->begin_transaction();
	insert(*adapter_, 1);
	EXPECT_THROW(adapter_->begin_transaction(), ex::activerecord);
	insert(*adapter_, 2);
	adapter_->rollback();
	EXPECT_EQ(ids{}, stored_ids());
}

TEST_P(TransactionAdapterTest, NestedGuardThrowsAndOuterGuardCommits) {
	{
		transaction outer;
		insert(*adapter_, 1);
		EXPECT_THROW(transaction{}, ex::activerecord);
		insert(*adapter_, 2);
		outer.commit();
	}
	EXPECT_EQ((ids{ 1, 2 }), stored_ids());
}

TEST_P(TransactionAdapterTest, NestedGuardThrowsAndOuterGuardRollsBack) {
	{
		const transaction outer;
		insert(*adapter_, 1);
		EXPECT_THROW(transaction{}, ex::activerecord);
	}
	EXPECT_EQ(ids{}, stored_ids());
}

// ==============================================================================
// Failed statements
// ==============================================================================

TEST_P(TransactionAdapterTest, CommitAfterFailedStatement) {
	adapter_->begin_transaction();
	insert(*adapter_, 1);
	EXPECT_THROW(insert(*adapter_, 1), ex::activerecord);
	if (adapter_type() == AdapterType::PostgreSQL) {
		EXPECT_THROW(adapter_->commit(), ex::activerecord);
		EXPECT_THROW(adapter_->commit(), ex::activerecord);
		EXPECT_EQ(ids{}, stored_ids());
	} else {
		EXPECT_NO_THROW(adapter_->commit());
		EXPECT_EQ(ids{ 1 }, stored_ids());
	}

	adapter_->begin_transaction();
	insert(*adapter_, 2);
	adapter_->commit();
	EXPECT_EQ(ids{ 2 }, stored_ids("id = 2"));
}

TEST_P(TransactionAdapterTest, FailedStatementOutsideTransactionBlocksNothing) {
	insert(*adapter_, 1);
	EXPECT_THROW(insert(*adapter_, 1), ex::activerecord);
	EXPECT_THROW(run(*adapter_, "SELECT missing FROM tx_rows"), ex::activerecord);
	insert(*adapter_, 2);
	adapter_->begin_transaction();
	insert(*adapter_, 3);
	adapter_->commit();
	EXPECT_EQ((ids{ 1, 2, 3 }), stored_ids());
}

// ==============================================================================
// A guard and a newer transaction
// ==============================================================================

TEST_P(TransactionAdapterTest, GuardLeavesNewerTransactionAlone) {
	{
		std::optional<transaction> old{ std::in_place };
		insert(*adapter_, 1);
		adapter_->commit(); // behind the guard's back

		adapter_->begin_transaction();
		insert(*adapter_, 2);
		EXPECT_THROW(old->commit(), ex::activerecord);
		EXPECT_THROW(old->rollback(), ex::activerecord);
		old.reset();
		insert(*adapter_, 3);
		adapter_->commit();
	}
	EXPECT_EQ((ids{ 1, 2, 3 }), stored_ids());
}

TEST_P(MySqlTransactionTest, GuardWhoseTransactionDdlCommitted) {
	{
		std::optional<transaction> old{ std::in_place };
		insert(*adapter_, 1);
		run(*adapter_, "ALTER TABLE tx_rows ADD COLUMN extra INTEGER"); // commits implicitly

		adapter_->begin_transaction();
		insert(*adapter_, 2);
		EXPECT_THROW(old->commit(), ex::activerecord);
		EXPECT_THROW(old->rollback(), ex::activerecord);
		old.reset();
		adapter_->commit();
	}
	EXPECT_EQ((ids{ 1, 2 }), stored_ids());
}

TEST_P(PostgresTransactionTest, GuardAfterFailedDeferredConstraint) {
	run(*adapter_, "CREATE TEMP TABLE tx_deferred (id INTEGER UNIQUE DEFERRABLE INITIALLY DEFERRED)");
	{
		std::optional<transaction> old{ std::in_place };
		run(*adapter_, "INSERT INTO tx_deferred VALUES (1), (1)");
		insert(*adapter_, 1);
		EXPECT_THROW(old->commit(), ex::activerecord);
		EXPECT_THROW(old->commit(), ex::activerecord); // must not look like a success

		adapter_->begin_transaction();
		insert(*adapter_, 2);
		old.reset();
		adapter_->commit();
	}
	EXPECT_EQ(ids{ 2 }, stored_ids());
}

// ==============================================================================
// Connection destroyed with an open transaction
// ==============================================================================

TEST_P(TransactionAdapterTest, DestroyedConnectionReleasesItsLocks) {
	for (const bool explicit_rollback : { true, false }) {
		SCOPED_TRACE(explicit_rollback ? "explicit rollback" : "destroyed only");
		const int id{ explicit_rollback ? 1 : 2 };
		auto writer{ open() };
		writer->begin_transaction();
		insert(*writer, id);
		if (explicit_rollback) {
			writer->rollback();
		}
		writer.reset();

		EXPECT_EQ(ids{}, stored_ids(std::format("id = {}", id)));
		EXPECT_NO_THROW(run(*adapter_, std::format("INSERT INTO tx_rows (id, n) VALUES ({}, 7)", id)));
		EXPECT_EQ(ids{ id }, stored_ids("n = 7 AND id = " + std::to_string(id)));
	}
}

// ==============================================================================
// Deadlock: the server rolls back one of the two transactions
// ==============================================================================

namespace {

// Two threads meet, unless one cancels or 30 seconds pass
class rendezvous {
  public:
	bool arrive() {
		std::unique_lock lock{ mutex_ };
		++arrived_;
		changed_.notify_all();
		return changed_.wait_for(lock, std::chrono::seconds{ 30 }, [this] { return arrived_ == 2 || cancelled_; }) &&
			   !cancelled_;
	}
	void cancel() {
		const std::scoped_lock lock{ mutex_ };
		cancelled_ = true;
		changed_.notify_all();
	}

  private:
	std::mutex mutex_{};
	std::condition_variable changed_{};
	int arrived_{ 0 };
	bool cancelled_{ false };
};

struct worker_result {
	std::string unexpected_error{};
	std::string crossing_error{};
	bool insert_threw{ false };
	bool begin_threw{ false };
	bool commit_threw{ false };
};

template <class F> bool throws(F&& action) {
	try {
		std::forward<F>(action)();
	} catch (const ex::activerecord&) {
		return true;
	}
	return false;
}

bool is_deadlock_error(std::string error) {
	std::ranges::transform(error, error.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return error.contains("deadlock found") || error.contains("deadlock detected") || error.contains("deadlock victim");
}

} // namespace

TEST_P(DeadlockTest, VictimCannotCommitOrWriteUntilRollback) {
	insert(*adapter_, 1);
	insert(*adapter_, 2);

	rendezvous meet;
	std::array<worker_result, 2> results{};
	const auto work{ [&](const std::shared_ptr<connection>& conn, int me, int other, worker_result& result) {
		try {
			conn->begin_transaction();
			insert(*conn, 10 + me);
			run(*conn, std::format("UPDATE tx_rows SET n = 1 WHERE id = {}", me));
			if (!meet.arrive()) {
				result.unexpected_error = "the other worker did not arrive";
				return;
			}
			try {
				run(*conn, std::format("UPDATE tx_rows SET n = 1 WHERE id = {}", other));
			} catch (const ex::activerecord& e) {
				result.crossing_error = e.what();
			}
			if (result.crossing_error.empty()) {
				conn->commit();
				return;
			}
			result.insert_threw = throws([&] { insert(*conn, 20 + me); });
			// PostgreSQL's failed commit ends the transaction, so begin comes first
			result.begin_threw = throws([&] { conn->begin_transaction(); });
			result.commit_threw = throws([&] { conn->commit(); });
			conn->rollback();
			conn->begin_transaction();
			insert(*conn, 30 + me);
			conn->commit();
		} catch (const std::exception& e) {
			result.unexpected_error = e.what();
			meet.cancel();
		}
	} };
	{
		// Opened here because the MySQL client leaks memory for each other thread that opens a connection
		const std::array connections{ open(), open() };
		const std::jthread first{ [&] { work(connections[0], 1, 2, results[0]); } };
		const std::jthread second{ [&] { work(connections[1], 2, 1, results[1]); } };
	}

	EXPECT_EQ("", results[0].unexpected_error);
	EXPECT_EQ("", results[1].unexpected_error);
	ASSERT_NE(results[0].crossing_error.empty(), results[1].crossing_error.empty()) << "exactly one worker must fail";
	const int victim{ results[0].crossing_error.empty() ? 2 : 1 };
	const worker_result& lost{ results[victim == 1 ? 0 : 1] };
	EXPECT_TRUE(is_deadlock_error(lost.crossing_error)) << lost.crossing_error;
	EXPECT_TRUE(lost.insert_threw);
	EXPECT_TRUE(lost.begin_threw);
	EXPECT_TRUE(lost.commit_threw);
	EXPECT_EQ((ids{ 10 + (3 - victim), 30 + victim }), stored_ids("id > 10"));
	EXPECT_EQ((ids{ 1, 2 }), stored_ids("id < 10 AND n = 1"));
}

// ==============================================================================
// Test Instantiation
// ==============================================================================

INSTANTIATE_TEST_SUITE_P(AllAdapters, TransactionAdapterTest, ::testing::ValuesIn(enabled_adapters()),
						 adapter_param_name);
#ifdef AR_MYSQL
INSTANTIATE_TEST_SUITE_P(AllAdapters, MySqlTransactionTest, ::testing::Values(AdapterType::MySQL), adapter_param_name);
#endif
#ifdef AR_POSTGRES
INSTANTIATE_TEST_SUITE_P(AllAdapters, PostgresTransactionTest, ::testing::Values(AdapterType::PostgreSQL),
						 adapter_param_name);
#endif
#if defined(AR_MYSQL) || defined(AR_POSTGRES) || defined(AR_MSSQL)
INSTANTIATE_TEST_SUITE_P(AllAdapters, DeadlockTest, ::testing::ValuesIn([] {
							 auto adapters{ enabled_adapters() };
							 std::erase(adapters, AdapterType::SQLite); // one writer at a time: no deadlocks
							 return adapters;
						 }()),
						 adapter_param_name);
#endif
GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(MySqlTransactionTest);
GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(PostgresTransactionTest);
GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DeadlockTest);
