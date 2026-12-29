// ============================================================================
// postgres_adapter.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// A PostgreSQL adapter class using libpq
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/connection.h>

// Forward declarations for PostgreSQL types (actual header included in .cpp)
struct pg_conn;
struct pg_result;
using PGconn = struct pg_conn;
using PGresult = struct pg_result;

namespace ar {

/**
 * PostgreSQL statement class
 */
class postgres_statement : public statement {
  public:
	explicit postgres_statement(PGconn* db, std::shared_ptr<detail::transaction_status> status = nullptr);
	~postgres_statement() override;
	postgres_statement(const postgres_statement&) = delete;
	postgres_statement& operator=(const postgres_statement&) = delete;

	void execute(const std::string& command, const attribute_vector& values) override;
	bool fetch() override;
	void get_attributes(attribute_map& attributes) override;
	std::size_t affected_rows() const noexcept override { return affected_rows_; }

	/** An integer, or the server's exact text. Throws for key types that may not round-trip; see docs/adapters.md. */
	attribute returned_key() override;

  private:
	void reset() noexcept; // Frees the previous result, so that execute() can run again
	static attribute field_as_attribute(PGresult* result, int row, int column);

	PGconn* db_{ nullptr }; // Non-owning pointer to database connection
	std::shared_ptr<detail::transaction_status> status_{};
	PGresult* result_{ nullptr };	 // Owned result set (cleared in destructor)
	int current_row_{ -1 };			 // Current row index
	int num_rows_{ 0 };				 // Total number of rows
	int num_fields_{ 0 };			 // Number of columns
	std::size_t affected_rows_{ 0 }; // Rows affected by last execute
	bool iso_dates_{ false };		 // Whether the session's DateStyle was ISO when the result arrived
};

/**
 * Adapter for PostgreSQL database
 */
class postgres_adapter : public connection {
  public:
	postgres_adapter(const std::string& host, const std::string& user, const std::string& password,
					 const std::string& database, unsigned int port = 5432);
	~postgres_adapter() override;
	postgres_adapter(const postgres_adapter&) = delete;
	postgres_adapter& operator=(const postgres_adapter&) = delete;

	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) override;
	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override;
	std::string insert_returning_sql(std::string_view primary_key) const override;

	/**
	 * The last value this session took from any sequence (LASTVAL()), which need not be the last row's key.
	 * If the session has used no sequence, returns 0 and aborts an open transaction. Models do not use it;
	 * in raw SQL, prefer INSERT ... RETURNING.
	 */
	std::size_t insert_id() const override;
	void begin_transaction() override;
	void commit() override;
	void rollback() override;
	std::string escape(std::string_view str) const override;

	std::string column_type_sql(const column_schema& column) const override;
	std::string primary_key_sql() const override;
	std::string literal_sql(const column_schema& column) const override;
	bool table_exists(std::string_view name) override;

  protected:
	void check_table(const table_schema& schema) const override;

  private:
	PGconn* db_{ nullptr }; // Owned database connection (closed in destructor)
	std::shared_ptr<detail::transaction_status> status_{ std::make_shared<detail::transaction_status>() };
};

} // namespace ar
