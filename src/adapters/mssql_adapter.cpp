// ============================================================================
// mssql_adapter.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Implementation of MS-SQL Server adapter using ODBC
//

#include "parse_number.h"

#include <activerecord/activerecord.h>
#include <activerecord/adapters/mssql_adapter.h>
#include <activerecord/schema.h>
#include <format>

#ifdef _WIN32
#include <windows.h>
#endif
#include <array>
#include <cctype>
#include <cstring>
#include <sql.h>
#include <sqlext.h>
#include <sstream>
#include <string>
#include <type_traits>

namespace ar {

// Helper function to check ODBC return codes. SQLRETURN and SQLSMALLINT are both short; the parameter
// order follows ODBC's own (return code, handle type, handle).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- see comment above; internal helper
static void check_odbc_error(SQLRETURN ret, SQLSMALLINT handle_type, SQLHANDLE handle, const std::string& context) {
	if (ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) {
		std::array<SQLCHAR, 6> sql_state{};
		std::array<SQLCHAR, SQL_MAX_MESSAGE_LENGTH> message{};
		SQLINTEGER native_error{ 0 };
		SQLSMALLINT text_length{ 0 };

		SQLGetDiagRec(handle_type, handle, 1, sql_state.data(), &native_error, message.data(),
					  static_cast<SQLSMALLINT>(message.size()), &text_length);

		std::string error{ context + ": " };
		error += reinterpret_cast<char*>(message.data());
		error += " (SQLSTATE: " + std::string(reinterpret_cast<char*>(sql_state.data())) + ")";

		throw ex::activerecord(error);
	}
}

namespace {
std::string normalize_mssql_datetime(std::string value) {
	for (char& c : value) {
		if (c == 'T') {
			c = ' ';
		}
	}

	const std::size_t space_pos{ value.find(' ') };
	if (space_pos != std::string::npos) {
		std::size_t tz_pos{ value.find_first_of("Zz+-", space_pos + 1) };
		if (tz_pos != std::string::npos) {
			value.erase(tz_pos);
		}

		std::size_t frac_pos{ value.find('.', space_pos + 1) };
		if (frac_pos != std::string::npos) {
			value.erase(frac_pos);
		}
	}

	return value;
}

bool is_insert(std::string_view sql) {
	const std::size_t start{ sql.find_first_not_of(" \t\r\n") };
	if (start == std::string_view::npos || sql.size() - start < 6) {
		return false;
	}
	constexpr std::string_view keyword{ "insert" };
	for (std::size_t i{ 0 }; i < keyword.size(); ++i) {
		if (std::tolower(static_cast<unsigned char>(sql[start + i])) != keyword[i]) {
			return false;
		}
	}
	return true;
}

bool contains_order_by(std::string_view sql) {
	for (std::size_t i{ 0 }; i + 8 <= sql.size(); ++i) {
		if (std::tolower(static_cast<unsigned char>(sql[i])) == 'o' &&
			std::tolower(static_cast<unsigned char>(sql[i + 1])) == 'r' &&
			std::tolower(static_cast<unsigned char>(sql[i + 2])) == 'd' &&
			std::tolower(static_cast<unsigned char>(sql[i + 3])) == 'e' &&
			std::tolower(static_cast<unsigned char>(sql[i + 4])) == 'r' &&
			std::isspace(static_cast<unsigned char>(sql[i + 5])) != 0 &&
			std::tolower(static_cast<unsigned char>(sql[i + 6])) == 'b' &&
			std::tolower(static_cast<unsigned char>(sql[i + 7])) == 'y') {
			return true;
		}
	}
	return false;
}
} // namespace

// ============================================================================
// mssql_statement implementation
// ============================================================================

mssql_statement::mssql_statement(SQLHDBC dbc) : statement(), dbc_(dbc) {
	SQLRETURN ret{ SQLAllocHandle(SQL_HANDLE_STMT, dbc_, &stmt_) };
	check_odbc_error(ret, SQL_HANDLE_DBC, dbc_, "Failed to allocate statement handle");
}

mssql_statement::~mssql_statement() {
	if (stmt_ != nullptr) {
		SQLFreeHandle(SQL_HANDLE_STMT, stmt_);
		stmt_ = nullptr;
	}
}

void mssql_statement::execute(const std::string& command, const attribute_vector& values) {
	SQLRETURN ret;

	ret = SQLPrepare(stmt_, (SQLCHAR*)command.c_str(), SQL_NTS);
	check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLPrepare failed");

	if (!values.empty()) {
		std::vector<SQLLEN> indicators(values.size());
		std::vector<SQLBIGINT> int_values(values.size());
		std::vector<double> double_values(values.size());
		std::vector<std::string> string_values(values.size());

		for (size_t i = 0; i < values.size(); ++i) {
			SQLUSMALLINT param_number{ static_cast<SQLUSMALLINT>(i + 1) };
			const attribute& param = values[i];

			switch (param.type()) {
			case type_null:
				indicators[i] = SQL_NULL_DATA;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, nullptr, 0,
									   &indicators[i]);
				break;

			case type_string:
				string_values[i] = param.as_string();
				indicators[i] = SQL_NTS;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR,
									   static_cast<SQLULEN>(string_values[i].length()), 0,
									   (SQLPOINTER)string_values[i].c_str(),
									   static_cast<SQLLEN>(string_values[i].length()), &indicators[i]);
				break;

			case type_integer:
				int_values[i] = param.as_integer();
				indicators[i] = 0;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0,
									   &int_values[i], 0, &indicators[i]);
				break;

			case type_date:
				int_values[i] = static_cast<SQLBIGINT>(param.as_date().timestamp());
				indicators[i] = 0;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0,
									   &int_values[i], 0, &indicators[i]);
				break;

			case type_decimal:
				double_values[i] = param.as_real();
				indicators[i] = 0;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0,
									   &double_values[i], 0, &indicators[i]);
				break;

			case type_bool:
				int_values[i] = param.as_bool() ? 1 : 0;
				indicators[i] = 0;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_BIT, SQL_BIT, 0, 0, &int_values[i],
									   0, &indicators[i]);
				break;

			default:
				indicators[i] = SQL_NULL_DATA;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, nullptr, 0,
									   &indicators[i]);
				break;
			}

			check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLBindParameter failed");
		}

		// Execute while bound parameter storage is still alive.
		ret = SQLExecute(stmt_);
	} else {
		ret = SQLExecute(stmt_);
	}

	// SQL_NO_DATA is not an error: an UPDATE or DELETE that matched no rows. Report 0 affected
	// rows so callers can react (e.g. model's optimistic locking throws ex::stale_record).
	if (ret == SQL_NO_DATA) {
		num_columns_ = 0;
		has_data_ = false;
		affected_rows_ = 0;
		return;
	}
	check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLExecute failed");

	SQLSMALLINT cols;
	ret = SQLNumResultCols(stmt_, &cols);
	check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLNumResultCols failed");

	num_columns_ = static_cast<unsigned short>(cols); // SQLNumResultCols never reports a negative count
	has_data_ = (num_columns_ > 0);
	affected_rows_ = 0;
	SQLLEN row_count{ 0 };
	ret = SQLRowCount(stmt_, &row_count);
	if ((ret == SQL_SUCCESS || ret == SQL_SUCCESS_WITH_INFO) && row_count > 0) {
		affected_rows_ = static_cast<std::size_t>(row_count);
	}
}

std::size_t mssql_statement::read_insert_id() {
	SQLRETURN ret{ SQL_SUCCESS };
	while (num_columns_ == 0) {
		ret = SQLMoreResults(stmt_);
		if (ret == SQL_NO_DATA) {
			return 0;
		}
		check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLMoreResults failed");
		SQLSMALLINT cols{ 0 };
		check_odbc_error(SQLNumResultCols(stmt_, &cols), SQL_HANDLE_STMT, stmt_, "SQLNumResultCols failed");
		num_columns_ = static_cast<unsigned short>(cols); // never negative
	}

	SQLBIGINT id{ 0 };
	SQLLEN indicator{ 0 };
	ret = SQLFetch(stmt_);
	if (ret == SQL_SUCCESS || ret == SQL_SUCCESS_WITH_INFO) {
		ret = SQLGetData(stmt_, 1, SQL_C_SBIGINT, &id, 0, &indicator);
	}
	has_data_ = false; // the identity row has been consumed
	if ((ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) || indicator == SQL_NULL_DATA || id <= 0) {
		return 0;
	}
	return static_cast<std::size_t>(id);
}

bool mssql_statement::fetch() {
	if (!has_data_) {
		return false;
	}

	SQLRETURN ret{ SQLFetch(stmt_) };

	if (ret == SQL_SUCCESS || ret == SQL_SUCCESS_WITH_INFO) {
		return true;
	} else if (ret == SQL_NO_DATA) {
		return false;
	} else {
		check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLFetch failed");
		return false;
	}
}

void mssql_statement::get_attributes(attribute_map& attributes) {
	if (!has_data_ || num_columns_ == 0) {
		return;
	}

	for (SQLUSMALLINT i = 1; i <= num_columns_; ++i) {
		std::array<SQLCHAR, 256> column_name{};
		SQLSMALLINT name_length{ 0 };
		SQLRETURN ret = SQLDescribeCol(stmt_, i, column_name.data(), static_cast<SQLSMALLINT>(column_name.size()),
									   &name_length, nullptr, nullptr, nullptr, nullptr);
		check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLDescribeCol failed");

		std::string col_name{ reinterpret_cast<char*>(column_name.data()) };
		attributes.emplace(col_name, field_as_attribute(stmt_, i));
	}
}

attribute mssql_statement::field_as_attribute(SQLHSTMT stmt, unsigned short column_index) {
	static_assert(std::is_same_v<SQLUSMALLINT, unsigned short>, "header declares column_index as unsigned short");
	SQLSMALLINT data_type;
	SQLRETURN ret = SQLDescribeCol(stmt, column_index, nullptr, 0, nullptr, &data_type, nullptr, nullptr, nullptr);

	if (ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) {
		return {};
	}

	// Read text data in chunks to avoid fixed-size truncation.
	SQLLEN indicator{ 0 };
	std::string value_str;
	value_str.reserve(128);
	std::array<char, 2048> chunk{};

	while (true) {
		chunk.fill('\0');
		ret = SQLGetData(stmt, column_index, SQL_C_CHAR, chunk.data(), static_cast<SQLLEN>(chunk.size()), &indicator);

		if (indicator == SQL_NULL_DATA) {
			return {};
		}
		if (ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) {
			return {};
		}

		value_str += chunk.data();

		// SQL_SUCCESS means full value consumed in this call.
		if (ret == SQL_SUCCESS) {
			break;
		}
	}

	switch (data_type) {
	case SQL_BIT:
		return { !value_str.empty() && (value_str[0] == '1' || value_str[0] == 't' || value_str[0] == 'T') };

	case SQL_TINYINT:
	case SQL_SMALLINT:
	case SQL_INTEGER:
	case SQL_BIGINT:
		return { std::stoll(value_str) };

	case SQL_REAL:
	case SQL_FLOAT:
	case SQL_DOUBLE:
	case SQL_DECIMAL:
	case SQL_NUMERIC:
		return { detail::parse_double(value_str) };

	case SQL_TYPE_DATE:
	case SQL_TYPE_TIMESTAMP:
		return { datetime::parse(normalize_mssql_datetime(value_str)) };

	case SQL_TYPE_TIME:
		return { datetime::parse(std::string("1970-01-01 ") + normalize_mssql_datetime(value_str)) };

	case SQL_CHAR:
	case SQL_VARCHAR:
	case SQL_LONGVARCHAR:
	case SQL_WCHAR:
	case SQL_WVARCHAR:
	case SQL_WLONGVARCHAR:
	default:
		return { value_str };
	}
}

// ============================================================================
// mssql_adapter implementation
// ============================================================================

mssql_adapter::mssql_adapter(const std::string& dsn, const std::string& user, const std::string& password)
	: connection() {
	std::ostringstream connstr;
	connstr << "DSN=" << dsn << ";UID=" << user << ";PWD=" << password << ";";
	connect(connstr.str());
}

mssql_adapter::mssql_adapter(const std::string& connection_string) : connection() {
	connect(connection_string);
}

mssql_adapter::mssql_adapter(const std::string& server, const std::string& database, const std::string& user,
							 const std::string& password, unsigned int port)
	: connection() {
	std::ostringstream connstr;
	connstr << "DRIVER={ODBC Driver 17 for SQL Server};"
			<< "SERVER=" << server << "," << port << ";"
			<< "DATABASE=" << database << ";"
			<< "UID=" << user << ";"
			<< "PWD=" << password << ";";
	connect(connstr.str());
}

void mssql_adapter::connect(const std::string& connection_string) {
	SQLRETURN ret;

	ret = SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env_);
	check_odbc_error(ret, SQL_HANDLE_ENV, env_, "Failed to allocate environment handle");

	ret = SQLSetEnvAttr(env_, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
	check_odbc_error(ret, SQL_HANDLE_ENV, env_, "Failed to set ODBC version");

	ret = SQLAllocHandle(SQL_HANDLE_DBC, env_, &dbc_);
	check_odbc_error(ret, SQL_HANDLE_ENV, env_, "Failed to allocate connection handle");

	std::array<SQLCHAR, 1024> out_conn_str{};
	SQLSMALLINT out_conn_str_len{ 0 };

	ret = SQLDriverConnect(dbc_, nullptr, (SQLCHAR*)connection_string.c_str(), SQL_NTS, out_conn_str.data(),
						   static_cast<SQLSMALLINT>(out_conn_str.size()), &out_conn_str_len, SQL_DRIVER_NOPROMPT);

	if (ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) {
		try {
			check_odbc_error(ret, SQL_HANDLE_DBC, dbc_, "Failed to connect to database");
		} catch (...) {
			SQLFreeHandle(SQL_HANDLE_DBC, dbc_);
			SQLFreeHandle(SQL_HANDLE_ENV, env_);
			dbc_ = nullptr;
			env_ = nullptr;
			throw;
		}
	}
}

mssql_adapter::~mssql_adapter() {
	if (dbc_ != nullptr) {
		SQLDisconnect(dbc_);
		SQLFreeHandle(SQL_HANDLE_DBC, dbc_);
		dbc_ = nullptr;
	}
	if (env_ != nullptr) {
		SQLFreeHandle(SQL_HANDLE_ENV, env_);
		env_ = nullptr;
	}
}

std::unique_ptr<statement> mssql_adapter::query(const std::string& sql, const attribute_vector& values) {
	auto stmt{ std::make_unique<mssql_statement>(dbc_) };
	if (is_insert(sql)) {
		// Read the new identity in the same batch: SCOPE_IDENTITY() is NULL in a later batch because
		// the prepared INSERT is its own scope, and @@IDENTITY would return an identity inserted by
		// a trigger instead of this row's.
		stmt->execute(sql + ";\nSELECT CAST(SCOPE_IDENTITY() AS BIGINT)", values);
		last_insert_id_ = stmt->read_insert_id();
	} else {
		stmt->execute(sql, values);
	}
	return stmt;
}

void mssql_adapter::limit(std::string& sql, long offset, long limit) const {
	// SQL Server 2012+ uses OFFSET ... ROWS FETCH NEXT ... ROWS ONLY
	// This requires an ORDER BY clause
	if (offset >= 0 || limit >= 0) {
		if (!contains_order_by(sql)) {
			sql += " ORDER BY (SELECT 0)";
		}
		if (offset >= 0) {
			sql += " OFFSET " + std::to_string(offset) + " ROWS";
		} else {
			sql += " OFFSET 0 ROWS";
		}

		if (limit >= 0) {
			sql += " FETCH NEXT " + std::to_string(limit) + " ROWS ONLY";
		}
	}
}

std::size_t mssql_adapter::insert_id() const {
	return last_insert_id_;
}

// ODBC transaction control: T-SQL BEGIN TRANSACTION inside a prepared statement unbalances @@TRANCOUNT
static void set_autocommit(SQLHDBC dbc, bool on) {
	const SQLPOINTER mode{ on ? (SQLPOINTER)SQL_AUTOCOMMIT_ON : (SQLPOINTER)SQL_AUTOCOMMIT_OFF };
	const SQLRETURN ret{ SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, mode, SQL_IS_UINTEGER) };
	check_odbc_error(ret, SQL_HANDLE_DBC, dbc, "Failed to set autocommit");
}

static void end_transaction(SQLHDBC dbc, SQLSMALLINT completion) {
	check_odbc_error(SQLEndTran(SQL_HANDLE_DBC, dbc, completion), SQL_HANDLE_DBC, dbc,
					 completion == SQL_COMMIT ? "Commit failed" : "Rollback failed");
	set_autocommit(dbc, true);
}

void mssql_adapter::begin_transaction() {
	set_autocommit(dbc_, false);
}

void mssql_adapter::commit() {
	end_transaction(dbc_, SQL_COMMIT);
}

void mssql_adapter::rollback() {
	end_transaction(dbc_, SQL_ROLLBACK);
}

std::string mssql_adapter::escape(std::string_view str) const {
	if (str.size() >= 2 && str.front() == '[' && str.back() == ']') {
		return std::string(str);
	}
	std::string escaped;
	escaped.reserve(str.size() + 2);
	escaped += '[';
	for (const char c : str) {
		if (c == ']') {
			escaped += ']';
		}
		escaped += c;
	}
	escaped += ']';
	return escaped;
}

// ============================================================================
// DDL
// ============================================================================

std::string mssql_adapter::column_type_sql(const column_schema& column) const {
	switch (column.type) {
	case column_type::bigint:
	case column_type::datetime:
		return "BIGINT";
	case column_type::integer:
		return "INT";
	case column_type::real:
		return "FLOAT";
	case column_type::decimal:
		return std::format("DECIMAL({},{})", column.precision, column.scale);
	case column_type::boolean:
		return "BIT";
	case column_type::string:
		return std::format("VARCHAR({})", column.length);
	case column_type::text:
		return "VARCHAR(MAX)";
	}
	throw ex::activerecord("Column {}: invalid column type", column.name);
}

std::string mssql_adapter::primary_key_sql() const {
	return "BIGINT IDENTITY(1,1) PRIMARY KEY";
}

std::string mssql_adapter::literal_sql(const column_schema& column) const {
	return detail::numeric_literal_sql(column, "1", "0");
}

bool mssql_adapter::table_exists(std::string_view name) {
	return query("SELECT 1 FROM sys.tables WHERE name = ? AND schema_id = SCHEMA_ID()", { attribute{ name } })->fetch();
}

void mssql_adapter::check_table(const table_schema& schema) const {
	constexpr std::size_t max_varchar{ 8000 };
	constexpr std::size_t max_indexed_varchar{ 1700 }; // nonclustered index key bytes
	for (const column_schema& column : schema.columns) {
		const bool keyed{ column.name != schema.primary_key && (column.index || column.unique) };
		if (column.type == column_type::string && column.length > max_varchar) {
			throw ex::activerecord("Table {}, column {}: SQL Server VARCHAR holds at most {} characters", schema.name,
								   column.name, max_varchar);
		}
		if (keyed && column.type == column_type::text) {
			throw ex::activerecord("Table {}, column {}: SQL Server cannot index or make unique a VARCHAR(MAX) column",
								   schema.name, column.name);
		}
		if (keyed && column.type == column_type::string && column.length > max_indexed_varchar) {
			throw ex::activerecord("Table {}, column {}: SQL Server indexes VARCHAR of at most {} characters",
								   schema.name, column.name, max_indexed_varchar);
		}
	}
}

} // namespace ar
