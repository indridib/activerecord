// ============================================================================
// sqlite_adapter.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// A SQLite adapter class using sqlite3.h directly
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/connection.h>

// Forward declarations for SQLite types (actual header included in .cpp)
struct sqlite3;
struct sqlite3_stmt;

namespace ar {

/**
 * SQLite statement class
 */
class sqlite_statement : public statement {
  public:
	explicit sqlite_statement(sqlite3* db, std::shared_ptr<detail::transaction_status> status = nullptr);
	~sqlite_statement() override;
	sqlite_statement(const sqlite_statement&) = delete;
	sqlite_statement& operator=(const sqlite_statement&) = delete;

	void execute(const std::string& command, const attribute_vector& values) override;
	bool fetch() override;
	void get_attributes(attribute_map& attributes) override;
	std::size_t affected_rows() const noexcept override { return affected_rows_; }

  private:
	void step(std::string_view context);
	static attribute field_as_attribute(sqlite3_stmt* stmt, int column_index);

	sqlite3* db_{ nullptr };		// Non-owning pointer to database connection
	sqlite3_stmt* stmt_{ nullptr }; // Owned prepared statement (finalized in destructor)
	std::shared_ptr<detail::transaction_status> status_{};
	int step_result_{ 0 };			  // Result of the last sqlite3_step() call (0 == SQLITE_OK)
	bool used_first_result_{ false }; // Whether the row read by execute() has been consumed by fetch()
	std::string error_{};			  // Message of a failed step; every later fetch() throws it again
	std::size_t affected_rows_{ 0 };
};

/**
 * Adapter for SQLite database
 */
class sqlite_adapter : public connection {
  public:
	sqlite_adapter(const std::string& db_path, const std::string& user = {}, const std::string& password = {});
	~sqlite_adapter() override;
	sqlite_adapter(const sqlite_adapter&) = delete;
	sqlite_adapter& operator=(const sqlite_adapter&) = delete;

	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) override;
	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override;
	std::size_t insert_id() const override;

	void begin_transaction() override;
	void commit() override;
	void rollback() override;

	std::string column_type_sql(const column_schema& column) const override;
	std::string primary_key_sql() const override;
	std::string literal_sql(const column_schema& column) const override;
	bool table_exists(std::string_view name) override;
	bool enforces_foreign_keys() override;

	/**
	 * Turns foreign-key enforcement on or off (PRAGMA foreign_keys), then reads it back. Throws ex::config
	 * if the setting did not change, e.g. inside a transaction, where SQLite ignores it.
	 */
	void foreign_keys(bool on);

  private:
	sqlite3* db_{ nullptr }; // Owned database handle (closed in destructor)
	std::shared_ptr<detail::transaction_status> status_{ std::make_shared<detail::transaction_status>() };
};

} // namespace ar
