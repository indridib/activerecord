// ============================================================================
// mssql_adapter.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// A Microsoft SQL Server adapter class using ODBC
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/connection.h>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

// Forward declarations for ODBC types (actual header included in .cpp). Both the Windows SDK and
// unixODBC define these handles as void*, so these redeclarations are identical to theirs.
using SQLHANDLE = void*;
using SQLHENV = void*;
using SQLHDBC = void*;
using SQLHSTMT = void*;

namespace ar {

namespace detail {
/** What an INSERT gave for its identity. Holds no heap memory: once the row is stored, nothing here may fail. */
struct mssql_identity {
	std::size_t id{ 0 }; // 0 if there is none
	bool unreadable{ false };
	std::array<char, 512> error{}; // the driver's message if unreadable

	std::size_t value() const; // Throws if unreadable
};
} // namespace detail

/**
 * MS-SQL statement class using ODBC
 */
class mssql_statement : public statement {
  public:
	explicit mssql_statement(SQLHDBC dbc, std::shared_ptr<detail::transaction_status> status = nullptr);
	~mssql_statement() override;
	mssql_statement(const mssql_statement&) = delete;
	mssql_statement& operator=(const mssql_statement&) = delete;

	void execute(const std::string& command, const attribute_vector& values) override;
	bool fetch() override;
	void get_attributes(attribute_map& attributes) override;
	std::size_t affected_rows() const noexcept override { return affected_rows_; }

	// After executing "INSERT ...; SELECT SCOPE_IDENTITY()": skip the row-count results of the
	// INSERT (and of any triggers) and return the selected identity, or 0 if there is none.
	std::size_t read_insert_id();

  private:
	friend class mssql_adapter;

	detail::mssql_identity read_identity();			 // Throws only if the INSERT itself failed
	void check(short ret, std::string_view context); // SQLRETURN; throws on an error
	static attribute field_as_attribute(SQLHSTMT stmt, unsigned short column_index); // SQLUSMALLINT

	SQLHDBC dbc_{ nullptr }; // Non-owning pointer to database connection
	std::shared_ptr<detail::transaction_status> status_{};
	SQLHSTMT stmt_{ nullptr };		  // Owned statement handle (freed in destructor)
	unsigned short num_columns_{ 0 }; // Number of columns in result
	bool has_data_{ false };		  // Whether we have result data
	std::size_t affected_rows_{ 0 };  // Rows affected by last execute
};

/**
 * Adapter for Microsoft SQL Server database via ODBC
 */
class mssql_adapter : public connection {
  public:
	// Connection via DSN
	mssql_adapter(const std::string& dsn, const std::string& user, const std::string& password);

	// Connection via connection string
	explicit mssql_adapter(const std::string& connection_string);

	// Connection via server, database, user, password
	mssql_adapter(const std::string& server, const std::string& database, const std::string& user,
				  const std::string& password, unsigned int port = 1433);

	~mssql_adapter() override;
	mssql_adapter(const mssql_adapter&) = delete;
	mssql_adapter& operator=(const mssql_adapter&) = delete;

	std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) override;
	std::string_view limit_order(bool distinct) const noexcept override;
	void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const override;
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
	void connect(const std::string& connection_string);
	void end_transaction(short completion); // SQLSMALLINT

	SQLHENV env_{ nullptr };				 // ODBC environment handle
	SQLHDBC dbc_{ nullptr };				 // ODBC connection handle
	detail::mssql_identity last_identity_{}; // From the last INSERT via query()
	std::shared_ptr<detail::transaction_status> status_{ std::make_shared<detail::transaction_status>() };
};

} // namespace ar
