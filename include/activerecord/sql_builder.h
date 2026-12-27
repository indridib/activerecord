// ============================================================================
// sql_builder.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// SQL builder and query<T>: conditions, ordering, limits, finders and lazy iteration
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/attribute.h>
#include <activerecord/config.h>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace ar {

/**
 * Helper class for building SQL statements programmatically
 */
class sql_builder {

  public:
	/** The table name is quoted with con->escape(), so con must not be null. */
	sql_builder(config::connection_ptr con, std::string_view table)
		: connection_(std::move(con)), table_(connection_->escape(table)) {}

	// - __toString
	// - to_s

	std::string to_string() const {
		switch (operation_) {
		case sql_select:
			return build_select();
		case sql_insert:
			return build_insert();
		case sql_update:
			return build_update();
		case sql_delete:
			return build_delete();
		default:
			assert(false);
		}
		return {};
	}

	// - bind_values

	const attribute_vector& get_bind_values() const noexcept { return bind_values_; }

	void add_order(std::string_view order) { order_ = order; }
	void add_group(std::string_view group) { group_ = group; }
	void add_having(std::string_view having) { having_ = having; }
	void add_select(std::string_view select) {
		operation_ = sql_select;
		select_ = select;
	}
	void add_joins(std::string_view joins) { joins_ = joins; }
	void set_limit(std::int64_t limit) noexcept { limit_ = limit; }
	void set_offset(std::int64_t offset) noexcept { offset_ = offset; }

	void add_where(std::string_view str_where, const attribute_vector& values) {
		if (str_where.empty()) {
			return;
		}

		if (where_.empty()) {
			where_ = str_where;
		} else {
			where_ = std::format("({}) AND ({})", where_, str_where);
		}

		where_bind_values_.insert(where_bind_values_.end(), values.begin(), values.end());
		bind_values_ = where_bind_values_;
	}

	void update(const string_vector& names, const attribute_vector& values) {
		operation_ = sql_update;
		keys_ = names;
		data_ = values;
	}

	void insert(const string_vector& names, const attribute_vector& values) {
		operation_ = sql_insert;
		keys_ = names;
		data_ = values;
	}

	void remove() noexcept { operation_ = sql_delete; }

  protected:
	static bool starts_with_ci(std::string_view value, std::string_view prefix) {
		if (prefix.size() > value.size()) {
			return false;
		}
		for (std::size_t i = 0; i < prefix.size(); ++i) {
			const auto lhs{ static_cast<unsigned char>(value[i]) };
			const auto rhs{ static_cast<unsigned char>(prefix[i]) };
			if (std::tolower(lhs) != std::tolower(rhs)) {
				return false;
			}
		}
		return true;
	}

	bool is_distinct() const { return starts_with_ci(select_, "distinct "); }

	std::string build_select() const {
		std::string sql{ std::format("SELECT {} FROM {}", select_, table_) };

		if (!joins_.empty()) {
			sql += std::format(" {}", joins_);
		}

		if (!where_.empty()) {
			sql += std::format(" WHERE {}", where_);
		}

		if (!group_.empty()) {
			sql += std::format(" GROUP BY {}", group_);
		}

		if (!having_.empty()) {
			sql += std::format(" HAVING {}", having_);
		}

		const bool limited{ offset_ >= 0 || limit_ >= 0 };
		std::string_view order{ order_ };
		if (order.empty() && limited) {
			order = connection_->limit_order(is_distinct());
		}
		if (!order.empty()) {
			sql += std::format(" ORDER BY {}", order);
		}

		if (limited) {
			connection_->limit(sql, offset_, limit_);
		}

		bind_values_ = where_bind_values_;
		return sql;
	}

	std::string build_insert() const {
		if (keys_.empty()) {
			bind_values_.clear();
			return std::format("INSERT INTO {} {}", table_, connection_->default_values_insert_clause());
		}

		std::string columns;
		for (auto iter = keys_.begin(); iter != keys_.end(); iter++) {
			if (iter != keys_.begin()) {
				columns += ", ";
			}
			columns += connection_->escape(*iter);
		}

		std::string placeholders;
		for (size_t i = 0; i < keys_.size(); i++) {
			if (i > 0)
				placeholders += ",";
			placeholders += "?";
		}

		std::string sql{ std::format("INSERT INTO {}({}) VALUES({})", table_, columns, placeholders) };

		bind_values_ = data_;
		return sql;
	}

	std::string build_update() const {
		std::string set_clause;
		for (auto iter = keys_.begin(); iter != keys_.end(); iter++) {
			if (iter != keys_.begin()) {
				set_clause += ", ";
			}
			set_clause += std::format("{} = ?", connection_->escape(*iter));
		}

		std::string sql{ std::format("UPDATE {} SET {}", table_, set_clause) };

		if (!where_.empty()) {
			sql += std::format(" WHERE {}", where_);
		}

		append_dml_order_and_limit(sql);

		attribute_vector where_values{ where_bind_values_ };
		bind_values_.clear();
		bind_values_.reserve(data_.size() + where_values.size());
		bind_values_.insert(bind_values_.end(), data_.begin(), data_.end());
		bind_values_.insert(bind_values_.end(), where_values.begin(), where_values.end());
		return sql;
	}
	std::string build_delete() const {
		std::string sql{ std::format("DELETE FROM {}", table_) };

		if (!where_.empty()) {
			sql += std::format(" WHERE {}", where_);
		}

		append_dml_order_and_limit(sql);

		bind_values_ = where_bind_values_;
		return sql;
	}

	// UPDATE/DELETE never get OFFSET, and LIMIT only where the adapter accepts it; both throw instead of being
	// dropped, which would widen the statement to every matching row. Without LIMIT, ORDER BY does not change
	// which rows match, so it is left out where unsupported.
	void append_dml_order_and_limit(std::string& sql) const {
		if (offset_ >= 0) {
			throw ex::activerecord("OFFSET is not supported in UPDATE/DELETE");
		}
		const bool accepts{ connection_->accepts_limit_and_order_for_update_and_delete() };
		if (limit_ >= 0 && !accepts) {
			throw ex::activerecord("LIMIT is not supported in UPDATE/DELETE by this adapter");
		}
		if (!accepts) {
			return;
		}
		if (!order_.empty()) {
			sql += std::format(" ORDER BY {}", order_);
		}
		if (limit_ >= 0) {
			connection_->limit(sql, offset_, limit_);
		}
	}

	config::connection_ptr connection_{}; ///< a reference to the database connection to use
	std::string table_{};				  ///< quoted table name

	enum sql_type : std::uint8_t { sql_select, sql_insert, sql_update, sql_delete };
	sql_type operation_{ sql_select };
	std::string select_{ "*" };
	std::string joins_{};
	std::string order_{};
	std::string group_{};
	std::string having_{};
	std::int64_t limit_{ -1 };
	std::int64_t offset_{ -1 };

	// for where
	std::string where_{};
	attribute_vector where_bind_values_{};
	mutable attribute_vector bind_values_{}; // mutable for lazy initialization in const methods

	// for insert/update
	string_vector keys_{};
	mutable attribute_vector data_{}; // mutable for lazy initialization in const methods
};


namespace detail {

// A named query chains by reference; a temporary chains by value, so it can be used directly in a
// range-for or a stored view without dangling.
template <class Self, class Query> using chained = std::conditional_t<std::is_lvalue_reference_v<Self>, Query&, Query>;

template <class Self, class Query> chained<Self, Query> chain_result(Query& query) {
	if constexpr (std::is_lvalue_reference_v<Self>) {
		return query;
	} else {
		return std::move(query);
	}
}

} // namespace detail

template <class T> class query : public sql_builder {
  public:
	class iterator {
	  public:
		using iterator_category = std::input_iterator_tag;
		using value_type = T;
		using difference_type = std::ptrdiff_t;
		using pointer = const T*;
		using reference = const T&;

		iterator() = default;
		explicit iterator(std::shared_ptr<statement> stmt) : stmt_(std::move(stmt)) { advance(); }

		reference operator*() const noexcept { return current_; }
		pointer operator->() const noexcept { return &current_; }

		iterator& operator++() {
			advance();
			return *this;
		}

		iterator operator++(int) {
			iterator tmp{ *this };
			++(*this);
			return tmp;
		}

		friend bool operator==(const iterator& lhs, const iterator& rhs) noexcept {
			if (lhs.end_ && rhs.end_) {
				return true;
			}
			return lhs.end_ == rhs.end_ && lhs.stmt_ == rhs.stmt_;
		}

		friend bool operator!=(const iterator& lhs, const iterator& rhs) noexcept { return !(lhs == rhs); }

	  private:
		void advance() {
			if (!stmt_ || !stmt_->fetch()) {
				stmt_.reset();
				end_ = true;
				return;
			}

			current_ = T{};
			stmt_->get_attributes(current_.attributes_);
			current_.new_record_ = false;
			if constexpr (requires(T& item) { item.sync_from_attributes(); }) {
				current_.sync_from_attributes();
			}
			end_ = false;
		}

		std::shared_ptr<statement> stmt_{};
		T current_{};
		bool end_{ true };
	};

	query() : sql_builder(config::instance().get_connection(), T::st_table_name()) {};

	iterator begin() {
		return iterator{ std::shared_ptr<statement>{ connection_->query(to_string(), get_bind_values()) } };
	}

	// Not noexcept: iterator{} default-constructs T, whose model ctor looks up a connection and may throw
	iterator end() { return iterator{}; }

	/*
	 * Returns an array of records found
	 */
	std::vector<T> all() {
		std::vector<T> result;
		for (const auto& item : *this) {
			result.emplace_back(item);
		}
		return result;
	}

	/*
	 * Returns the record with the primary key id 'id', or nullopt if there is none.
	 */
	std::optional<T> find_optional(std::int64_t id) {
		add_where(std::format("{} = ?", connection_->escape(T::st_primary_key())), { id });
		return first();
	}

	/*
	 * Returns the record with the primary key id 'id'. Throws ex::item_not_found if there is none.
	 */
	T find(std::int64_t id) {
		auto result{ find_optional(id) };
		if (!result.has_value()) {
			throw ex::item_not_found("record not found");
		}
		return std::move(*result);
	}

	/*
	 * Returns multiple records with primary key id
	 */
	std::vector<T> find(const std::vector<std::int64_t>& ids) {
		if (ids.empty()) {
			return {};
		}

		std::string placeholders;
		attribute_vector bind_values;

		for (std::size_t i = 0; i < ids.size(); ++i) {
			if (i > 0) {
				placeholders += ",";
			}
			placeholders += "?";
			bind_values.emplace_back(ids[i]);
		}

		add_where(std::format("{} IN ({})", connection_->escape(T::st_primary_key()), placeholders), bind_values);
		return all();
	}

	/*
	 * Returns the number of items matching the query. Throws ex::activerecord if the query has group().
	 */
	std::int64_t count() {
		if (!group_.empty()) {
			throw ex::activerecord("count() and exists() are not supported with group()");
		}
		query<T> count_query{ *this };
		count_query.select("COUNT(*)");
		count_query.set_limit(-1);
		count_query.set_offset(-1);
		count_query.add_order({});
		auto stmt{ connection_->query(count_query.to_string(), count_query.get_bind_values()) };
		if (stmt->fetch()) {
			attribute_map attributes;
			stmt->get_attributes(attributes);
			auto iter{ attributes.begin() };
			if (iter != attributes.end()) {
				return iter->second.as_integer();
			}
		}
		return 0;
	}

	/*
	 * Returns SQL for the current query scope without executing it.
	 */
	std::string to_sql() const { return to_string(); }

	/*
	 * Returns bind values for the current query scope.
	 */
	const attribute_vector& bind_values() const {
		(void)to_string(); // Ensure lazy bind-values are synchronized with the current SQL state.
		return get_bind_values();
	}

	/*
	 * Returns true if a record matching the query exists. Throws ex::activerecord if the query has group().
	 */
	bool exists() { return count() > 0; }

	/*
	 * Deletes all records matching the current query scope.
	 */
	std::size_t delete_all() {
		query<T> scoped_query{ *this };
		scoped_query.remove();
		auto stmt{ scoped_query.connection_->query(scoped_query.to_string(), scoped_query.get_bind_values()) };
		return stmt->affected_rows();
	}

	/*
	 * Returns the first record found or nullopt if not found.
	 */
	std::optional<T> first() {
		query<T> scoped_query{ *this };
		scoped_query.set_limit(1);
		auto stmt{ scoped_query.connection_->query(scoped_query.to_string(), scoped_query.get_bind_values()) };
		if (stmt->fetch()) {
			T item;
			stmt->get_attributes(item.attributes_);
			item.new_record_ = false;
			if constexpr (requires(T& value) { value.sync_from_attributes(); }) {
				item.sync_from_attributes();
			}
			return item;
		}
		return std::nullopt;
	}

	/*
	 * Returns the first record found or throws item_not_found if not found.
	 */
	T first_or_throw() {
		auto result{ first() };
		if (!result.has_value()) {
			throw ex::item_not_found("record not found");
		}
		return *result;
	}

	/*
	 * Returns the last record found or nullopt if not found.
	 */
	std::optional<T> last() {
		query<T> scoped_query{ *this };
		if (scoped_query.order_.empty()) {
			scoped_query.add_order(std::format("{} DESC", connection_->escape(T::st_primary_key())));
		} else {
			scoped_query.add_order(reverse_order(scoped_query.order_));
		}
		scoped_query.set_limit(1);
		return scoped_query.first();
	}

	/*
	 * Returns the last record found or throws item_not_found if not found.
	 */
	T last_or_throw() {
		auto result{ last() };
		if (!result.has_value()) {
			throw ex::item_not_found("record not found");
		}
		return *result;
	}

	// The chaining methods below return query& on a named query and a query by value on a temporary
	// (see detail::chained). A derived class chains through this base query.

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto order(this Self&& self, std::string_view order) -> detail::chained<Self, query> {
		query& q = self;
		q.add_order(order);
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto group(this Self&& self, std::string_view group) -> detail::chained<Self, query> {
		query& q = self;
		q.add_group(group);
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto having(this Self&& self, std::string_view having) -> detail::chained<Self, query> {
		query& q = self;
		q.add_having(having);
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto select(this Self&& self, std::string_view select) -> detail::chained<Self, query> {
		query& q = self;
		q.add_select(select);
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto joins(this Self&& self, std::string_view joins) -> detail::chained<Self, query> {
		query& q = self;
		q.add_joins(joins);
		return detail::chain_result<Self>(q);
	}

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto where(this Self&& self, std::string_view str_where, const attribute& values) -> detail::chained<Self, query> {
		query& q = self;
		q.add_where(str_where, { values });
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto where(this Self&& self, std::string_view str_where, const attribute_vector& values = {})
		-> detail::chained<Self, query> {
		query& q = self;
		q.add_where(str_where, values);
		return detail::chain_result<Self>(q);
	}

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto where_not(this Self&& self, std::string_view str_where, const attribute_vector& values = {})
		-> detail::chained<Self, query> {
		query& q = self;
		q.add_where(std::format("NOT ({})", str_where), values);
		return detail::chain_result<Self>(q);
	}

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto where_in(this Self&& self, std::string_view column, const attribute_vector& values)
		-> detail::chained<Self, query> {
		query& q = self;
		if (values.empty()) {
			q.add_where("1 = 0", {});
			return detail::chain_result<Self>(q);
		}

		std::string placeholders;
		placeholders.reserve(values.size() * 2);
		for (std::size_t i = 0; i < values.size(); ++i) {
			if (i > 0) {
				placeholders += ", ";
			}
			placeholders += "?";
		}

		q.add_where(std::format("{} IN ({})", column, placeholders), values);
		return detail::chain_result<Self>(q);
	}

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto distinct(this Self&& self) -> detail::chained<Self, query> {
		query& q = self;
		if (!q.is_distinct()) {
			q.add_select(std::format("DISTINCT {}", q.select_));
		}
		return detail::chain_result<Self>(q);
	}

	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto limit(this Self&& self, std::int64_t limit) -> detail::chained<Self, query> {
		query& q = self;
		q.set_limit(limit);
		return detail::chain_result<Self>(q);
	}
	template <class Self>
		requires(!std::is_const_v<std::remove_reference_t<Self>>)
	auto offset(this Self&& self, std::int64_t offset) -> detail::chained<Self, query> {
		query& q = self;
		q.set_offset(offset);
		return detail::chain_result<Self>(q);
	}

  private:
	static std::string reverse_order(std::string_view value) {
		std::string result;
		std::size_t pos{ 0 };
		while (pos < value.size()) {
			std::size_t next{ value.find(',', pos) };
			std::string token =
				trim(value.substr(pos, next == std::string_view::npos ? value.size() - pos : next - pos));
			if (!token.empty()) {
				if (!result.empty()) {
					result += ", ";
				}
				if (ends_with_ci(token, " asc")) {
					token.replace(token.size() - 4, 4, " DESC");
				} else if (ends_with_ci(token, " desc")) {
					token.replace(token.size() - 5, 5, " ASC");
				} else {
					token += " DESC";
				}
				result += token;
			}
			if (next == std::string_view::npos) {
				break;
			}
			pos = next + 1;
		}
		return result;
	}

	static std::string trim(std::string_view value) {
		std::size_t start{ 0 };
		while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start])) != 0) {
			++start;
		}
		std::size_t end{ value.size() };
		while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
			--end;
		}
		return std::string(value.substr(start, end - start));
	}

	static bool ends_with_ci(std::string_view value, std::string_view suffix) {
		if (suffix.size() > value.size()) {
			return false;
		}
		const std::size_t offset{ value.size() - suffix.size() };
		for (std::size_t i = 0; i < suffix.size(); ++i) {
			const auto lhs{ static_cast<unsigned char>(value[offset + i]) };
			const auto rhs{ static_cast<unsigned char>(suffix[i]) };
			if (std::tolower(lhs) != std::tolower(rhs)) {
				return false;
			}
		}
		return true;
	}
};

} // namespace ar
