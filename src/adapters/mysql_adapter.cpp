// ============================================================================
// mysql_adapter.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Implementation of MySQL adapter
//

#include "parse_number.h"

#include <activerecord/activerecord.h>
#include <activerecord/adapters/mysql_adapter.h>
#include <activerecord/schema.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <mysql/mysql.h>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace ar {

namespace {
std::string normalize_mysql_datetime(std::string value) {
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
	}

	const std::size_t frac_pos{ value.find('.') };
	if (frac_pos != std::string::npos) {
		value.erase(frac_pos);
	}

	return value;
}
} // namespace

// ============================================================================
// mysql_statement implementation
// ============================================================================

// ER_LOCK_DEADLOCK: the server has rolled back the whole transaction
static constexpr unsigned int deadlock_error{ 1213 };

// The flag is updated by successful commands only, so it is still set right after a deadlock
static bool transaction_open(const MYSQL* db) {
	return (db->server_status & SERVER_STATUS_IN_TRANS) != 0;
}

mysql_statement::mysql_statement(MYSQL* db, std::shared_ptr<detail::transaction_status> status)
	: statement(), db_(db), status_(std::move(status)) {}

mysql_statement::~mysql_statement() {
	reset();
}

void mysql_statement::reset() noexcept {
	if (metadata_ != nullptr) {
		mysql_free_result(metadata_);
		metadata_ = nullptr;
	}
	if (stmt_ != nullptr) {
		mysql_stmt_close(stmt_);
		stmt_ = nullptr;
	}
	result_binds_.clear();
	lengths_.clear();
	buffers_.clear();
	num_fields_ = 0;
	has_result_ = false;
	affected_rows_ = 0;
}

void mysql_statement::execute(const std::string& command, const attribute_vector& values) {
	detail::require_usable(status_);
	reset();
	try {
		run(command, values);
	} catch (...) {
		reset(); // an unread result would block the connection for as long as this statement is kept
		throw;
	}
}

void mysql_statement::run(const std::string& command, const attribute_vector& values) {
	const bool in_transaction{ transaction_open(db_) };
	const auto fail{ [&](std::string_view context) {
		const std::string error{ std::string{ context } + mysql_stmt_error(stmt_) };
		if (in_transaction && mysql_stmt_errno(stmt_) == deadlock_error && status_ != nullptr) {
			*status_ = detail::transaction_status::rolled_back;
		}
		throw ex::activerecord(error);
	} };

	stmt_ = mysql_stmt_init(db_);
	if (stmt_ == nullptr) {
		throw ex::activerecord("MySQL: Failed to initialize statement");
	}

	if (mysql_stmt_prepare(stmt_, command.c_str(), static_cast<unsigned long>(command.length())) != 0) {
		fail("MySQL prepare error: ");
	}

	if (!values.empty()) {
		std::vector<MYSQL_BIND> param_binds(values.size());
		std::memset(param_binds.data(), 0, sizeof(MYSQL_BIND) * values.size());
		std::vector<unsigned long> string_lengths(values.size(), 0U);
		// Each flag wrapped in a struct: MYSQL_BIND::is_null needs a real address per flag,
		// which std::vector<bool> cannot provide
		using mysql_null_flag = std::remove_pointer_t<decltype(MYSQL_BIND{}.is_null)>;
		struct null_flag {
			mysql_null_flag value{};
		};
		std::vector<null_flag> is_null(values.size());

		// CRITICAL: Reserve capacity to prevent reallocation. We store pointers to elements
		// of these vectors in param_binds, so the vectors must not reallocate during the loop.
		// Reserving values.size() guarantees no reallocation even if all values are of one type.
		std::vector<long long> int_values;
		std::vector<double> double_values;
		std::vector<std::string> string_values;
		int_values.reserve(values.size());
		double_values.reserve(values.size());
		string_values.reserve(values.size());

		for (size_t i = 0; i < values.size(); ++i) {
			const attribute& param = values[i];

			switch (param.type()) {
			case type_null:
				param_binds[i].buffer_type = MYSQL_TYPE_NULL;
				is_null[i].value = true;
				param_binds[i].is_null = &is_null[i].value;
				break;

			case type_string:
				string_values.emplace_back(param.as_string());
				param_binds[i].buffer_type = MYSQL_TYPE_STRING;
				param_binds[i].buffer = const_cast<char*>(string_values.back().c_str());
				string_lengths[i] = static_cast<unsigned long>(string_values.back().size());
				param_binds[i].buffer_length = string_lengths[i];
				param_binds[i].length = &string_lengths[i];
				break;

			case type_integer:
				int_values.emplace_back(static_cast<long long>(param.as_integer()));
				param_binds[i].buffer_type = MYSQL_TYPE_LONGLONG;
				param_binds[i].buffer = &int_values.back();
				break;

			case type_date:
				int_values.emplace_back(static_cast<long long>(param.as_date().timestamp()));
				param_binds[i].buffer_type = MYSQL_TYPE_LONGLONG;
				param_binds[i].buffer = &int_values.back();
				break;

			case type_decimal:
				double_values.emplace_back(param.as_real());
				param_binds[i].buffer_type = MYSQL_TYPE_DOUBLE;
				param_binds[i].buffer = &double_values.back();
				break;

			case type_bool:
				int_values.emplace_back(param.as_bool() ? 1LL : 0LL);
				param_binds[i].buffer_type = MYSQL_TYPE_TINY;
				param_binds[i].buffer = &int_values.back();
				break;

			default:
				param_binds[i].buffer_type = MYSQL_TYPE_NULL;
				is_null[i].value = true;
				param_binds[i].is_null = &is_null[i].value;
				break;
			}
		}

		if (mysql_stmt_bind_param(stmt_, param_binds.data())) {
			std::string error{ "MySQL bind error: " };
			error += mysql_stmt_error(stmt_);
			throw ex::activerecord(error);
		}

		// Execute while bound parameter storage is still alive.
		if (mysql_stmt_execute(stmt_) != 0) {
			fail("MySQL execute error: ");
		}
	} else {
		if (mysql_stmt_execute(stmt_) != 0) {
			fail("MySQL execute error: ");
		}
	}

	// Prepare result bindings if this is a SELECT query
	metadata_ = mysql_stmt_result_metadata(stmt_);
	// mysql_stmt_affected_rows() returns (uint64_t)-1 on error or for a SELECT
	const std::uint64_t rows{ mysql_stmt_affected_rows(stmt_) };
	affected_rows_ = (rows == std::numeric_limits<std::uint64_t>::max()) ? 0 : static_cast<std::size_t>(rows);
	if (metadata_ != nullptr) {
		num_fields_ = mysql_num_fields(metadata_);

		// Ask server to compute max_length for each column so we can size buffers better.
		bool update_max_length{ true }; // MySQL 8 replaced my_bool with bool
		mysql_stmt_attr_set(stmt_, STMT_ATTR_UPDATE_MAX_LENGTH, &update_max_length);

		result_binds_.resize(num_fields_);
		lengths_.resize(num_fields_, 0UL);
		buffers_.resize(num_fields_);
		std::memset(result_binds_.data(), 0, sizeof(MYSQL_BIND) * num_fields_);

		if (mysql_stmt_store_result(stmt_) != 0) {
			fail("MySQL store result error: ");
		}

		MYSQL_FIELD* fields = mysql_fetch_fields(metadata_);
		if (fields == nullptr) {
			throw ex::activerecord("MySQL: Failed to fetch field metadata");
		}

		for (unsigned int i = 0; i < num_fields_; ++i) {
			result_binds_[i].buffer_type = MYSQL_TYPE_STRING;
			const unsigned long preferred = fields[i].max_length;
			const unsigned long buffer_size = std::max(preferred + 1UL, 256UL);

			buffers_[i].data.resize(buffer_size, '\0');

			result_binds_[i].buffer_length = buffer_size;
			result_binds_[i].buffer = buffers_[i].data.data();
			result_binds_[i].length = &lengths_[i];
			result_binds_[i].is_null = buffers_[i].is_null.get();
		}

		if (mysql_stmt_bind_result(stmt_, result_binds_.data())) {
			std::string error{ "MySQL bind result error: " };
			error += mysql_stmt_error(stmt_);
			throw ex::activerecord(error);
		}
		has_result_ = true;
	}
}

bool mysql_statement::fetch() {
	if (!has_result_) {
		return false;
	}

	int result{ mysql_stmt_fetch(stmt_) };

	if (result == 0) {
		return true; // Row fetched successfully
	} else if (result == MYSQL_NO_DATA) {
		return false; // No more rows
	} else if (result == MYSQL_DATA_TRUNCATED) {
		// Resize and fetch full column values for truncated fields.
		for (unsigned int i = 0; i < num_fields_; ++i) {
			if (lengths_[i] <= result_binds_[i].buffer_length) {
				continue;
			}

			unsigned long full_length = lengths_[i];
			buffers_[i].data.resize(full_length + 1, '\0');

			MYSQL_BIND fetch_bind{};
			fetch_bind.buffer_type = MYSQL_TYPE_STRING;
			fetch_bind.buffer = buffers_[i].data.data();
			fetch_bind.buffer_length = full_length + 1;
			fetch_bind.length = &full_length;
			fetch_bind.is_null = buffers_[i].is_null.get();

			if (mysql_stmt_fetch_column(stmt_, &fetch_bind, i, 0) != 0) {
				std::string error{ "MySQL fetch column error: " };
				error += mysql_stmt_error(stmt_);
				throw ex::activerecord(error);
			}

			// Update bind info (buffer pointer already points to the resized vector)
			result_binds_[i].buffer_length = full_length + 1;
			lengths_[i] = full_length;
		}
		return true;
	} else {
		std::string error{ "MySQL fetch error: " };
		error += mysql_stmt_error(stmt_);
		throw ex::activerecord(error);
	}
}

void mysql_statement::get_attributes(attribute_map& attributes) {
	if (!has_result_ || metadata_ == nullptr) {
		return;
	}

	MYSQL_FIELD* fields = mysql_fetch_fields(metadata_);
	if (fields == nullptr) {
		throw ex::activerecord("MySQL: Failed to fetch field metadata");
	}

	for (unsigned int i = 0; i < num_fields_; ++i) {
		std::string column_name{ fields[i].name };
		attributes.emplace(column_name, field_as_attribute(metadata_, result_binds_.data(), lengths_.data(), i));
	}
}

attribute mysql_statement::field_as_attribute(MYSQL_RES* metadata, MYSQL_BIND* binds, unsigned long* lengths,
											  unsigned int column_index) {
	MYSQL_FIELD* fields = mysql_fetch_fields(metadata);
	MYSQL_FIELD& field = fields[column_index];

	if (binds[column_index].is_null != nullptr && *binds[column_index].is_null) {
		return {};
	}

	const char* raw_value = static_cast<const char*>(binds[column_index].buffer);
	const std::string value = (raw_value != nullptr && lengths[column_index] > 0)
								  ? std::string(raw_value, lengths[column_index])
								  : std::string{};

	switch (field.type) {
	case MYSQL_TYPE_TINY:
	case MYSQL_TYPE_SHORT:
	case MYSQL_TYPE_LONG:
	case MYSQL_TYPE_LONGLONG:
	case MYSQL_TYPE_INT24:
		return value.empty() ? attribute() : attribute(static_cast<int64_t>(std::stoll(value)));

	case MYSQL_TYPE_FLOAT:
	case MYSQL_TYPE_DOUBLE:
	case MYSQL_TYPE_DECIMAL:
	case MYSQL_TYPE_NEWDECIMAL:
		return value.empty() ? attribute() : attribute(detail::parse_double(value));

	case MYSQL_TYPE_TIMESTAMP:
	case MYSQL_TYPE_DATETIME:
	case MYSQL_TYPE_DATE:
		return value.empty() ? attribute() : attribute(datetime::parse(normalize_mysql_datetime(value)));

	case MYSQL_TYPE_TIME: // a time of day or a duration, not a point in time: kept as text, as in PHP ActiveRecord
	case MYSQL_TYPE_STRING:
	case MYSQL_TYPE_VAR_STRING:
	case MYSQL_TYPE_VARCHAR:
	case MYSQL_TYPE_BLOB:
	case MYSQL_TYPE_TINY_BLOB:
	case MYSQL_TYPE_MEDIUM_BLOB:
	case MYSQL_TYPE_LONG_BLOB:
	default:
		return { value };
	}
}

// ============================================================================
// mysql_adapter implementation
// ============================================================================

mysql_adapter::mysql_adapter(const std::string& host, const std::string& user, const std::string& password,
							 const std::string& database, unsigned int port)
	: connection() {
	db_ = mysql_init(nullptr);
	if (db_ == nullptr) {
		throw ex::activerecord("MySQL: Failed to initialize");
	}

	if (mysql_real_connect(db_, host.c_str(), user.c_str(), password.c_str(), database.c_str(), port, nullptr, 0) ==
		nullptr) {
		std::string error{ "MySQL connection error: " };
		error += mysql_error(db_);
		mysql_close(db_);
		throw ex::activerecord(error);
	}

	mysql_set_character_set(db_, "utf8mb4");
}

mysql_adapter::~mysql_adapter() {
	if (db_ != nullptr) {
		mysql_close(db_);
		db_ = nullptr;
	}
}

std::unique_ptr<statement> mysql_adapter::query(const std::string& sql, const attribute_vector& values) {
	auto stmt{ std::make_unique<mysql_statement>(db_, status_) };
	stmt->execute(sql, values);
	return stmt;
}

void mysql_adapter::limit(std::string& sql, std::int64_t offset, std::int64_t limit) const {
	if (limit >= 0) {
		sql += " LIMIT " + std::to_string(limit);
	} else if (offset >= 0) {
		sql += " LIMIT 18446744073709551615"; // MySQL has no OFFSET without LIMIT; this is its documented "no limit"
	}
	if (offset >= 0) {
		sql += " OFFSET " + std::to_string(offset);
	}
}

std::size_t mysql_adapter::insert_id() const {
	if (db_ == nullptr) {
		return 0;
	}
	return static_cast<std::size_t>(mysql_insert_id(db_));
}

// Transaction control is not supported by the prepared-statement protocol that query() uses
static void run_text_query(MYSQL* db, std::string_view sql) {
	if (mysql_real_query(db, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
		throw ex::activerecord("MySQL {}: {}", sql, mysql_error(db));
	}
}

void mysql_adapter::begin_transaction() {
	detail::require_usable(status_);
	if (transaction_open(db_)) {
		detail::throw_transaction_open();
	}
	run_text_query(db_, "START TRANSACTION");
	count_transaction();
}

void mysql_adapter::commit() {
	detail::require_usable(status_);
	run_text_query(db_, "COMMIT");
}

void mysql_adapter::rollback() {
	run_text_query(db_, "ROLLBACK");
	*status_ = detail::transaction_status::usable;
}

std::string mysql_adapter::escape(std::string_view str) const {
	return connection::quote_name(str);
}

std::string mysql_adapter::default_values_insert_clause() const {
	return "() VALUES ()";
}

// ============================================================================
// DDL
// ============================================================================

std::string mysql_adapter::column_type_sql(const column_schema& column) const {
	switch (column.type) {
	case column_type::bigint:
	case column_type::datetime:
		return "BIGINT";
	case column_type::integer:
		return "INT";
	case column_type::real:
		return "DOUBLE";
	case column_type::decimal:
		return std::format("DECIMAL({},{})", column.precision, column.scale);
	case column_type::boolean:
		return "BOOLEAN";
	case column_type::string:
		return std::format("VARCHAR({})", column.length);
	case column_type::text:
		return "TEXT";
	}
	throw ex::activerecord("Column {}: invalid column type", column.name);
}

std::string mysql_adapter::primary_key_sql() const {
	return "BIGINT AUTO_INCREMENT PRIMARY KEY";
}

std::string mysql_adapter::literal_sql(const column_schema& column) const {
	return detail::numeric_literal_sql(column, "1", "0");
}

bool mysql_adapter::table_exists(std::string_view name) {
	return query("SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = ? AND "
				 "table_type = 'BASE TABLE'",
				 { attribute{ name } })
		->fetch();
}

bool mysql_adapter::enforces_foreign_keys() {
	auto stmt{ query("SELECT @@foreign_key_checks") };
	attribute_map row;
	if (!stmt->fetch()) {
		return false;
	}
	stmt->get_attributes(row);
	return !row.empty() && row.begin()->second.as_numeric() != 0;
}

// Limits for MySQL 8 defaults (utf8mb4, ROW_FORMAT=DYNAMIC, 16 KB pages); see docs/adapters.md
void mysql_adapter::check_table(const table_schema& schema) const {
	constexpr std::size_t max_varchar{ 16383 };		  // 65535 bytes / 4 bytes per utf8mb4 character
	constexpr std::size_t max_indexed_varchar{ 768 }; // 3072-byte index key / 4
	constexpr int max_scale{ 30 };
	constexpr std::uint64_t max_row_bytes{ 65535 };

	std::uint64_t row_bytes{ 0 };
	std::uint64_t nullable{ 0 };
	for (const column_schema& column : schema.columns) {
		const bool keyed{ column.name != schema.primary_key && (column.index || column.unique) };
		if (column.type == column_type::string && column.length > max_varchar) {
			throw ex::activerecord("Table {}, column {}: MySQL VARCHAR holds at most {} characters", schema.name,
								   column.name, max_varchar);
		}
		if (column.type == column_type::decimal && column.scale > max_scale) {
			throw ex::activerecord("Table {}, column {}: MySQL DECIMAL scale is at most {}", schema.name, column.name,
								   max_scale);
		}
		if (keyed && column.type == column_type::text) {
			throw ex::activerecord("Table {}, column {}: MySQL cannot index or make unique a TEXT column", schema.name,
								   column.name);
		}
		if (keyed && column.type == column_type::string && column.length > max_indexed_varchar) {
			throw ex::activerecord("Table {}, column {}: MySQL indexes VARCHAR of at most {} characters", schema.name,
								   column.name, max_indexed_varchar);
		}

		switch (column.type) {
		case column_type::bigint:
		case column_type::datetime:
		case column_type::real:
			row_bytes += 8;
			break;
		case column_type::integer:
			row_bytes += 4;
			break;
		case column_type::boolean:
			row_bytes += 1;
			break;
		case column_type::decimal:
			row_bytes += detail::mysql_decimal_bytes(column.precision, column.scale);
			break;
		case column_type::string: {
			const std::uint64_t bytes{ std::uint64_t{ column.length } * 4 };
			row_bytes += bytes + (bytes <= 255 ? 1 : 2);
			break;
		}
		case column_type::text:
			row_bytes += 12; // conservative: TEXT counts 9 to 12 bytes toward the row size
			break;
		}
		if (column.nullable) {
			++nullable;
		}
		if (row_bytes > max_row_bytes) {
			break; // already too large; stop before the sum can grow further
		}
	}
	row_bytes += (nullable + 7) / 8;
	if (row_bytes > max_row_bytes) {
		throw ex::activerecord("Table {}: MySQL rows hold at most {} bytes; this table needs at least {}", schema.name,
							   max_row_bytes, row_bytes);
	}
}

} // namespace ar
