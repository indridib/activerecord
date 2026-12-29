// ============================================================================
// mysql_adapter.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// A MySQL adapter class using MySQL C API
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/connection.h>

// Forward declarations for MySQL types (actual header included in .cpp)
struct MYSQL;
struct MYSQL_STMT;
struct MYSQL_BIND;
struct MYSQL_RES;

namespace ar {

/**
 * MySQL statement class
 */
class mysql_statement : public statement {
  public:
	explicit mysql_statement(MYSQL* db, std::shared_ptr<detail::transaction_status> status = nullptr);
	~mysql_statement() override;
	mysql_statement(const mysql_statement&) = delete;
	mysql_statement& operator=(const mysql_statement&) = delete;

	void execute(const std::string& command, const attribute_vector& values) override;
	bool fetch() override;
	void get_attributes(attribute_map& attributes) override;
	std::size_t affected_rows() const noexcept override { return affected_rows_; }

  private:
	void reset() noexcept; // Frees the previous result, so that execute() can run again
	void run(const std::string& command, const attribute_vector& values); // execute() on a clean statement
	static attribute field_as_attribute(MYSQL_RES* metadata, MYSQL_BIND* bind, unsigned long* lengths,
										unsigned int column_index);

	// Helper struct for RAII management of MYSQL_BIND resources
	struct bind_buffer {
		std::vector<char> data{};
		using mysql_null_flag = bool; // MYSQL_BIND::is_null is bool* since MySQL 8.0 (was my_bool*)
		std::unique_ptr<mysql_null_flag> is_null{ std::make_unique<mysql_null_flag>(false) };
	};

	MYSQL* db_{ nullptr }; // Non-owning pointer to database connection
	std::shared_ptr<detail::transaction_status> status_{};
	MYSQL_STMT* stmt_{ nullptr };		   // Owned prepared statement (closed in destructor)
	MYSQL_RES* metadata_{ nullptr };	   // Result metadata
	std::vector<MYSQL_BIND> result_binds_; // Result bindings; no {}: MYSQL_BIND is incomplete here
	std::vector<unsigned long> lengths_{}; // Field lengths (RAII)
	std::vector<bind_buffer> buffers_{};   // Buffers for result data (RAII)
	unsigned int num_fields_{ 0 };		   // Number of result fields
	bool has_result_{ false };			   // Whether statement has results
	bool truncated_{ false };			   // A value did not fit its buffer; every later fetch() throws
	std::size_t affected_rows_{ 0 };	   // Rows affected by last execute
};

/**
 * Adapter for MySQL database
 */
class mysql_adapter : public connection {
  public:
	mysql_adapter(const std::string& host, const std::string& user, const std::string& password,
				  const std::string& database, unsigned int port = 3306);
	~mysql_adapter() override;
	mysql_adapter(const mysql_adapter&) = delete;
	mysql_adapter& operator=(const mysql_adapter&) = delete;

	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) override;
	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override;
	std::size_t insert_id() const override;
	void begin_transaction() override;
	void commit() override;
	void rollback() override;
	std::string escape(std::string_view str) const override;
	std::string default_values_insert_clause() const override;

	bool accepts_limit_and_order_for_update_and_delete() const override { return true; }

	std::string column_type_sql(const column_schema& column) const override;
	std::string primary_key_sql() const override;
	std::string literal_sql(const column_schema& column) const override;
	bool table_exists(std::string_view name) override;
	bool enforces_foreign_keys() override;

  protected:
	void check_table(const table_schema& schema) const override;
	std::string table_suffix_sql() const override { return " ENGINE=InnoDB"; }

  private:
	MYSQL* db_{ nullptr }; // Owned database handle (closed in destructor)
	std::shared_ptr<detail::transaction_status> status_{ std::make_shared<detail::transaction_status>() };
};

} // namespace ar
