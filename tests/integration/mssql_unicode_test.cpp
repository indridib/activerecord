// ============================================================================
// mssql_unicode_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// SQL Server string parameters and results are UTF-16 (NVARCHAR). Each stored value is checked on the
// server as exact UTF-16LE bytes, independent of the collation and of the library's read path.
//

#include "test_adapters.h"

#include <activerecord/activerecord.h>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <string_view>

using namespace ar;
using namespace ar::test;

namespace {

// UTF-16LE hex of ASCII text: each character is one unit, low byte first.
std::string ascii_hex(std::string_view text) {
	std::string hex;
	for (const char c : text) {
		hex += std::format("{:02X}00", static_cast<unsigned char>(c));
	}
	return hex;
}

constexpr std::string_view emoji{ "\xF0\x9F\x98\x80" }; // U+1F600
constexpr std::string_view emoji_hex{ "3DD800DE" };		// D83D DE00

} // namespace

class MssqlUnicodeTest : public ::testing::Test {
  protected:
	void SetUp() override {
		conn_ = create_connection(AdapterType::MSSQL);
		conn_->query("IF OBJECT_ID('mssql_unicode', 'U') IS NOT NULL DROP TABLE mssql_unicode", {});
		conn_->query("CREATE TABLE mssql_unicode (id BIGINT IDENTITY(1,1) PRIMARY KEY, s NVARCHAR(MAX) NULL)", {});
		auto collation{ conn_->query("SELECT CONVERT(VARCHAR(128), DATABASEPROPERTYEX(DB_NAME(), 'Collation')) AS c") };
		attribute_map row;
		if (collation->fetch()) {
			collation->get_attributes(row);
			RecordProperty("collation", row["c"].as_string());
		}
	}

	void TearDown() override { conn_->query("DROP TABLE mssql_unicode", {}); }

	std::int64_t insert(const attribute& value) {
		conn_->query("INSERT INTO mssql_unicode (s) VALUES (?)", { value });
		return static_cast<std::int64_t>(conn_->insert_id());
	}

	attribute read(std::int64_t id) {
		auto stmt{ conn_->query("SELECT s FROM mssql_unicode WHERE id = ?", { attribute{ id } }) };
		attribute_map row;
		EXPECT_TRUE(stmt->fetch());
		stmt->get_attributes(row);
		return row["s"];
	}

	// True if the stored value is exactly these UTF-16LE bytes (hex, without 0x).
	bool stored_as(std::int64_t id, std::string_view hex) {
		const std::string sql{ std::format("SELECT CASE WHEN CONVERT(VARBINARY(MAX), s) = 0x{} AND DATALENGTH(s) = {} "
										   "THEN 1 ELSE 0 END AS ok FROM mssql_unicode WHERE id = ?",
										   hex, hex.size() / 2) };
		auto stmt{ conn_->query(sql, { attribute{ id } }) };
		attribute_map row;
		if (!stmt->fetch()) {
			return false;
		}
		stmt->get_attributes(row);
		return row["ok"].as_integer() == 1;
	}

	void expect_round_trip(const std::string& value, std::string_view hex) {
		const std::int64_t id{ insert(attribute{ value }) };
		const attribute stored{ read(id) };
		ASSERT_FALSE(stored.is_null());
		EXPECT_EQ(value, stored.as_string());
		EXPECT_TRUE(stored_as(id, hex)) << hex.substr(0, 64);
	}

	std::int64_t row_count() {
		auto stmt{ conn_->query("SELECT COUNT_BIG(*) AS n FROM mssql_unicode") };
		attribute_map row;
		EXPECT_TRUE(stmt->fetch());
		stmt->get_attributes(row);
		return row["n"].as_integer();
	}

	std::shared_ptr<connection> conn_{};
};

TEST_F(MssqlUnicodeTest, NonAsciiTextRoundTrips) {
	expect_round_trip("\xC3\xA9", "E900");									   // é
	expect_round_trip("\xC3\xB1", "F100");									   // ñ
	expect_round_trip("\xE6\xBC\xA2\xE5\xAD\x97", "226F575B");				   // 漢字
	expect_round_trip(std::string{ emoji }, emoji_hex);						   // two UTF-16 units
	expect_round_trip("a\xC3\xA9" + std::string{ emoji }, "6100E9003DD800DE"); // mixed widths
}

TEST_F(MssqlUnicodeTest, EmptyStringAndNull) {
	expect_round_trip("", "");
	EXPECT_TRUE(read(insert(attribute{})).is_null());
}

TEST_F(MssqlUnicodeTest, BoundedAndMaxParameters) {
	const std::string bounded(4000, 'a'); // the longest NVARCHAR(n) parameter
	const std::string unbounded(4001, 'b');
	expect_round_trip(bounded, ascii_hex(bounded));
	expect_round_trip(unbounded, ascii_hex(unbounded));
}

TEST_F(MssqlUnicodeTest, SurrogatePairAcrossReadChunks) {
	// A read chunk holds 1023 units: the high surrogate is its last unit, the low one starts the next chunk.
	const std::string prefix(1022, 'x');
	expect_round_trip(prefix + std::string{ emoji }, ascii_hex(prefix) + std::string{ emoji_hex });
}

TEST_F(MssqlUnicodeTest, EmbeddedNulIsKept) {
	expect_round_trip(std::string{ "a\0b", 3 }, "610000006200");
}

TEST_F(MssqlUnicodeTest, InvalidUtf8ThrowsAndWritesNothing) {
	const std::int64_t before{ row_count() };
	for (const std::string_view invalid : {
			 std::string_view{ "\xC3" },			// truncated
			 std::string_view{ "\xC0\xAF" },		// overlong
			 std::string_view{ "\xED\xA0\x80" },	// encoded surrogate
			 std::string_view{ "\xF4\x90\x80\x80" } // above U+10FFFF
		 }) {
		EXPECT_THROW(insert(attribute{ std::string{ invalid } }), ex::activerecord);
	}
	EXPECT_EQ(before, row_count());
}
