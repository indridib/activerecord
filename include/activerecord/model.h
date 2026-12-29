// ============================================================================
// model.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Classic model: string-keyed attributes, CRUD, dirty tracking, timestamps and optimistic locking
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/attribute.h>
#include <activerecord/config.h>
#include <activerecord/connection.h>
#include <activerecord/errors.h>
#include <activerecord/sql_builder.h>
#include <cstdint>
#include <exception>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <utility>

namespace ar {

/**
 * Base class for all models.
 */
class model {
	friend class sql_builder;
	template <class T> friend class query;

  public:
	/**
	 * Constructor for a model.
	 *
	 * The table and primary-key names are not copied: they must outlive the model, as string literals and the
	 * static constexpr names in the docs do.
	 *
	 * @param table_name - name of the database table this model is connected to.
	 * @param primary_key - name of the primary key of the table.
	 * @param con_name - name of the connection to use.
	 */
	// NOLINTNEXTLINE(bugprone-easily-swappable-parameters) -- public API; see docs/hardening.md
	model(std::string_view table_name, std::string_view primary_key = "id", std::string_view con_name = {})
		: connection_(config::instance().get_connection(con_name)), table_name_(table_name), primary_key_(primary_key) {
	}

	model(const model& other)
		: connection_(other.connection_), table_name_(other.table_name_), primary_key_(other.primary_key_),
		  attributes_(other.attributes_), new_record_(other.new_record_), dirty_(other.dirty_),
		  readonly_(other.readonly_), track_record_metadata_(other.track_record_metadata_),
		  errors_(other.errors_ ? std::make_unique<ar::errors>(*other.errors_) : nullptr) {}

	model& operator=(const model& other) {
		if (this == &other) {
			return *this;
		}
		connection_ = other.connection_;
		table_name_ = other.table_name_;
		primary_key_ = other.primary_key_;
		attributes_ = other.attributes_;
		new_record_ = other.new_record_;
		dirty_ = other.dirty_;
		readonly_ = other.readonly_;
		track_record_metadata_ = other.track_record_metadata_;
		errors_ = other.errors_ ? std::make_unique<ar::errors>(*other.errors_) : nullptr;
		return *this;
	}

	model(model&&) = default;
	model& operator=(model&&) noexcept = default;

	/**
	 * Return the database table name.
	 *
	 * @return - The database table name.
	 */
	std::string_view table_name() const noexcept { return table_name_; }

	/**
	 * Returns the primary key name.
	 *
	 * @return - The primary key for the model.
	 */
	std::string_view get_primary_key() const noexcept { return primary_key_; }

	// =========================================================================
	// Attribute handling
	//
	// NOTE: we are not implementing the following methods because they are basically
	// only used by get() and set()
	// - assign_attribute()
	// - read_attribute()

	/**
	 * Returns a reference to the model's attributes.
	 *
	 * @return - a constant reference to the attributes.
	 */
	const attribute_map& attributes() const noexcept { return attributes_; }

	/**
	 * Determines if an attribute exists for this model.
	 *
	 * @param name - attribute name.
	 * @return - true if the attribute exists.
	 */
	bool isset(std::string_view name) const {
		std::string key{ name };
		const auto& aliases = alias_attributes();
		return attributes_.find(key) != attributes_.end() || aliases.find(key) != aliases.end();
	}

	/**
	 * Returns the actual attribute name if name is aliased.
	 *
	 * @param name - attribute name.
	 * @return - real name of the attribute or empty if attribute cannot be found.
	 */
	std::string get_real_attribute_name(std::string_view name) const {
		std::string key{ name };
		if (attributes_.find(key) != attributes_.end())
			return key;
		const auto& aliases = alias_attributes();
		auto iter{ aliases.find(key) };
		if (iter != aliases.end())
			return iter->second;
		return {};
	}

	/**
	 * Retrieves an attribute's value based on the name passed. If the attribute accessed is 'id' then it will
	 * return the model's primary key no matter what the actual attribute name is for the primary key.
	 *
	 * @param name - attribute name.
	 * @return - the value of the attribute.
	 * @throws ex::attribute_not_found in case the attribute does not exist.
	 */
	const attribute& get(const std::string_view name) const {
		std::string real_name{ name };
		const auto& aliases = alias_attributes();
		auto alias_iter{ aliases.find(real_name) };
		if (alias_iter != aliases.end())
			real_name = alias_iter->second;

		auto attrib_iter{ attributes_.find(real_name) };
		if ((attrib_iter == attributes_.end()) && (real_name == "id")) {
			// try primary key name
			attrib_iter = attributes_.find(std::string(get_primary_key()));
		}

		if (attrib_iter == attributes_.end()) {
			throw ex::attribute_not_found("Attribute \"{}\" not found", name);
		}
		return attrib_iter->second;
	}

	// Overloading [] operator to access attributes
	const attribute& operator[](const std::string_view name) const { return get(name); }

	// -------------------------------------------
	// modifying attributes

	/**
	 * Mass update the model with data from an attributes map.
	 *
	 * Unlike update_attributes() this method only updates the model's data
	 * but DOES NOT save it to the database.
	 *
	 * @param attribute_map attributes - attributes to update.
	 * @param bool allow_new_attributes - if true will allow creating new attributes,
	 *									  if false will throw an exception if the attribute does not already exist.
	 */
	void set_attributes(const attribute_map& attributes, bool allow_new_attributes = true) {
		for (const auto& attrib : attributes)
			set(attrib.first, attrib.second, allow_new_attributes);
	}

	/**
	 * Mass update the model with data from an attributes map (move semantics overload).
	 *
	 * Unlike update_attributes() this method only updates the model's data
	 * but DOES NOT save it to the database.
	 *
	 * @param attribute_map attributes - attributes to update (moved).
	 * @param bool allow_new_attributes - if true will allow creating new attributes,
	 *									  if false will throw an exception if the attribute does not already exist.
	 */
	void set_attributes(attribute_map&& attributes, bool allow_new_attributes = true) {
		for (auto& attrib : attributes)
			set(attrib.first, std::move(attrib.second), allow_new_attributes);
	}

	/**
	 * Mass update the model with an array of attribute data and saves to the database.
	 *
	 * @param attribute_map attributes - attributes to update.
	 * @param bool allow_new_attributes - if true will allow creating new attributes,
	 *									  if false will throw an exception if the attribute does not already exist.
	 * @return bool - true if successfully updated and saved otherwise false.
	 */
	bool update_attributes(const attribute_map& attributes, bool allow_new_attributes = true) {
		set_attributes(attributes, allow_new_attributes);
		return save();
	}


	/**
	 * Sets a single attribute.
	 *
	 * @param name - attribute name.
	 * @param value - attribute value.
	 * @param bool allow_new_attributes - if true will allow creating new attributes,
	 *									  if false will throw an exception if the attribute does not already exist.
	 */
	void set(const std::string_view name, const attribute& value, bool allow_new_attributes = true) {
		std::string real_name{ name };
		const auto& aliases = alias_attributes();
		auto alias_iter{ aliases.find(real_name) };
		if (alias_iter != aliases.end())
			real_name = alias_iter->second;

		auto attrib_iter{ attributes_.find(real_name) };
		if ((attrib_iter == attributes_.end()) && (real_name == "id")) {
			// try primary key name
			attrib_iter = attributes_.find(std::string(get_primary_key()));
		}

		// Primary key is immutable for persisted records.
		const std::string_view target{ attrib_iter != attributes_.end() ? std::string_view{ attrib_iter->first }
																		: std::string_view{ real_name } };
		if (!new_record_ && target == primary_key_) {
			throw ex::readonly("Primary key \"{}\" cannot be modified on persisted {}", primary_key_, table_name_);
		}

		if (attrib_iter != attributes_.end()) {
			attrib_iter->second = value;
			flag_dirty(attrib_iter->first);
		} else {
			if (!allow_new_attributes) {
				throw ex::attribute_not_found("Attribute \"{}\" not found", name);
			}
			attributes_[real_name] = value;
			flag_dirty(real_name);
		}
	}

	/**
	 * Sets a single attribute (move semantics overload).
	 *
	 * @param name - attribute name.
	 * @param value - attribute value (moved).
	 * @param bool allow_new_attributes - if true will allow creating new attributes,
	 *									  if false will throw an exception if the attribute does not already exist.
	 */
	void set(const std::string_view name, attribute&& value, bool allow_new_attributes = true) {
		std::string real_name{ name };
		const auto& aliases = alias_attributes();
		auto alias_iter{ aliases.find(real_name) };
		if (alias_iter != aliases.end())
			real_name = alias_iter->second;

		auto attrib_iter{ attributes_.find(real_name) };
		if ((attrib_iter == attributes_.end()) && (real_name == "id")) {
			// try primary key name
			attrib_iter = attributes_.find(std::string(get_primary_key()));
		}

		// Primary key is immutable for persisted records.
		const std::string_view target{ attrib_iter != attributes_.end() ? std::string_view{ attrib_iter->first }
																		: std::string_view{ real_name } };
		if (!new_record_ && target == primary_key_) {
			throw ex::readonly("Primary key \"{}\" cannot be modified on persisted {}", primary_key_, table_name_);
		}

		if (attrib_iter != attributes_.end()) {
			attrib_iter->second = std::move(value);
			flag_dirty(attrib_iter->first);
		} else {
			if (!allow_new_attributes) {
				throw ex::attribute_not_found("Attribute \"{}\" not found", name);
			}
			attributes_[real_name] = std::move(value);
			flag_dirty(real_name);
		}
	}

	/**
	 * Updates a single attribute and saves the record without going through the normal validation procedure.
	 *
	 * @param name - attribute name.
	 * @param value - attribute value.
	 * @return bool - true if successful otherwise false.
	 */
	bool update_attribute(const std::string_view name, const attribute& value) {
		set(name, value, false); // Don't allow new attributes for update_attribute
		return update(false);
	}

	/**
	 * Save the model to the database.
	 *
	 * This function will automatically determine if an INSERT or UPDATE needs to occur.
	 * If a validation returns false, then the model will not be saved and this will return false.
	 *
	 * If saving an existing model only data that has changed will be saved.
	 *
	 * @param should_validate - set to true or false depending on if you want the validators to run or not.
	 * @return - true if the model was saved to the database otherwise false.
	 */
	bool save(bool should_validate = true) {
		verify_not_readonly("save");
		bool success{ is_new_record() ? insert(should_validate) : update(should_validate) };
		if (success) {
			reset_dirty();
		}
		return success;
	}

	/**
	 * Delete this record from the database.
	 *
	 * Behaves like PHP ActiveRecord instance delete: deletes by primary key for
	 * persisted records. Returns true when a row was deleted, false for new
	 * records. If version tracking is active, deletion is guarded by version and
	 * stale deletes throw ex::stale_record.
	 *
	 * @return bool - true when row was deleted, false when model is a new record.
	 */
	bool destroy() {
		verify_not_readonly("destroy");

		if (is_new_record()) {
			return false;
		}
		if (primary_key_.empty()) {
			throw ex::activerecord("Unable to delete, no primary key defined for {}", table_name_);
		}

		const attribute& pk_value{ get(primary_key_) };
		const bool has_version{ manages("version") && !attributes_.at("version").is_null() };

		std::string where{ std::format("{} = ?", connection_->escape(primary_key_)) };
		attribute_vector values{ pk_value };
		if (has_version) {
			where += std::format(" AND {} = ?", connection_->escape("version"));
			values.emplace_back(get("version"));
		}

		const std::string sql{ std::format("DELETE FROM {} WHERE {}", connection_->escape(table_name_), where) };
		auto stmt{ connection_->query(sql, values) };
		if (has_version && stmt->affected_rows() == 0) {
			throw ex::stale_record("Stale record detected for {} with {}={} (delete blocked by version)", table_name_,
								   primary_key_, pk_value.to_string());
		}
		if (stmt->affected_rows() == 0) {
			return false;
		}

		new_record_ = true;
		reset_dirty();
		return true;
	}

	// -------------------------------------------
	// Dirty handling

	/**
	 * Returns a set of attributes that have been modified since loading the model.
	 *
	 * @return - a set of attributes or empty if no attributes are dirty.
	 */
	const string_set& dirty_attributes() const noexcept { return dirty_; }

	/**
	 * Flags an attribute as dirty.
	 *
	 * @param name - attribute name.
	 */
	void flag_dirty(std::string_view name) { dirty_.insert(std::string(name)); }

	/**
	 * Check if a particular attribute has been modified since loading the model.
	 *
	 * @param name - attribute name.
	 * @return - true if the attribute has been modified.
	 */
	bool attribute_is_dirty(std::string_view name) const { return dirty_.find(std::string(name)) != dirty_.end(); }

	/**
	 * Returns true if the model has been modified.
	 *
	 * @return - true if the model has been modified
	 */
	bool is_dirty() const noexcept { return !dirty_.empty(); }

	/**
	 * Resets the dirty array, making the model clean.
	 *
	 */
	void reset_dirty() noexcept { dirty_.clear(); }

	// - get_validation_rules()
	// - get_values_for()
	// - is_delegated()

	/**
	 * Determine if the model is in read-only mode.
	 *
	 * @return boolean - true if the model is readonly
	 */
	bool is_readonly() const noexcept { return readonly_; }

	/**
	 * Flag the model as readonly or not
	 *
	 * @param boolean readonly - Set to true to put the model into readonly mode
	 */
	void readonly(bool readonly) noexcept { readonly_ = readonly; }

	/**
	 * Determine if the model is a new record.
	 *
	 * @return boolean - true if this is a new record
	 */
	bool is_new_record() const noexcept { return new_record_; }

	/**
	 * Throws an exception if this model is set to readonly.
	 *
	 * @throws ex::readonly
	 * @param string method_name - the name of method that was invoked on model for
	 * exception message
	 */
	void verify_not_readonly(const std::string_view method_name) const {
		if (readonly_) {
			throw ex::readonly("\"{}\" is not allowed since model is read-only", method_name);
		}
	}

	/**
	 * Initialize timestamp/version tracking placeholders with a simple on/off switch.
	 *
	 * When enabled, created_at/updated_at/version placeholders are registered.
	 * When disabled, metadata tracking is turned off for this model instance.
	 *
	 * @param track_record_metadata - enable or disable metadata tracking.
	 */
	void init_record_tracking(bool track_record_metadata) {
		set_record_tracking_policy(track_record_metadata);
		if (!track_record_metadata) {
			return;
		}
		for (const char* column : { "created_at", "updated_at", "version" }) {
			if (column != primary_key_ && !attributes_.contains(column))
				attributes_[column] = attribute();
		}
	}

	// - connection()
	// - reestablish_connection()
	// - table()
	// - create()
	// - delete()
	// - values_for_pk()
	// - values_for()
	// - set_relationship_from_eager_load()
	// - reload()
	// - __clone()

	/**
	 * Runs validations on model and returns whether or not model passed validation.
	 *
	 * @see is_invalid()
	 * @return - true if the model is valid
	 */
	bool is_valid() { return validate(); }

	/**
	 * Runs validations and returns true if invalid.
	 *
	 * @see is_valid()
	 * @return - true if the model is invalid
	 */
	bool is_invalid() { return !validate(); }

	/**
	 * Returns the model's validation errors.
	 *
	 * @return - validation errors container.
	 */
	const ar::errors& errors() const { return errors_ ? *errors_ : empty_errors(); }

	/**
	 * Returns true if model has validation errors.
	 *
	 * @return - true if there are validation errors.
	 */
	bool has_errors() const noexcept { return errors_ && !errors_->empty(); }

	/**
	 * Clears validation errors.
	 */
	void clear_errors() noexcept {
		if (errors_) {
			errors_->clear();
		}
	}

	/**
	 * Returns a JSON representation of this model.
	 *
	 * @param only - if not empty names of attributes that will be included
	 * @param exclude - if not empty names of attributes that will be excluded
	 * @return - string JSON representation of the model
	 */
	std::string to_json_string(const string_vector& only = {}, const string_set& exclude = {}) const {
		return ar::to_json_string(attributes_, only, exclude);
	}

	/**
	 * Returns an XML representation of this model.
	 *
	 * @param obj_name - name of the object, if empty table name will be used
	 * @param only - if not empty names of attributes that will be included
	 * @param exclude - if not empty names of attributes that will be excluded
	 * @return - XML representation of the model
	 */
	std::string to_xml_string(std::string_view obj_name = {}, const string_vector& only = {},
							  const string_set& exclude = {}) const {
		if (obj_name.empty())
			return ar::to_xml_string(attributes_, table_name_, only, exclude);
		else
			return ar::to_xml_string(attributes_, std::string(obj_name), only, exclude);
	}

	// - to_xml()
	// - to_csv()
	// - to_array()
	// - transaction()

  protected:
	void set_record_tracking_policy(bool track_record_metadata) noexcept {
		track_record_metadata_ = track_record_metadata;
	}

	// Throws if the optimistic-locking version cannot be incremented.
	void check_version_room() const {
		if (!manages("version") || attributes_.at("version").is_null()) {
			return;
		}
		const attribute& version{ attributes_.at("version") };
		// A bool or floating-point column may not store version + 1, so a stale update would go undetected
		if (version.type() != type_integer) {
			throw ex::activerecord("Unable to update {}: version must be an integer column", table_name_);
		}
		if (version.as_integer() == (std::numeric_limits<std::int64_t>::max)()) {
			throw ex::activerecord("Unable to update {}: version is at its maximum", table_name_);
		}
	}

	/**
	 * Issue an UPDATE SQL statement for this model's dirty attributes.
	 *
	 * @see save
	 * @param bool should_validate - set to true or false depending on if you want the validators to run or not
	 * @return bool - true if the model was saved to the database otherwise false
	 */
	bool update(bool should_validate = true) {
		verify_not_readonly("update");
		check_version_room();

		if (!is_dirty()) {
			return true;
		}
		if (should_validate && !validate()) {
			return false;
		}
		if (primary_key_.empty()) {
			throw ex::activerecord("Unable to update, no primary key defined for {}", table_name_);
		}

		// Validators may have changed the version since the first check
		check_version_room();
		const bool has_version{ manages("version") && !attributes_.at("version").is_null() };
		const int64_t old_version{ has_version ? get("version").as_integer() : 0 };

		set_timestamps_for_update();

		if (has_version) {
			attributes_["version"] = attribute(old_version + 1);
			flag_dirty("version");
		}

		const attribute& pk_value{ get(primary_key_) };
		string_vector names;
		attribute_vector values;
		for (const auto& attrib : dirty_attributes()) {
			if (attrib == primary_key_) {
				continue;
			}
			names.emplace_back(attrib);
			values.emplace_back(get(attrib));
		}

		if (names.empty()) {
			return true;
		}

		sql_builder builder(connection_, table_name_);
		builder.update(names, values);

		// Optimistic locking: WHERE includes version check
		if (has_version) {
			builder.add_where(
				std::format("{} = ? AND {} = ?", connection_->escape(primary_key_), connection_->escape("version")),
				{ pk_value, attribute(old_version) });
		} else {
			builder.add_where(std::format("{} = ?", connection_->escape(primary_key_)), { pk_value });
		}

		auto stmt{ connection_->query(builder.to_string(), builder.get_bind_values()) };
		if (has_version && stmt->affected_rows() == 0) {
			attributes_["version"] = attribute(old_version);
			flag_dirty("version");
			throw ex::stale_record("Stale record detected for {} with {}={} (version={})", table_name_, primary_key_,
								   pk_value.to_string(), old_version);
		}
		return true;
	}

	/**
	 * Issue an INSERT SQL statement for this model's attributes.
	 *
	 * @see save
	 * @param bool inValidate - set to true or false depending on if you want the validators to run or not
	 * @return bool - true if the model was saved to the database otherwise false
	 */
	bool insert(bool should_validate = true) {
		verify_not_readonly("insert");

		if (!is_dirty()) {
			return true;
		}
		if (should_validate && !validate()) {
			return false;
		}

		set_timestamps_for_create();
		set_version_for_create();

		string_vector names;
		attribute_vector values;
		for (const auto& attrib : dirty_attributes()) {
			if (attrib != primary_key_) {
				names.emplace_back(attrib);
				values.emplace_back(get(attrib));
			}
		}

		sql_builder builder(connection_, table_name_);
		builder.insert(names, values);
		const std::string returning{ insert_returning_sql() };
		const std::string key{ primary_key_ }; // made first: nothing may fail between the INSERT and erase(key)
		auto stmt{ connection_->query(builder.to_string() + returning, builder.get_bind_values()) };

		if (primary_key_.empty()) {
			new_record_ = false;
			return true;
		}
		new_record_ = false;
		if (returning.empty()) {
			store_insert_id(key);
		} else {
			attributes_.erase(key); // never sent to the database, so it can only name another row
			store_returned_key(*stmt, key);
		}
		return true;
	}

	/** The clause that makes this model's INSERT return its key; empty if insert_id() is used, or no key at all. */
	std::string insert_returning_sql() const {
		return primary_key_.empty() ? std::string{} : connection_->insert_returning_sql(primary_key_);
	}

	/** For errors after an INSERT that ran: repeating the save could store the row twice. */
	[[noreturn]] void throw_inserted_without_key(std::string_view reason) const {
		throw ex::activerecord("{}: the INSERT ran, so the row may already be stored; do not repeat the save. {}",
							   table_name_, reason);
	}

	/** Stores the id the adapter reports for the new row, not marked dirty. An id of 0 changes nothing. */
	void store_insert_id(const std::string& key) {
		try {
			const std::size_t id{ connection_->insert_id() };
			if (!std::in_range<std::int64_t>(id)) {
				throw ex::activerecord("The generated id {} does not fit in a 64-bit integer", id);
			}
			if (id > 0) {
				attributes_[key] = static_cast<int64_t>(id);
			}
		} catch (const std::exception& e) {
			attributes_.erase(key);
			throw_inserted_without_key(e.what());
		} catch (...) {
			attributes_.erase(key);
			throw_inserted_without_key("The adapter failed to read the id");
		}
	}

	/** Stores the new row's key, not marked dirty. */
	void store_returned_key(statement& stmt, const std::string& key) {
		try {
			attributes_[key] = stmt.returned_key();
		} catch (const std::exception& e) {
			throw_inserted_without_key(e.what());
		} catch (...) {
			throw_inserted_without_key("The adapter failed to read the key");
		}
	}

	/**
	 * Validates the model.
	 *
	 * @return bool - true if passed validators otherwise false
	 */
	bool validate() {
		clear_errors();
		return !has_errors();
	}

	/**
	 * True if column is an automatically managed metadata column (created_at, updated_at, version) that this
	 * record tracks. The primary key is never managed, even if it has one of those names.
	 */
	bool manages(const std::string& column) const {
		return track_record_metadata_ && column != primary_key_ && attributes_.contains(column);
	}

	/**
	 * Sets created_at and updated_at timestamps if those attributes exist.
	 * Called automatically during insert().
	 */
	void set_timestamps_for_create() {
		datetime now{ datetime::now() };
		if (manages("created_at")) {
			attributes_["created_at"] = attribute(now);
			flag_dirty("created_at");
		}
		if (manages("updated_at")) {
			attributes_["updated_at"] = attribute(now);
			flag_dirty("updated_at");
		}
	}

	/**
	 * Sets updated_at timestamp if the attribute exists.
	 * Called automatically during update(). Does NOT touch created_at.
	 */
	void set_timestamps_for_update() {
		if (manages("updated_at")) {
			attributes_["updated_at"] = attribute(datetime::now());
			flag_dirty("updated_at");
		}
	}

	/**
	 * Initializes the version attribute to 1 if it exists.
	 * Called automatically during insert().
	 */
	void set_version_for_create() {
		if (manages("version")) {
			attributes_["version"] = attribute(static_cast<int64_t>(1));
			flag_dirty("version");
		}
	}

	static const std::map<std::string, std::string>& alias_attributes() {
		static const std::map<std::string, std::string> aliases{};
		return aliases;
	}

	ar::errors& mutable_errors() {
		if (!errors_) {
			errors_ = std::make_unique<ar::errors>();
		}
		return *errors_;
	}

	static const ar::errors& empty_errors() {
		static const ar::errors empty{};
		return empty;
	}

	// Per-instance metadata kept lightweight to reduce model footprint.
	config::connection_ptr connection_{}; // a reference to the database connection to use
	std::string_view table_name_{};		  // name of the database table (expected static lifetime)
	std::string_view primary_key_{};	  // name of primary key, default id
	attribute_map attributes_{};		  // values as column_name => value
	bool new_record_{ true };			  // whether this is a fresh copy not from database.
										  // Note: we could also test if the primary key is valid
	string_set dirty_{};				  // attributes that are dirty
	bool readonly_{ false };			  // no writing
	bool track_record_metadata_{ true };
	mutable std::unique_ptr<ar::errors> errors_{};
};

} // namespace ar
