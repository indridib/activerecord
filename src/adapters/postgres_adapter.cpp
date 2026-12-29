// ============================================================================
// postgres_adapter.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Implementation of PostgreSQL adapter
//

#include "parse_number.h"

#include <activerecord/activerecord.h>
#include <activerecord/adapters/postgres_adapter.h>
#include <activerecord/schema.h>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <libpq-fe.h>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ar {

namespace {

// RAII wrapper for PGresult to prevent resource leaks
class pg_result_guard {
  public:
	explicit pg_result_guard(PGresult* res) : result_(res) {}
	~pg_result_guard() {
		if (result_ != nullptr) {
			PQclear(result_);
		}
	}

	pg_result_guard(const pg_result_guard&) = delete;
	pg_result_guard& operator=(const pg_result_guard&) = delete;
	pg_result_guard(pg_result_guard&&) = delete;
	pg_result_guard& operator=(pg_result_guard&&) = delete;

	PGresult* get() const noexcept { return result_; }
	PGresult* release() noexcept {
		PGresult* temp{ result_ };
		result_ = nullptr;
		return temp;
	}

  private:
	PGresult* result_{ nullptr };
};

std::string normalize_postgres_datetime(std::string value) {
	// Accept common PostgreSQL output forms:
	// - "YYYY-MM-DD HH:MM:SS"
	// - "YYYY-MM-DDTHH:MM:SS"
	// - with fractional seconds and/or timezone suffix.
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

std::string convert_placeholders_to_postgres(std::string_view sql) {
	std::string out;
	out.reserve(sql.size() + 16);

	int param_index{ 1 };
	std::string dollar_tag;
	enum class state_t : std::uint8_t { normal, single_quote, double_quote, line_comment, block_comment, dollar_quote };
	state_t state = state_t::normal;

	auto is_tag_char = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };

	for (std::size_t i = 0; i < sql.size(); ++i) {
		const char c = sql[i];

		switch (state) {
		case state_t::normal:
			if (c == '\'') {
				state = state_t::single_quote;
				out += c;
				continue;
			}
			if (c == '"') {
				state = state_t::double_quote;
				out += c;
				continue;
			}
			if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
				state = state_t::line_comment;
				out += c;
				out += sql[++i];
				continue;
			}
			if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
				state = state_t::block_comment;
				out += c;
				out += sql[++i];
				continue;
			}
			if (c == '$') {
				std::size_t j{ i + 1 };
				while (j < sql.size() && is_tag_char(sql[j])) {
					++j;
				}
				if (j < sql.size() && sql[j] == '$') {
					dollar_tag.assign(sql.substr(i, j - i + 1));
					state = state_t::dollar_quote;
					out += dollar_tag;
					i = j;
					continue;
				}
			}
			if (c == '?') {
				out += "$" + std::to_string(param_index++);
				continue;
			}
			out += c;
			break;

		case state_t::single_quote:
			out += c;
			if (c == '\'' && i + 1 < sql.size() && sql[i + 1] == '\'') {
				out += sql[++i];
			} else if (c == '\'') {
				state = state_t::normal;
			}
			break;

		case state_t::double_quote:
			out += c;
			if (c == '"' && i + 1 < sql.size() && sql[i + 1] == '"') {
				out += sql[++i];
			} else if (c == '"') {
				state = state_t::normal;
			}
			break;

		case state_t::line_comment:
			out += c;
			if (c == '\n') {
				state = state_t::normal;
			}
			break;

		case state_t::block_comment:
			out += c;
			if (c == '*' && i + 1 < sql.size() && sql[i + 1] == '/') {
				out += sql[++i];
				state = state_t::normal;
			}
			break;

		case state_t::dollar_quote:
			if (!dollar_tag.empty() && i + dollar_tag.size() <= sql.size() &&
				sql.substr(i, dollar_tag.size()) == dollar_tag) {
				out += dollar_tag;
				i += dollar_tag.size() - 1;
				state = state_t::normal;
				continue;
			}
			out += c;
			break;
		}
	}

	return out;
}

// A whole number that fits 64 bits, with or without zero decimals ("42", "42.00"), as an integer; else the text
attribute numeric_key(std::string_view text) {
	std::string_view whole{ text };
	if (const auto point{ text.find('.') };
		point != std::string_view::npos && text.find_first_not_of('0', point + 1) == std::string_view::npos) {
		whole = text.substr(0, point);
	}
	std::int64_t value{ 0 };
	const auto [end, ec] = std::from_chars(whole.data(), whole.data() + whole.size(), value);
	if (ec == std::errc{} && end == whole.data() + whole.size()) {
		return { value };
	}
	return { std::string{ text } };
}
} // namespace

// ============================================================================
// postgres_statement implementation
// ============================================================================

postgres_statement::postgres_statement(PGconn* db, std::shared_ptr<detail::transaction_status> status)
	: statement(), db_(db), status_(std::move(status)) {}

postgres_statement::~postgres_statement() {
	reset();
}

void postgres_statement::reset() noexcept {
	PQclear(result_); // accepts null
	result_ = nullptr;
	current_row_ = -1;
	num_rows_ = 0;
	num_fields_ = 0;
	affected_rows_ = 0;
}

void postgres_statement::execute(const std::string& command, const attribute_vector& values) {
	detail::require_usable(status_);
	reset();
	if (values.empty()) {
		result_ = PQexec(db_, command.c_str());
	} else {
		// PostgreSQL placeholders are $1, $2, ...: convert '?' outside literals and comments
		std::string pg_command{ convert_placeholders_to_postgres(command) };

		std::vector<std::string> param_strings;
		std::vector<const char*> param_values;
		param_strings.reserve(values.size());
		param_values.reserve(values.size());

		for (const auto& param : values) {
			switch (param.type()) {
			case type_null:
				param_values.push_back(nullptr);
				break;

			case type_string:
				param_strings.push_back(param.as_string());
				param_values.push_back(param_strings.back().c_str());
				break;

			case type_integer:
				param_strings.push_back(std::to_string(param.as_integer()));
				param_values.push_back(param_strings.back().c_str());
				break;

			case type_date:
				param_strings.push_back(std::to_string(static_cast<long long>(param.as_date().timestamp())));
				param_values.push_back(param_strings.back().c_str());
				break;

			case type_decimal:
				// std::to_string keeps 6 decimals; {} is the shortest text that parses back to the same double
				param_strings.push_back(std::format("{}", param.as_real()));
				param_values.push_back(param_strings.back().c_str());
				break;

			case type_bool:
				param_strings.emplace_back(param.as_bool() ? "1" : "0");
				param_values.push_back(param_strings.back().c_str());
				break;

			default:
				param_values.push_back(nullptr);
				break;
			}
		}

		result_ = PQexecParams(db_, pg_command.c_str(), static_cast<int>(param_values.size()),
							   nullptr, // let server infer param types
							   param_values.data(),
							   nullptr, // param lengths (null for text)
							   nullptr, // param formats (null for text)
							   0);		// result format (0 = text)
	}

	if (result_ == nullptr) {
		throw ex::activerecord("PostgreSQL error: query returned no result");
	}
	ExecStatusType status{ PQresultStatus(result_) };
	if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) {
		std::string error{ "PostgreSQL error: " };
		error += PQresultErrorMessage(result_);
		PQclear(result_);
		result_ = nullptr;
		throw ex::activerecord(error);
	}

	num_rows_ = PQntuples(result_);
	num_fields_ = PQnfields(result_);
	const char* date_style{ PQparameterStatus(db_, "DateStyle") };
	iso_dates_ = date_style != nullptr && std::string_view{ date_style }.starts_with("ISO");
	if (const char* tuples = PQcmdTuples(result_); tuples != nullptr && tuples[0] != '\0') {
		affected_rows_ = static_cast<std::size_t>(std::strtoull(tuples, nullptr, 10));
	}
}

bool postgres_statement::fetch() {
	if (result_ == nullptr || num_rows_ == 0) {
		return false;
	}

	current_row_++;
	return current_row_ < num_rows_;
}

void postgres_statement::get_attributes(attribute_map& attributes) {
	if (result_ == nullptr || current_row_ < 0 || current_row_ >= num_rows_) {
		return;
	}

	for (int i = 0; i < num_fields_; ++i) {
		std::string column_name{ PQfname(result_, i) };
		attributes.emplace(column_name, field_as_attribute(result_, current_row_, i));
	}
}

attribute postgres_statement::returned_key() {
	if (result_ == nullptr || num_rows_ != 1 || num_fields_ != 1 || PQgetisnull(result_, 0, 0) != 0) {
		throw ex::activerecord("PostgreSQL did not return exactly one key. A trigger may have suppressed or "
							   "redirected the row");
	}
	const char* text{ PQgetvalue(result_, 0, 0) };
	const Oid type{ PQftype(result_, 0) };

	// Only types whose text identifies the same value when it is sent back. Floating point is left out: with a
	// low extra_float_digits the server rounds it, and the key could match a neighboring row.
	switch (type) {
	case 20:   // INT8OID
	case 21:   // INT2OID
	case 23:   // INT4OID
	case 1700: // NUMERICOID
		return numeric_key(text);

	case 1082: // DATEOID
	case 1114: // TIMESTAMPOID
	case 1184: // TIMESTAMPTZOID
		if (!iso_dates_) {
			throw ex::activerecord("A date or timestamp key needs the ISO DateStyle");
		}
		return { std::string{ text } };

	case 25:   // TEXTOID
	case 1042: // BPCHAROID
	case 1043: // VARCHAROID
	case 2950: // UUIDOID
		return { std::string{ text } };

	default:
		throw ex::activerecord("PostgreSQL type {} is not supported for a model's key", type);
	}
}

attribute postgres_statement::field_as_attribute(PGresult* result, int row, int column) {
	if (PQgetisnull(result, row, column) != 0) {
		return {};
	}

	const char* value_str = PQgetvalue(result, row, column);

	Oid type_oid{ PQftype(result, column) };

	// Type OIDs from pg_type.h, stable across PostgreSQL versions
	switch (type_oid) {
	case 16: // BOOLOID
		return { value_str[0] == 't' || value_str[0] == 'T' };

	case 20: // INT8OID
	case 21: // INT2OID
	case 23: // INT4OID
		return { std::stoll(value_str) };

	case 700:  // FLOAT4OID
	case 701:  // FLOAT8OID
	case 1700: // NUMERICOID
		return { detail::parse_double(value_str) };

	case 1114: // TIMESTAMPOID
	case 1184: // TIMESTAMPTZOID
	case 1082: // DATEOID
		return { datetime::parse(normalize_postgres_datetime(std::string(value_str))) };

	case 25:   // TEXTOID
	case 1043: // VARCHAROID
	case 1042: // BPCHAROID
	default:
		return { std::string(value_str) };
	}
}

// ============================================================================
// postgres_adapter implementation
// ============================================================================

postgres_adapter::postgres_adapter(const std::string& host, const std::string& user, const std::string& password,
								   const std::string& database, unsigned int port)
	: connection() {
	std::ostringstream conninfo;
	conninfo << "host=" << host << " port=" << port << " dbname=" << database << " user=" << user
			 << " password=" << password << " client_encoding=UTF8";

	db_ = PQconnectdb(conninfo.str().c_str());

	if (PQstatus(db_) != CONNECTION_OK) {
		std::string error{ "PostgreSQL connection error: " };
		error += PQerrorMessage(db_);
		PQfinish(db_);
		throw ex::activerecord(error);
	}
}

postgres_adapter::~postgres_adapter() {
	if (db_ != nullptr) {
		*status_ = detail::transaction_status::closed;
		PQfinish(db_);
		db_ = nullptr;
	}
}

std::unique_ptr<statement> postgres_adapter::query(const std::string& sql, const attribute_vector& values) {
	auto stmt{ std::make_unique<postgres_statement>(db_, status_) };
	stmt->execute(sql, values);
	return stmt;
}

void postgres_adapter::limit(std::string& sql, std::int64_t offset, std::int64_t limit) const {
	if (limit >= 0) {
		sql += " LIMIT " + std::to_string(limit);
	}
	if (offset >= 0) {
		sql += " OFFSET " + std::to_string(offset);
	}
}

std::string postgres_adapter::insert_returning_sql(std::string_view primary_key) const {
	return std::format(" RETURNING {}", escape(primary_key));
}

std::size_t postgres_adapter::insert_id() const {
	if (db_ == nullptr) {
		return 0;
	}

	pg_result_guard result_guard(PQexec(db_, "SELECT LASTVAL()"));
	PGresult* result{ result_guard.get() };

	if (result == nullptr) {
		return 0;
	}

	const ExecStatusType status{ PQresultStatus(result) };
	if (status != PGRES_TUPLES_OK || PQntuples(result) != 1 || PQnfields(result) != 1) {
		return 0;
	}

	const char* value = PQgetvalue(result, 0, 0);
	return (value != nullptr) ? static_cast<std::size_t>(std::strtoull(value, nullptr, 10)) : 0;
}

void postgres_adapter::begin_transaction() {
	const PGTransactionStatusType state{ PQtransactionStatus(db_) };
	if (state != PQTRANS_IDLE && state != PQTRANS_UNKNOWN) { // unknown: a lost connection, let BEGIN report it
		detail::throw_transaction_open();
	}
	query("BEGIN");
	count_transaction();
}

void postgres_adapter::commit() {
	// The server only warns here, which would make a second commit() after a failed one look like a success
	if (PQtransactionStatus(db_) == PQTRANS_IDLE) {
		throw ex::activerecord("PostgreSQL commit: no transaction is open");
	}
	const pg_result_guard result{ PQexec(db_, "COMMIT") };
	if (result.get() == nullptr || PQresultStatus(result.get()) != PGRES_COMMAND_OK) {
		throw ex::activerecord("PostgreSQL commit error: {}", PQerrorMessage(db_));
	}
	if (std::string_view{ PQcmdStatus(result.get()) } == "ROLLBACK") {
		throw ex::activerecord(
			"PostgreSQL commit: an earlier statement failed, so the server rolled back the transaction");
	}
}

void postgres_adapter::rollback() {
	query("ROLLBACK");
}

std::string postgres_adapter::escape(std::string_view str) const {
	if (str.size() >= 2 && str.front() == '"' && str.back() == '"') {
		return std::string(str);
	}
	std::string escaped;
	escaped.reserve(str.size() + 2);
	escaped += '"';
	for (const char c : str) {
		if (c == '"') {
			escaped += '"';
		}
		escaped += c;
	}
	escaped += '"';
	return escaped;
}

// ============================================================================
// DDL
// ============================================================================

std::string postgres_adapter::column_type_sql(const column_schema& column) const {
	switch (column.type) {
	case column_type::bigint:
	case column_type::datetime:
		return "BIGINT";
	case column_type::integer:
		return "INTEGER";
	case column_type::real:
		return "DOUBLE PRECISION";
	case column_type::decimal:
		return std::format("NUMERIC({},{})", column.precision, column.scale);
	case column_type::boolean:
		return "BOOLEAN";
	case column_type::string:
		return std::format("VARCHAR({})", column.length);
	case column_type::text:
		return "TEXT";
	}
	throw ex::activerecord("Column {}: invalid column type", column.name);
}

std::string postgres_adapter::primary_key_sql() const {
	return "BIGSERIAL PRIMARY KEY";
}

std::string postgres_adapter::literal_sql(const column_schema& column) const {
	return detail::numeric_literal_sql(column, "TRUE", "FALSE");
}

bool postgres_adapter::table_exists(std::string_view name) {
	return query("SELECT 1 FROM pg_catalog.pg_class c JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace "
				 "WHERE n.nspname = current_schema() AND c.relname = ? AND c.relkind IN ('r', 'p')",
				 { attribute{ name } })
		->fetch();
}

void postgres_adapter::check_table(const table_schema& schema) const {
	constexpr std::size_t max_varchar{ 10485760 };
	for (const column_schema& column : schema.columns) {
		if (column.type == column_type::string && column.length > max_varchar) {
			throw ex::activerecord("Table {}, column {}: PostgreSQL VARCHAR holds at most {} characters", schema.name,
								   column.name, max_varchar);
		}
	}
}

} // namespace ar
