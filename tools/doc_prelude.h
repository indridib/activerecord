// ============================================================================
// doc_prelude.h
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Included before each documentation example that has no marker (see tools/check_doc_examples.py): the public
// headers, the sample models the docs use, and the objects that examples continue from earlier ones (declared
// only: the examples are compiled, never run). Not part of the library.
//

#pragma once

#include <activerecord/activerecord.h>
#include <activerecord/adapters/mssql_adapter.h>
#include <activerecord/adapters/mysql_adapter.h>
#include <activerecord/adapters/postgres_adapter.h>
#include <activerecord/adapters/sqlite_adapter.h>
#include <activerecord/attribute.h>
#include <activerecord/config.h>
#include <activerecord/connection.h>
#include <activerecord/connection_factory.h>
#include <activerecord/datetime.h>
#include <activerecord/errors.h>
#include <activerecord/hooks.h>
#include <activerecord/model.h>
#include <activerecord/relations.h>
#include <activerecord/schema.h>
#include <activerecord/sql_builder.h>
#include <activerecord/transaction.h>
#include <activerecord/typed_model.h>
#include <activerecord/validations.h>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <vector>

// The users table of the docs, with every member an example uses.
struct User : ar::typed_model<User> {
	static constexpr auto table_name{ "users" };
	static constexpr auto primary_key{ "id" };

	enum class Status : int { pending = 0, active = 1, disabled = 2 };

	std::int64_t id{};
	std::string name{};
	std::string email{};
	std::optional<std::string> nickname{};
	int age{};
	bool active{};
	std::string role{};
	Status account_status{ Status::pending };
	ar::datetime created_at{};
	ar::datetime updated_at{};
	std::int64_t version{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&User::id>("id"), ar::col<&User::name>("name"), ar::col<&User::email>("email"),
						   ar::col<&User::nickname>("nickname"), ar::col<&User::age>("age"),
						   ar::col<&User::active>("active"), ar::col<&User::role>("role"),
						   ar::col<&User::account_status>("account_status"), ar::col<&User::created_at>("created_at"),
						   ar::col<&User::updated_at>("updated_at"), ar::col<&User::version>("version"));
	}
};

// Author, Book and Profile of Creating Tables (tables.md), with the accessors of Relationships (models.md).
struct Book;
struct Profile;

struct Author : ar::typed_model<Author> {
	static constexpr auto table_name{ "authors" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::string name{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&Author::id>("id"), ar::col<&Author::name>("name").limit(100));
	}

	ar::query<Book> books() const;
	std::optional<Profile> profile() const;
};

struct Book : ar::typed_model<Book> {
	static constexpr auto table_name{ "books" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::string title{};
	std::optional<std::string> summary{};
	double price{};
	std::int64_t author_id{};
	std::optional<std::int64_t> editor_id{};

	static constexpr auto columns() {
		return ar::columns(
			ar::col<&Book::id>("id"), ar::col<&Book::title>("title").limit(200).index(),
			ar::col<&Book::summary>("summary").text(), ar::col<&Book::price>("price").decimal(10, 2).default_value(0),
			ar::col<&Book::author_id>("author_id").references<Author>().on_delete(ar::fk_action::cascade),
			ar::col<&Book::editor_id>("editor_id"));
	}

	std::optional<Author> author() const { return ar::belongs_to<&Book::author_id>(*this); }
	std::optional<Author> editor() const { return ar::belongs_to<&Book::editor_id, Author>(*this); }
};

struct Profile : ar::typed_model<Profile> {
	static constexpr auto table_name{ "profiles" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::int64_t author_id{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&Profile::id>("id"),
						   ar::col<&Profile::author_id>("author_id").references<Author>().unique());
	}
};

inline ar::query<Book> Author::books() const {
	return ar::has_many<&Book::author_id>(*this);
}
inline std::optional<Profile> Author::profile() const {
	return ar::has_one<&Profile::author_id>(*this);
}

// The accounts of the transaction example.
struct Account : ar::typed_model<Account> {
	static constexpr auto table_name{ "accounts" };
	static constexpr auto primary_key{ "id" };

	std::int64_t id{};
	std::int64_t balance{};

	static constexpr auto columns() {
		return ar::columns(ar::col<&Account::id>("id"), ar::col<&Account::balance>("balance"));
	}
};

// Objects that examples use without declaring them, as if from an earlier example.
extern User user;
extern Author author;
extern ar::datetime dt;
