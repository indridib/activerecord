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
#include <memory>
#include <sql.h>
#include <sqlext.h>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ar {

// Helper function to check ODBC return codes. SQLRETURN and SQLSMALLINT are both short; the parameter
// order follows ODBC's own (return code, handle type, handle).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- see comment above; internal helper
static void check_odbc_error(SQLRETURN ret, SQLSMALLINT handle_type, SQLHANDLE handle, std::string_view context) {
	if (ret != SQL_SUCCESS && ret != SQL_SUCCESS_WITH_INFO) {
		std::array<SQLCHAR, 6> sql_state{};
		std::array<SQLCHAR, SQL_MAX_MESSAGE_LENGTH> message{};
		SQLINTEGER native_error{ 0 };
		SQLSMALLINT text_length{ 0 };

		SQLGetDiagRec(handle_type, handle, 1, sql_state.data(), &native_error, message.data(),
					  static_cast<SQLSMALLINT>(message.size()), &text_length);

		std::string error{ std::string{ context } + ": " };
		error += reinterpret_cast<char*>(message.data());
		error += " (SQLSTATE: " + std::string(reinterpret_cast<char*>(sql_state.data())) + ")";

		throw ex::activerecord(error);
	}
}

namespace {
// Strings cross ODBC as UTF-16 in char16_t buffers. A unixODBC built with a 4-byte SQLWCHAR is not supported.
static_assert(sizeof(SQLWCHAR) == sizeof(char16_t), "SQLWCHAR must be a UTF-16 code unit");

std::u16string to_wide(std::string_view text) {
	constexpr std::array<char32_t, 5> min_value{ 0, 0, 0x80, 0x800, 0x10000 };
	std::u16string wide;
	wide.reserve(text.size());
	for (std::size_t i{ 0 }; i < text.size();) {
		const auto lead{ static_cast<unsigned char>(text[i]) };
		std::size_t length{ 0 };
		char32_t code{ 0 };
		if (lead < 0x80) {
			length = 1;
			code = lead;
		} else if ((lead & 0xE0) == 0xC0) {
			length = 2;
			code = lead & 0x1Fu;
		} else if ((lead & 0xF0) == 0xE0) {
			length = 3;
			code = lead & 0x0Fu;
		} else if ((lead & 0xF8) == 0xF0) {
			length = 4;
			code = lead & 0x07u;
		} else {
			throw ex::activerecord("Invalid UTF-8 in a string parameter at byte {}", i);
		}
		if (text.size() - i < length) {
			throw ex::activerecord("Invalid UTF-8 in a string parameter at byte {}", i);
		}
		for (std::size_t k{ 1 }; k < length; ++k) {
			const auto next{ static_cast<unsigned char>(text[i + k]) };
			if ((next & 0xC0) != 0x80) {
				throw ex::activerecord("Invalid UTF-8 in a string parameter at byte {}", i);
			}
			code = (code << 6) | (next & 0x3Fu);
		}
		if (code < min_value[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
			throw ex::activerecord("Invalid UTF-8 in a string parameter at byte {}", i);
		}
		if (code >= 0x10000) {
			code -= 0x10000;
			wide += static_cast<char16_t>(0xD800 + (code >> 10));
			wide += static_cast<char16_t>(0xDC00 + (code & 0x3FF));
		} else {
			wide += static_cast<char16_t>(code);
		}
		i += length;
	}
	return wide;
}

// An unpaired surrogate becomes U+FFFD, so text already stored can always be read.
std::string to_utf8(std::u16string_view wide) {
	std::string text;
	text.reserve(wide.size());
	for (std::size_t i{ 0 }; i < wide.size(); ++i) {
		char32_t code{ wide[i] };
		if (code >= 0xD800 && code <= 0xDBFF && i + 1 < wide.size() && wide[i + 1] >= 0xDC00 && wide[i + 1] <= 0xDFFF) {
			code = 0x10000 + ((code - 0xD800) << 10) + (wide[i + 1] - 0xDC00);
			++i;
		} else if (code >= 0xD800 && code <= 0xDFFF) {
			code = 0xFFFD;
		}
		if (code < 0x80) {
			text += static_cast<char>(code);
		} else if (code < 0x800) {
			text += static_cast<char>(0xC0 | (code >> 6));
			text += static_cast<char>(0x80 | (code & 0x3F));
		} else if (code < 0x10000) {
			text += static_cast<char>(0xE0 | (code >> 12));
			text += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
			text += static_cast<char>(0x80 | (code & 0x3F));
		} else {
			text += static_cast<char>(0xF0 | (code >> 18));
			text += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
			text += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
			text += static_cast<char>(0x80 | (code & 0x3F));
		}
	}
	return text;
}

std::string sql_state(SQLSMALLINT handle_type, SQLHANDLE handle) {
	std::array<SQLCHAR, 6> state{};
	SQLINTEGER native_error{ 0 };
	SQLSMALLINT text_length{ 0 };
	SQLGetDiagRec(handle_type, handle, 1, state.data(), &native_error, nullptr, 0, &text_length);
	return reinterpret_cast<const char*>(state.data());
}

// Error 1205: the server chose this connection as the deadlock victim and rolled back its transaction
bool is_deadlock_victim(SQLHSTMT stmt) {
	constexpr SQLINTEGER deadlock_error{ 1205 };
	std::array<SQLCHAR, 6> state{};
	SQLINTEGER native_error{ 0 };
	SQLSMALLINT text_length{ 0 };
	for (SQLSMALLINT record{ 1 }; SQL_SUCCEEDED(
			 SQLGetDiagRec(SQL_HANDLE_STMT, stmt, record, state.data(), &native_error, nullptr, 0, &text_length));
		 ++record) {
		if (native_error == deadlock_error) {
			return true;
		}
	}
	return false;
}

SQLRETURN read_autocommit(SQLHDBC dbc, SQLUINTEGER& mode) {
	return SQLGetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, &mode, SQL_IS_UINTEGER, nullptr);
}

// The driver's datetimeoffset type (msodbcsql.h, which unixODBC builds do not have)
constexpr SQLSMALLINT SQL_SS_TIMESTAMPOFFSET{ -155 };

bool is_character_type(SQLSMALLINT data_type) {
	switch (data_type) {
	case SQL_CHAR:
	case SQL_VARCHAR:
	case SQL_LONGVARCHAR:
	case SQL_WCHAR:
	case SQL_WVARCHAR:
	case SQL_WLONGVARCHAR:
		return true;
	default:
		return false;
	}
}

// Reads a character column in parts. Every value must end with SQL_SUCCESS and a valid length.
attribute read_text(SQLHSTMT stmt, SQLUSMALLINT column_index) {
	std::array<char16_t, 1024> chunk{};
	constexpr SQLLEN chunk_bytes{ static_cast<SQLLEN>(sizeof(chunk)) };
	constexpr SQLLEN capacity{ chunk_bytes - static_cast<SQLLEN>(sizeof(char16_t)) };
	std::u16string wide;
	bool truncated{ false };
	while (true) {
		SQLLEN indicator{ 0 };
		const SQLRETURN ret{ SQLGetData(stmt, column_index, SQL_C_WCHAR, chunk.data(), chunk_bytes, &indicator) };
		if (ret == SQL_SUCCESS) {
			if (indicator == SQL_NULL_DATA && !truncated) {
				return {};
			}
			if (indicator < (truncated ? 1 : 0) || indicator > capacity || indicator % 2 != 0) {
				break;
			}
			wide.append(chunk.data(), static_cast<std::size_t>(indicator) / 2);
			return { to_utf8(wide) };
		}
		if (ret == SQL_SUCCESS_WITH_INFO && sql_state(SQL_HANDLE_STMT, stmt) == "01004" &&
			(indicator == SQL_NO_TOTAL || (indicator > capacity && indicator % 2 == 0))) {
			wide.append(chunk.data(), static_cast<std::size_t>(capacity) / 2);
			truncated = true;
			continue;
		}
		if (ret == SQL_ERROR) {
			check_odbc_error(ret, SQL_HANDLE_STMT, stmt, "SQLGetData failed");
		}
		break;
	}
	throw ex::activerecord("Column {}: SQLGetData returned an incomplete or invalid text value", column_index);
}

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
} // namespace

// ============================================================================
// mssql_statement implementation
// ============================================================================

std::size_t detail::mssql_identity::value() const {
	if (unreadable) {
		throw ex::activerecord("Reading the new id failed: {}", error.data());
	}
	return id;
}

mssql_statement::mssql_statement(SQLHDBC dbc, std::shared_ptr<detail::transaction_status> status)
	: statement(), dbc_(dbc), status_(std::move(status)) {
	SQLRETURN ret{ SQLAllocHandle(SQL_HANDLE_STMT, dbc_, &stmt_) };
	check_odbc_error(ret, SQL_HANDLE_DBC, dbc_, "Failed to allocate statement handle");
}

mssql_statement::~mssql_statement() {
	if (stmt_ != nullptr && !detail::is_closed(status_)) { // SQLDisconnect has freed it otherwise
		SQLFreeHandle(SQL_HANDLE_STMT, stmt_);
		stmt_ = nullptr;
	}
}

void mssql_statement::check(short ret, std::string_view context) {
	if (ret == SQL_ERROR && status_ != nullptr && is_deadlock_victim(stmt_)) {
		SQLUINTEGER mode{ SQL_AUTOCOMMIT_ON };
		if (!SQL_SUCCEEDED(read_autocommit(dbc_, mode)) || mode == SQL_AUTOCOMMIT_OFF) {
			*status_ = detail::transaction_status::rolled_back;
		}
	}
	check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, context);
}

void mssql_statement::execute(const std::string& command, const attribute_vector& values) {
	detail::require_usable(status_);
	num_columns_ = 0;
	has_data_ = false;
	affected_rows_ = 0;
	check(SQLFreeStmt(stmt_, SQL_CLOSE), "Closing the previous result failed"); // SQLPrepare fails while it is open
	check(SQLFreeStmt(stmt_, SQL_RESET_PARAMS), "Resetting the previous parameters failed");
	SQLRETURN ret;

	ret = SQLPrepare(stmt_, (SQLCHAR*)command.c_str(), SQL_NTS);
	check(ret, "SQLPrepare failed");

	if (!values.empty()) {
		std::vector<SQLLEN> indicators(values.size());
		std::vector<SQLBIGINT> int_values(values.size());
		std::vector<double> double_values(values.size());
		std::vector<std::u16string> string_values(values.size());

		for (size_t i = 0; i < values.size(); ++i) {
			SQLUSMALLINT param_number{ static_cast<SQLUSMALLINT>(i + 1) };
			const attribute& param = values[i];

			switch (param.type()) {
			case type_null:
				indicators[i] = SQL_NULL_DATA;
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, nullptr, 0,
									   &indicators[i]);
				break;

			case type_string: {
				constexpr std::size_t max_bounded_units{ 4000 }; // longer values bind as NVARCHAR(MAX), size 0
				string_values[i] = to_wide(param.as_string());
				const std::size_t units{ string_values[i].size() };
				const SQLULEN column_size{ units == 0 ? 1 : (units > max_bounded_units ? 0 : units) };
				indicators[i] = static_cast<SQLLEN>(units * sizeof(char16_t));
				ret = SQLBindParameter(stmt_, param_number, SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR, column_size, 0,
									   string_values[i].data(), static_cast<SQLLEN>((units + 1) * sizeof(char16_t)),
									   &indicators[i]);
				break;
			}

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
		return;
	}
	check(ret, "SQLExecute failed");

	SQLSMALLINT cols;
	ret = SQLNumResultCols(stmt_, &cols);
	check_odbc_error(ret, SQL_HANDLE_STMT, stmt_, "SQLNumResultCols failed");

	num_columns_ = static_cast<unsigned short>(cols); // SQLNumResultCols never reports a negative count
	has_data_ = (num_columns_ > 0);
	SQLLEN row_count{ 0 };
	ret = SQLRowCount(stmt_, &row_count);
	if ((ret == SQL_SUCCESS || ret == SQL_SUCCESS_WITH_INFO) && row_count > 0) {
		affected_rows_ = static_cast<std::size_t>(row_count);
	}
}

std::size_t mssql_statement::read_insert_id() {
	return read_identity().value();
}

detail::mssql_identity mssql_statement::read_identity() {
	detail::require_usable(status_);
	SQLRETURN ret{ SQL_SUCCESS };
	while (num_columns_ == 0) {
		ret = SQLMoreResults(stmt_);
		if (ret == SQL_NO_DATA) {
			return {};
		}
		check(ret, "SQLMoreResults failed");
		SQLSMALLINT cols{ 0 };
		check_odbc_error(SQLNumResultCols(stmt_, &cols), SQL_HANDLE_STMT, stmt_, "SQLNumResultCols failed");
		num_columns_ = static_cast<unsigned short>(cols); // never negative
	}

	has_data_ = false; // the identity row is consumed here
	ret = SQLFetch(stmt_);
	if (ret == SQL_NO_DATA) {
		return {};
	}
	SQLBIGINT id{ 0 };
	SQLLEN indicator{ 0 };
	if (SQL_SUCCEEDED(ret)) {
		ret = SQLGetData(stmt_, 1, SQL_C_SBIGINT, &id, 0, &indicator);
	}
	if (!SQL_SUCCEEDED(ret)) {
		if (is_deadlock_victim(stmt_)) {
			check(ret, "Reading the new id failed");
		}
		detail::mssql_identity unreadable{ .unreadable = true };
		std::array<SQLCHAR, 6> sql_state{};
		SQLINTEGER native_error{ 0 };
		SQLSMALLINT length{ 0 };
		SQLGetDiagRec(SQL_HANDLE_STMT, stmt_, 1, sql_state.data(), &native_error,
					  reinterpret_cast<SQLCHAR*>(unreadable.error.data()),
					  static_cast<SQLSMALLINT>(unreadable.error.size()), &length);
		return unreadable;
	}
	return { .id = indicator == SQL_NULL_DATA || id <= 0 ? std::size_t{ 0 } : static_cast<std::size_t>(id) };
}

bool mssql_statement::fetch() {
	if (!has_data_) {
		return false;
	}

	detail::require_usable(status_);
	SQLRETURN ret{ SQLFetch(stmt_) };

	if (ret == SQL_SUCCESS || ret == SQL_SUCCESS_WITH_INFO) {
		return true;
	} else if (ret == SQL_NO_DATA) {
		return false;
	} else {
		check(ret, "SQLFetch failed");
		return false;
	}
}

void mssql_statement::get_attributes(attribute_map& attributes) {
	if (!has_data_ || num_columns_ == 0) {
		return;
	}
	if (detail::is_closed(status_)) {
		detail::require_usable(status_); // unlike a lost transaction, this leaves no row to read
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
	if (is_character_type(data_type)) {
		return read_text(stmt, column_index);
	}

	// Read the text form of other types in chunks to avoid fixed-size truncation.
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
	case SQL_SS_TIMESTAMPOFFSET:
		return { datetime::parse(normalize_mssql_datetime(value_str)) };

	default: // includes time of day (SQL_TYPE_TIME, the driver's TIME2): kept as text, as in PHP ActiveRecord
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
	*status_ = detail::transaction_status::closed;
	if (dbc_ != nullptr) {
		// SQLDisconnect fails while a transaction is open, and the server would keep its locks
		SQLUINTEGER mode{ SQL_AUTOCOMMIT_OFF };
		if (!SQL_SUCCEEDED(read_autocommit(dbc_, mode)) || mode == SQL_AUTOCOMMIT_OFF) {
			SQLEndTran(SQL_HANDLE_DBC, dbc_, SQL_ROLLBACK);
		}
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
	auto stmt{ std::make_unique<mssql_statement>(dbc_, status_) };
	if (is_insert(sql)) {
		// Read the new identity in the same batch: SCOPE_IDENTITY() is NULL in a later batch because
		// the prepared INSERT is its own scope, and @@IDENTITY would return an identity inserted by
		// a trigger instead of this row's.
		detail::require_usable(status_); // a refused INSERT keeps the last id
		last_identity_ = {};
		stmt->execute(sql + ";\nSELECT CAST(SCOPE_IDENTITY() AS BIGINT)", values);
		last_identity_ = stmt->read_identity();
	} else {
		stmt->execute(sql, values);
	}
	return stmt;
}

// OFFSET ... FETCH needs an ORDER BY. With DISTINCT it must name a selected column, and any of them can be sorted.
std::string_view mssql_adapter::limit_order(bool distinct) const noexcept {
	return distinct ? "1" : "(SELECT 0)";
}

void mssql_adapter::limit(std::string& sql, std::int64_t offset, std::int64_t limit) const {
	if (offset >= 0 || limit >= 0) {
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
	return last_identity_.value();
}

// ODBC transaction control: T-SQL BEGIN TRANSACTION inside a prepared statement unbalances @@TRANCOUNT
static void set_autocommit(SQLHDBC dbc, bool on) {
	const SQLPOINTER mode{ on ? (SQLPOINTER)SQL_AUTOCOMMIT_ON : (SQLPOINTER)SQL_AUTOCOMMIT_OFF };
	const SQLRETURN ret{ SQLSetConnectAttr(dbc, SQL_ATTR_AUTOCOMMIT, mode, SQL_IS_UINTEGER) };
	check_odbc_error(ret, SQL_HANDLE_DBC, dbc, "Failed to set autocommit");
}

void mssql_adapter::end_transaction(short completion) {
	static_assert(std::is_same_v<SQLSMALLINT, short>, "header declares completion as short");
	const bool commit{ completion == SQL_COMMIT };
	check_odbc_error(SQLEndTran(SQL_HANDLE_DBC, dbc_, completion), SQL_HANDLE_DBC, dbc_,
					 commit ? "Commit failed" : "Rollback failed");
	try {
		set_autocommit(dbc_, true);
	} catch (const ex::activerecord& e) {
		*status_ = detail::transaction_status::reset_failed;
		throw ex::activerecord("The transaction was {} and must not be repeated, but the connection could not leave "
							   "transaction mode; call rollback() or discard the connection. {}",
							   commit ? "committed" : "rolled back", e.what());
	}
	*status_ = detail::transaction_status::usable;
}

void mssql_adapter::begin_transaction() {
	detail::require_usable(status_);
	SQLUINTEGER mode{ SQL_AUTOCOMMIT_ON };
	check_odbc_error(read_autocommit(dbc_, mode), SQL_HANDLE_DBC, dbc_, "Failed to read autocommit");
	if (mode == SQL_AUTOCOMMIT_OFF) {
		detail::throw_transaction_open();
	}
	set_autocommit(dbc_, false);
	count_transaction();
}

void mssql_adapter::commit() {
	detail::require_usable(status_);
	end_transaction(SQL_COMMIT);
}

void mssql_adapter::rollback() {
	if (*status_ == detail::transaction_status::reset_failed) {
		set_autocommit(dbc_, true); // the transaction itself has ended
		*status_ = detail::transaction_status::usable;
		return;
	}
	end_transaction(SQL_ROLLBACK);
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
		return std::format("NVARCHAR({})", column.length);
	case column_type::text:
		return "NVARCHAR(MAX)";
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
	// SQL Server rejects a longer NVARCHAR or a unique NVARCHAR(MAX) in CREATE TABLE itself. These checks
	// cover what it accepts with a warning (an over-long key) or rejects after the table exists (CREATE INDEX).
	constexpr std::size_t max_key_units{ 850 }; // 1700-byte nonclustered index key
	for (const column_schema& column : schema.columns) {
		if (column.name == schema.primary_key) {
			continue;
		}
		if (column.index && column.type == column_type::text) {
			throw ex::activerecord("Table {}, column {}: SQL Server cannot index an NVARCHAR(MAX) column", schema.name,
								   column.name);
		}
		if ((column.index || column.unique) && column.type == column_type::string && column.length > max_key_units) {
			throw ex::activerecord("Table {}, column {}: SQL Server indexes NVARCHAR of at most {} UTF-16 units",
								   schema.name, column.name, max_key_units);
		}
	}
}

} // namespace ar
