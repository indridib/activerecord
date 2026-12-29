// ============================================================================
// sqlite_adapter.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Implementation of SQLite adapter
//

#include <activerecord/activerecord.h>
#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/schema.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <format>
#include <memory>
#include <new>
#include <sqlite3.h>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ar {

namespace {
bool contains_token_ci(std::string_view text, std::string_view token) {
	if (text.empty() || token.empty() || token.size() > text.size()) {
		return false;
	}
	for (std::size_t i = 0; i + token.size() <= text.size(); ++i) {
		std::size_t j{ 0 };
		for (; j < token.size(); ++j) {
			const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i + j])));
			const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(token[j])));
			if (a != b) {
				break;
			}
		}
		if (j == token.size()) {
			return true;
		}
	}
	return false;
}

bool looks_like_datetime_column(sqlite3_stmt* stmt, int column_index) {
	const char* decl_type = sqlite3_column_decltype(stmt, column_index);
	if (decl_type != nullptr) {
		const std::string_view dt{ decl_type };
		if (contains_token_ci(dt, "date") || contains_token_ci(dt, "time")) {
			return true;
		}
	}

	const char* column_name = sqlite3_column_name(stmt, column_index);
	if (column_name == nullptr) {
		return false;
	}

	const std::string name{ column_name };
	return name.ends_with("_at") || name.ends_with("_date") || name.ends_with("_time");
}

std::string normalize_sqlite_datetime(std::string value) {
	for (char& c : value) {
		if (c == 'T') {
			c = ' ';
		}
	}

	const std::size_t space_pos{ value.find(' ') };
	if (space_pos != std::string::npos) {
		const std::size_t tz_pos{ value.find_first_of("Zz+-", space_pos + 1) };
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
// sqlite_statement implementation
// ============================================================================

static_assert(SQLITE_OK == 0, "sqlite_statement::step_result_ default assumes SQLITE_OK == 0");

sqlite_statement::sqlite_statement(sqlite3* db, std::shared_ptr<detail::transaction_status> status)
	: statement(), db_(db), status_(std::move(status)) {}

sqlite_statement::~sqlite_statement() {
	if (stmt_ != nullptr) {
		sqlite3_finalize(stmt_);
		stmt_ = nullptr;
	}
}

void sqlite_statement::execute(const std::string& command, const attribute_vector& values) {
	detail::require_usable(status_);
	sqlite3_finalize(stmt_);
	stmt_ = nullptr;
	step_result_ = SQLITE_OK;
	used_first_result_ = false;
	error_.clear();
	columns_.clear();
	rows_.clear();
	next_row_ = 0;
	copy_failed_ = false;
	affected_rows_ = 0;

	int rc{ sqlite3_prepare_v2(db_, command.c_str(), static_cast<int>(command.length()), &stmt_, nullptr) };
	if (rc != SQLITE_OK) {
		std::string error{ "SQLite prepare error: " };
		error += sqlite3_errmsg(db_);
		throw ex::activerecord(error);
	}

	for (size_t i = 0; i < values.size(); ++i) {
		int param_index{ static_cast<int>(i + 1) };
		const attribute& param = values[i];

		switch (param.type()) {
		case type_null:
			rc = sqlite3_bind_null(stmt_, param_index);
			break;

		case type_string:
			rc = sqlite3_bind_text(stmt_, param_index, param.as_string().c_str(), -1, SQLITE_TRANSIENT);
			break;

		case type_integer:
			rc = sqlite3_bind_int64(stmt_, param_index, param.as_integer());
			break;

		case type_decimal:
			rc = sqlite3_bind_double(stmt_, param_index, param.as_real());
			break;

		case type_bool:
			rc = sqlite3_bind_int(stmt_, param_index, param.as_bool() ? 1 : 0);
			break;

		case type_date:
			// Store datetime as Unix timestamp (INTEGER)
			rc = sqlite3_bind_int64(stmt_, param_index, param.as_date().timestamp());
			break;

		default:
			rc = sqlite3_bind_null(stmt_, param_index);
			break;
		}

		if (rc != SQLITE_OK) {
			std::string error{ "SQLite bind error: " };
			error += sqlite3_errmsg(db_);
			throw ex::activerecord(error);
		}
	}

	// Execute the statement immediately (first step)
	// This ensures DDL/DML statements execute, and SELECT statements get their first row
	step("SQLite execute error: ");
	if (sqlite3_stmt_readonly(stmt_) == 0) {
		keep_rows();
		affected_rows_ = static_cast<std::size_t>(sqlite3_changes(db_));
	}
}

// Outside a transaction SQLite commits at the last step, so an error there means that nothing was stored. A failed
// copy must not end the loop early: the write would still complete, without anybody checking the last step.
void sqlite_statement::keep_rows() {
	while (step_result_ == SQLITE_ROW) {
		if (!copy_failed_) {
			try {
				const int count{ sqlite3_column_count(stmt_) };
				std::vector<cell> row;
				for (int i{ 0 }; i < count; ++i) {
					if (rows_.empty()) {
						const char* name{ sqlite3_column_name(stmt_, i) };
						if (name == nullptr) {
							throw std::bad_alloc{};
						}
						columns_.emplace_back(name, looks_like_datetime_column(stmt_, i));
					}
					row.push_back(read_cell(stmt_, i));
				}
				rows_.push_back(std::move(row));
			} catch (...) {
				copy_failed_ = true;
				rows_.clear();
			}
		}
		step("SQLite execute error: ");
	}
}

void sqlite_statement::step(std::string_view context) {
	// SQLite keeps a closed connection alive until its last statement is finalized
	if (!detail::is_closed(status_)) {
		detail::require_usable(status_);
	}
	const bool in_transaction{ sqlite3_get_autocommit(db_) == 0 };
	step_result_ = sqlite3_step(stmt_);
	if (step_result_ == SQLITE_ROW || step_result_ == SQLITE_DONE) {
		return;
	}
	rows_.clear();
	error_ = std::string{ context } + sqlite3_errmsg(db_);
	if (in_transaction && sqlite3_get_autocommit(db_) != 0 && status_ != nullptr) {
		*status_ = detail::transaction_status::rolled_back;
	}
	throw ex::activerecord(error_);
}

void sqlite_statement::require_result() const {
	if (step_result_ != SQLITE_OK && step_result_ != SQLITE_ROW && step_result_ != SQLITE_DONE) {
		throw ex::activerecord(error_);
	}
	if (copy_failed_) {
		throw ex::activerecord("The SQLite statement ran, but the rows it returned could not be read");
	}
}

bool sqlite_statement::fetch() {
	if (!rows_.empty()) {
		next_row_ = std::min(next_row_ + 1, rows_.size() + 1);
		return next_row_ <= rows_.size();
	}
	// Only a row can be followed by another step: after the end, sqlite3_step() would run the statement again
	if (used_first_result_ && step_result_ == SQLITE_ROW) {
		step("SQLite fetch error: ");
	}
	used_first_result_ = true;
	require_result();
	return step_result_ == SQLITE_ROW;
}

void sqlite_statement::get_attributes(attribute_map& attributes) {
	if (!rows_.empty()) {
		if (next_row_ == 0 || next_row_ > rows_.size()) {
			return;
		}
		const std::vector<cell>& row{ rows_[next_row_ - 1] };
		for (std::size_t i{ 0 }; i < row.size(); ++i) {
			attributes.emplace(columns_[i].name, field_as_attribute(row[i], columns_[i].is_datetime));
		}
		return;
	}
	if (step_result_ != SQLITE_ROW) {
		return;
	}

	const int column_count{ sqlite3_column_count(stmt_) };
	for (int i{ 0 }; i < column_count; ++i) {
		const char* column_name{ sqlite3_column_name(stmt_, i) };
		if (column_name != nullptr) {
			attributes.emplace(column_name,
							   field_as_attribute(read_cell(stmt_, i), looks_like_datetime_column(stmt_, i)));
		}
	}
}

sqlite_statement::cell sqlite_statement::read_cell(sqlite3_stmt* stmt, int column_index) {
	switch (sqlite3_column_type(stmt, column_index)) {
	case SQLITE_INTEGER:
		return std::int64_t{ sqlite3_column_int64(stmt, column_index) };
	case SQLITE_FLOAT:
		return sqlite3_column_double(stmt, column_index);
	case SQLITE_TEXT: {
		const unsigned char* text{ sqlite3_column_text(stmt, column_index) };
		if (text == nullptr) {
			throw std::bad_alloc{};
		}
		return std::string(reinterpret_cast<const char*>(text),
						   static_cast<std::size_t>(sqlite3_column_bytes(stmt, column_index)));
	}
	case SQLITE_BLOB:
		return blob{};
	default:
		return std::monostate{};
	}
}

attribute sqlite_statement::field_as_attribute(const cell& value, bool is_datetime) {
	if (const auto* integer = std::get_if<std::int64_t>(&value)) {
		return is_datetime ? attribute{ datetime{ static_cast<std::time_t>(*integer) } } : attribute{ *integer };
	}
	if (const auto* real = std::get_if<double>(&value)) {
		return { *real };
	}
	if (const auto* stored = std::get_if<std::string>(&value)) {
		const std::string text{ stored->c_str() }; // up to a NUL byte, which is also where binding stops
		return is_datetime && !text.empty() ? attribute{ datetime::parse(normalize_sqlite_datetime(text)) }
											: attribute{ text };
	}
	return {};
}

attribute sqlite_statement::returned_key() {
	require_result();
	if (rows_.size() != 1 || rows_.front().size() != 1) {
		throw ex::activerecord("SQLite did not return exactly one key. A trigger may have ignored the row");
	}
	const cell& key{ rows_.front().front() };
	if (const auto* integer = std::get_if<std::int64_t>(&key)) {
		if (*integer == -1) {
			throw ex::activerecord("SQLite returned the key -1, which a virtual table reports for every row");
		}
		return { *integer };
	}
	if (const auto* real = std::get_if<double>(&key)) {
		return { *real };
	}
	if (const auto* text = std::get_if<std::string>(&key); text != nullptr && !text->contains('\0')) {
		return { *text };
	}
	throw ex::activerecord(
		"SQLite returned a key that is NULL, a BLOB or text with a NUL byte. A key that SQLite fills "
		"in must be declared INTEGER PRIMARY KEY");
}

// ============================================================================
// sqlite_adapter implementation
// ============================================================================

sqlite_adapter::sqlite_adapter(const std::string& db_path, const std::string&, const std::string&) : connection() {
	int rc{ sqlite3_open(db_path.c_str(), &db_) };
	if (rc != SQLITE_OK) {
		std::string error{ "SQLite connection error: " };
		if (db_ != nullptr) {
			error += sqlite3_errmsg(db_);
			sqlite3_close(db_);
		} else {
			error += "Failed to allocate database handle";
		}
		db_ = nullptr;
		throw ex::activerecord(error);
	}
}

sqlite_adapter::~sqlite_adapter() {
	if (db_ != nullptr) {
		*status_ = detail::transaction_status::closed;
		sqlite3_close_v2(db_); // v2 waits for statements to finalize
		db_ = nullptr;
	}
}

std::unique_ptr<statement> sqlite_adapter::query(const std::string& sql, const attribute_vector& values) {
	auto stmt{ std::make_unique<sqlite_statement>(db_, status_) };
	stmt->execute(sql, values);
	return stmt;
}

void sqlite_adapter::limit(std::string& sql, std::int64_t offset, std::int64_t limit) const {
	if (limit >= 0) {
		sql += " LIMIT " + std::to_string(limit);
	} else if (offset >= 0) {
		sql += " LIMIT -1"; // SQLite needs LIMIT before OFFSET; negative means no limit
	}
	if (offset >= 0) {
		sql += " OFFSET " + std::to_string(offset);
	}
}

std::string sqlite_adapter::insert_returning_sql(std::string_view primary_key) const {
	return std::format(" RETURNING {}", escape(primary_key));
}

std::size_t sqlite_adapter::insert_id() const {
	if (db_ == nullptr) {
		return 0;
	}
	return static_cast<std::size_t>(sqlite3_last_insert_rowid(db_));
}

void sqlite_adapter::begin_transaction() {
	detail::require_usable(status_);
	if (sqlite3_get_autocommit(db_) == 0) {
		detail::throw_transaction_open();
	}
	query("BEGIN TRANSACTION");
	count_transaction();
}

void sqlite_adapter::commit() {
	query("COMMIT");
}

void sqlite_adapter::rollback() {
	const bool already_ended{ *status_ == detail::transaction_status::rolled_back && sqlite3_get_autocommit(db_) != 0 };
	if (!already_ended) {
		sqlite_statement{ db_ }.execute("ROLLBACK", {}); // query() refuses while the connection is blocked
	}
	*status_ = detail::transaction_status::usable;
}

// ============================================================================
// DDL
// ============================================================================

std::string sqlite_adapter::column_type_sql(const column_schema& column) const {
	switch (column.type) {
	case column_type::bigint:
	case column_type::integer:
	case column_type::datetime:
		return "INTEGER";
	case column_type::real:
		return "REAL";
	case column_type::decimal:
		return std::format("NUMERIC({},{})", column.precision, column.scale);
	case column_type::boolean:
		return "BOOLEAN";
	case column_type::string:
	case column_type::text:
		return "TEXT";
	}
	throw ex::activerecord("Column {}: invalid column type", column.name);
}

std::string sqlite_adapter::primary_key_sql() const {
	return "INTEGER PRIMARY KEY AUTOINCREMENT";
}

std::string sqlite_adapter::literal_sql(const column_schema& column) const {
	return detail::numeric_literal_sql(column, "1", "0");
}

bool sqlite_adapter::table_exists(std::string_view name) {
	return query("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?", { attribute{ name } })->fetch();
}

bool sqlite_adapter::enforces_foreign_keys() {
	auto stmt{ query("PRAGMA foreign_keys") };
	attribute_map row;
	if (!stmt->fetch()) {
		return false;
	}
	stmt->get_attributes(row);
	return !row.empty() && row.begin()->second.as_numeric() != 0;
}

void sqlite_adapter::foreign_keys(bool on) {
	query(on ? "PRAGMA foreign_keys = ON" : "PRAGMA foreign_keys = OFF");
	if (enforces_foreign_keys() != on) {
		throw ex::config("SQLite: PRAGMA foreign_keys could not be changed (inside a transaction?)");
	}
}

} // namespace ar
