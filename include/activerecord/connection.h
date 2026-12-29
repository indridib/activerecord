// ============================================================================
// connection.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Base classes for database adapters: connection and statement
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/attribute.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ar {

// Defined in schema.h / typed_model.h; declared here for the DDL functions below
struct table_schema;
struct column_schema;
enum class column_type : std::uint8_t;
enum class fk_action : std::uint8_t;
class transaction;

namespace detail {
/** State a built-in adapter shares with its statements. */
enum class transaction_status : std::uint8_t {
	usable,
	rolled_back,  // the server rolled back the open transaction
	reset_failed, // SQL Server: the transaction ended, but autocommit could not be turned on again
	closed		  // the adapter was destroyed, whether or not its rollback and disconnect succeeded
};

/** Whether the adapter behind this status was destroyed. A null status counts as open. */
inline bool is_closed(const std::shared_ptr<transaction_status>& status) noexcept {
	return status != nullptr && *status == transaction_status::closed;
}

/** Throws ex::activerecord unless the connection is usable. A null status never blocks. */
inline void require_usable(const std::shared_ptr<transaction_status>& status) {
	if (status == nullptr || *status == transaction_status::usable) {
		return;
	}
	if (*status == transaction_status::rolled_back) {
		throw ex::activerecord("The server rolled back this transaction; call rollback() before using the connection");
	}
	if (*status == transaction_status::closed) {
		throw ex::activerecord("The connection of this statement is closed");
	}
	throw ex::activerecord("The connection could not leave transaction mode. The finished transaction must not be "
						   "repeated; call rollback() or discard the connection");
}

[[noreturn]] inline void throw_transaction_open() {
	throw ex::activerecord("A transaction is already open on this connection; transactions cannot be nested");
}
} // namespace detail

/**
 * a general db statement class
 */
class statement {
  public:
	statement() = default;
	virtual ~statement() = default;
	virtual void execute(const std::string& cmd, const attribute_vector& values) = 0;
	virtual bool fetch() { return false; }
	virtual std::size_t affected_rows() const noexcept { return 0; }

	virtual void get_attributes(attribute_map&) {}

	/**
	 * The key returned by an INSERT with connection::insert_returning_sql(). Throws unless there is exactly one,
	 * in a form that can be sent back without loss. A statement that wraps another one must forward this.
	 */
	virtual attribute returned_key() { throw ex::activerecord("This adapter does not return keys from an INSERT"); }
};

/**
 * a base class for database connection adapters.
 */
class connection {

  public:
	struct connection_url_info {
		std::string protocol{};
		std::optional<std::string> host{};
		std::optional<int> port{};
		std::optional<std::string> database{};
		std::optional<std::string> user{};
		std::optional<std::string> password{};
		std::optional<std::string> socket{};
		std::optional<std::string> file{};
		std::optional<std::string> charset{};
		bool foreign_keys{ false }; // ?foreign_keys=on: enforce foreign keys (SQLite)
		std::map<std::string, std::string> query{};
	};

	/**
	 * The quote character used for quoting column and field names.
	 */
	static constexpr char QUOTE_CHARACTER{ '`' };

	connection() = default;

	virtual ~connection() = default;

	/**
	 * Use this for any adapters that can take connection info in the form below
	 * to set the adapter's connection info.
	 *
	 * <code>
	 * protocol://username:password@host[:port]/dbname
	 * protocol://urlencoded%20username:urlencoded%20password@host[:port]/dbname?decode=true
	 * protocol://username:password@unix(/some/file/path)/dbname
	 * </code>
	 *
	 * SQLite has a special syntax, as it does not need a database name or user authentication:
	 *
	 * <code>
	 * sqlite://file.db
	 * sqlite://../relative/path/to/file.db
	 * sqlite://unix(/absolute/path/to/file.db)
	 * sqlite://windows(c%2A/absolute/path/to/file.db)
	 * </code>
	 *
	 * @param string connection_url A connection URL
	 * @return object the parsed URL as an object.
	 */
	static connection_url_info parse_connection_url(std::string_view connection_url) {
		if (connection_url.empty()) {
			throw ex::config("Connection URL cannot be empty");
		}

		const auto sep_pos{ connection_url.find("://") };
		if (sep_pos == std::string_view::npos || sep_pos == 0) {
			throw ex::config("Invalid connection URL \"{}\": missing protocol", connection_url);
		}

		connection_url_info info{};
		info.protocol = std::string(connection_url.substr(0, sep_pos));

		std::string_view rest = connection_url.substr(sep_pos + 3);
		const auto query_pos{ rest.find('?') };
		std::string_view authority_and_path = (query_pos == std::string_view::npos) ? rest : rest.substr(0, query_pos);
		std::string_view query_str =
			(query_pos == std::string_view::npos) ? std::string_view{} : rest.substr(query_pos + 1);

		info.query = parse_query_params(query_str);
		const bool should_decode{ query_true(info.query, "decode") };
		if (auto iter = info.query.find("charset"); iter != info.query.end()) {
			info.charset = iter->second;
		}
		info.foreign_keys = query_true(info.query, "foreign_keys");

		if (info.protocol == "sqlite") {
			parse_sqlite_connection(authority_and_path, info);
			return info;
		}

		parse_standard_connection(authority_and_path, should_decode, info);
		return info;
	}


	/**
	 * Retrieve the insert id of the last model saved.
	 *
	 * @param string sequence Optional name of a sequence to use
	 * @return size_t
	 */
	virtual std::size_t insert_id() const = 0;

	/**
	 * Execute a raw SQL query on the database.
	 *
	 * @param sql - Raw SQL string to execute.
	 * @param attribute_vector - Optional array of bind values.
	 * @return a ptr to a statement that can be used to get the result set.
	 */
	virtual std::unique_ptr<statement> query(const std::string& sql, const attribute_vector& values = {}) = 0;


	/**
	 * Begin a database transaction. The built-in adapters throw ex::activerecord if one is already open.
	 */
	virtual void begin_transaction() = 0;

	/**
	 * Commit the current transaction. The built-in adapters throw ex::activerecord if the server is known to
	 * have rolled it back. Do not retry a failed commit to find out whether it worked.
	 */
	virtual void commit() = 0;

	/**
	 * Roll back the current transaction. After the server rolled it back by itself (a deadlock, for example),
	 * this makes the connection usable again.
	 */
	virtual void rollback() = 0;

	/**
	 * Quote a name like table names and field names.
	 * Properly escapes any embedded quote characters to prevent SQL injection.
	 * A name already wrapped in quote characters at both ends is returned unchanged.
	 *
	 * @param str - string to quote.
	 * @return string
	 */
	static std::string quote_name(std::string_view str) {
		if (str.size() >= 2 && str.front() == QUOTE_CHARACTER && str.back() == QUOTE_CHARACTER) {
			return std::string(str);
		}

		// SQL standard: double the quote character
		std::string escaped;
		escaped.reserve(str.size() + 2);
		escaped += QUOTE_CHARACTER;

		for (char c : str) {
			if (c == QUOTE_CHARACTER) {
				escaped += QUOTE_CHARACTER; // Double the quote to escape
			}
			escaped += c;
		}

		escaped += QUOTE_CHARACTER;
		return escaped;
	}

	/**
	 * Quotes a table or column name in this database's style, doubling any embedded closing quote.
	 * A name already wrapped in this database's quotes at both ends is returned unchanged.
	 */
	virtual std::string escape(std::string_view str) const { return quote_name(str); }

	/**
	 * SQL fragment for inserting a row with all-default values.
	 */
	virtual std::string default_values_insert_clause() const { return "DEFAULT VALUES"; }


	/**
	 * The ORDER BY expression a SELECT with a limit or offset gets when it has no order of its own.
	 * Empty (the default) if this database needs none.
	 */
	virtual std::string_view limit_order(bool /*distinct*/) const noexcept { return {}; }

	/**
	 * Appended to a model's INSERT so that it returns the new row's key, e.g. ` RETURNING "id"`; the model then
	 * calls statement::returned_key(). Empty (the default): the model calls insert_id() instead. Not used for a
	 * model without a primary key name.
	 */
	virtual std::string insert_returning_sql(std::string_view /*primary_key*/) const { return {}; }

	/**
	 * Adds a limit clause to the SQL query.
	 *
	 * @param sql - a SQL statement to execute; on SQL Server it must end with its ORDER BY
	 * @param offset - row offset to start at.
	 * @param limit - maximum number of rows to return.
	 * @return on return sql will contain a SQL query that will limit results to specified parameters
	 */
	virtual void limit(std::string& sql, std::int64_t offset, std::int64_t limit) const = 0;


	/**
	 * Specifies whether or not adapter can use LIMIT/ORDER clauses with DELETE & UPDATE operations
	 *
	 * @internal
	 * @returns boolean (false by default)
	 */
	virtual bool accepts_limit_and_order_for_update_and_delete() const { return false; }

	// -------------------------------------------
	// DDL (table creation). Built-in adapters implement these; a custom adapter that does not
	// gets ex::activerecord("DDL is not supported by this adapter").

	/** SQL type of a non-primary-key column, e.g. VARCHAR(200) or DECIMAL(10,2). */
	virtual std::string column_type_sql(const column_schema& column) const;

	/** Type and constraints of the generated BIGINT primary key, e.g. "BIGSERIAL PRIMARY KEY". */
	virtual std::string primary_key_sql() const;

	/** SQL literal of the column's default value (numbers and booleans only). */
	virtual std::string literal_sql(const column_schema& column) const;

	/**
	 * Validates the schema (common and adapter rules), then returns the statements that create the table:
	 * CREATE TABLE, then one CREATE INDEX per index() column. Throws ex::activerecord before building any SQL.
	 */
	virtual std::vector<std::string> create_table_plan(const table_schema& schema) const;

	/** True if a base table with exactly this name exists in the current schema/database. */
	virtual bool table_exists(std::string_view name);

	/** True if this connection enforces foreign keys right now. */
	virtual bool enforces_foreign_keys() { return true; }

  protected:
	/** Adapter-specific limits, checked by create_table_plan() after the common validation. */
	virtual void check_table(const table_schema& /*schema*/) const {}

	/** Appended to CREATE TABLE (...), e.g. " ENGINE=InnoDB". */
	virtual std::string table_suffix_sql() const { return {}; }

	/** Call after each successful begin, so that ar::transaction can tell its own transaction from a newer one. */
	void count_transaction() noexcept { ++transaction_id_; }

  private:
	friend class transaction;

	static bool query_true(const std::map<std::string, std::string>& query, std::string_view key) {
		const auto iter{ query.find(std::string(key)) };
		if (iter == query.end()) {
			return false;
		}
		std::string value{ iter->second };
		std::transform(value.begin(), value.end(), value.begin(),
					   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value == "1" || value == "true" || value == "yes" || value == "on";
	}

	static int parse_port(std::string_view str) {
		if (str.empty()) {
			throw ex::config("Invalid connection URL: empty port");
		}
		int port{};
		const auto* first = str.data();
		const auto* last = str.data() + str.size();
		auto [ptr, ec] = std::from_chars(first, last, port);
		if (ec != std::errc{} || ptr != last || port < 0 || port > 65535) {
			throw ex::config("Invalid connection URL: invalid port \"{}\"", str);
		}
		return port;
	}

	static std::string percent_decode(std::string_view value, bool plus_as_space = false) {
		std::string decoded;
		decoded.reserve(value.size());

		auto hex_val = [](char c) -> int {
			if (c >= '0' && c <= '9') {
				return c - '0';
			}
			if (c >= 'a' && c <= 'f') {
				return 10 + (c - 'a');
			}
			if (c >= 'A' && c <= 'F') {
				return 10 + (c - 'A');
			}
			return -1;
		};

		for (std::size_t i = 0; i < value.size(); ++i) {
			const char c = value[i];
			if (c == '%' && i + 2 < value.size()) {
				const int hi{ hex_val(value[i + 1]) };
				const int lo{ hex_val(value[i + 2]) };
				if (hi < 0 || lo < 0) {
					throw ex::config("Invalid connection URL: invalid percent encoding");
				}
				decoded += static_cast<char>((hi << 4) | lo);
				i += 2;
				continue;
			}
			if (plus_as_space && c == '+') {
				decoded += ' ';
				continue;
			}
			decoded += c;
		}
		return decoded;
	}

	static std::map<std::string, std::string> parse_query_params(std::string_view query) {
		std::map<std::string, std::string> out;
		while (!query.empty()) {
			const auto amp_pos{ query.find('&') };
			const std::string_view token = (amp_pos == std::string_view::npos) ? query : query.substr(0, amp_pos);
			query = (amp_pos == std::string_view::npos) ? std::string_view{} : query.substr(amp_pos + 1);
			if (token.empty()) {
				continue;
			}

			const auto eq_pos{ token.find('=') };
			const std::string_view key_sv = (eq_pos == std::string_view::npos) ? token : token.substr(0, eq_pos);
			const std::string_view val_sv =
				(eq_pos == std::string_view::npos) ? std::string_view{} : token.substr(eq_pos + 1);
			const std::string key{ percent_decode(key_sv, true) };
			const std::string value{ percent_decode(val_sv, true) };
			if (!key.empty()) {
				out[key] = value;
			}
		}
		return out;
	}

	static void parse_sqlite_connection(std::string_view value, connection_url_info& info) {
		if (value.empty()) {
			throw ex::config("Invalid sqlite connection URL: missing file path");
		}

		if (value.starts_with("unix(")) {
			if (value.back() != ')') {
				throw ex::config("Invalid sqlite connection URL: malformed unix(...) path");
			}
			info.file = std::string(value.substr(5, value.size() - 6));
			return;
		}

		if (value.starts_with("windows(")) {
			if (value.back() != ')') {
				throw ex::config("Invalid sqlite connection URL: malformed windows(...) path");
			}
			std::string path{ percent_decode(value.substr(8, value.size() - 9)) };
			std::replace(path.begin(), path.end(), '*', ':');
			info.file = std::move(path);
			return;
		}

		info.file = std::string(value);
	}

	static void parse_standard_connection(std::string_view value, bool should_decode, connection_url_info& info) {
		if (value.empty()) {
			throw ex::config("Invalid connection URL: missing host");
		}

		std::size_t slash_pos{ std::string_view::npos };
		const auto at_pos{ value.rfind('@') };
		const std::size_t host_start{ (at_pos == std::string_view::npos) ? 0 : (at_pos + 1) };
		const std::string_view host_segment = value.substr(host_start);

		if (host_segment.starts_with("unix(")) {
			const auto close_pos{ host_segment.find(')') };
			if (close_pos == std::string_view::npos) {
				throw ex::config("Invalid connection URL: malformed unix(...) host");
			}

			const std::size_t unix_end{ host_start + close_pos + 1 };
			if (unix_end < value.size()) {
				if (value[unix_end] != '/') {
					throw ex::config("Invalid connection URL: malformed unix(...) host");
				}
				slash_pos = unix_end;
			}
		} else {
			slash_pos = value.find('/', host_start);
		}

		const std::string_view authority = (slash_pos == std::string_view::npos) ? value : value.substr(0, slash_pos);
		const std::string_view db_path =
			(slash_pos == std::string_view::npos) ? std::string_view{} : value.substr(slash_pos + 1);
		if (authority.empty()) {
			throw ex::config("Invalid connection URL: missing host");
		}

		std::string_view userinfo;
		std::string_view hostinfo = authority;
		const auto authority_at_pos{ authority.rfind('@') };
		if (authority_at_pos != std::string_view::npos) {
			userinfo = authority.substr(0, authority_at_pos);
			hostinfo = authority.substr(authority_at_pos + 1);
		}

		if (!userinfo.empty()) {
			const auto colon{ userinfo.find(':') };
			const std::string_view user_sv = (colon == std::string_view::npos) ? userinfo : userinfo.substr(0, colon);
			const std::string_view pass_sv =
				(colon == std::string_view::npos) ? std::string_view{} : userinfo.substr(colon + 1);
			info.user = should_decode ? percent_decode(user_sv) : std::string(user_sv);
			if (!pass_sv.empty()) {
				info.password = should_decode ? percent_decode(pass_sv) : std::string(pass_sv);
			}
		}

		if (hostinfo.starts_with("unix(")) {
			if (hostinfo.back() != ')') {
				throw ex::config("Invalid connection URL: malformed unix(...) host");
			}
			const std::string socket{ std::string(hostinfo.substr(5, hostinfo.size() - 6)) };
			if (socket.empty()) {
				throw ex::config("Invalid connection URL: empty unix socket path");
			}
			info.socket = socket;
			info.host = socket;
		} else if (!hostinfo.empty() && hostinfo.front() == '[') {
			const auto close{ hostinfo.find(']') };
			if (close == std::string_view::npos) {
				throw ex::config("Invalid connection URL: malformed IPv6 host");
			}
			info.host = std::string(hostinfo.substr(1, close - 1));
			if (close + 1 < hostinfo.size()) {
				if (hostinfo[close + 1] != ':') {
					throw ex::config("Invalid connection URL: malformed host/port");
				}
				info.port = parse_port(hostinfo.substr(close + 2));
			}
		} else {
			const auto colon{ hostinfo.rfind(':') };
			if (colon != std::string_view::npos && hostinfo.find(':') == colon) {
				info.host = std::string(hostinfo.substr(0, colon));
				info.port = parse_port(hostinfo.substr(colon + 1));
			} else {
				info.host = std::string(hostinfo);
			}
		}

		if (!info.host.has_value() || info.host->empty()) {
			throw ex::config("Invalid connection URL: missing host");
		}

		if (!db_path.empty()) {
			info.database = should_decode ? percent_decode(db_path) : std::string(db_path);
		}
	}

	std::uint64_t transaction_id_{ 0 }; // Transactions begun so far; stays 0 if the adapter does not count
};

} // namespace ar
