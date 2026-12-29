// ============================================================================
// attribute_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// Unit tests for the attribute class
//

#include <activerecord/activerecord.h>
#include <activerecord/attribute.h>
#include <activerecord/datetime.h>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>
#include <variant>

using namespace ar;

// ==============================================================================
// Type Construction Tests
// ==============================================================================

TEST(AttributeTest, ConstructNull) {
	attribute attr;
	EXPECT_EQ(type_null, attr.type());
	EXPECT_TRUE(attr.is_null());
}

TEST(AttributeTest, ConstructNullptr) {
	attribute attr(nullptr);
	EXPECT_EQ(type_null, attr.type());
	EXPECT_TRUE(attr.is_null());
}

TEST(AttributeTest, ConstructInteger) {
	attribute attr(42);
	EXPECT_EQ(type_integer, attr.type());
	EXPECT_FALSE(attr.is_null());
	EXPECT_EQ(42, attr.as_integer());
}

TEST(AttributeTest, ConstructInt64) {
	int64_t value = 9223372036854775807LL;
	attribute attr(value);
	EXPECT_EQ(type_integer, attr.type());
	EXPECT_EQ(value, attr.as_integer());
}

TEST(AttributeTest, ConstructBool) {
	attribute attr_true(true);
	EXPECT_EQ(type_bool, attr_true.type());
	EXPECT_TRUE(attr_true.as_bool());

	attribute attr_false(false);
	EXPECT_EQ(type_bool, attr_false.type());
	EXPECT_FALSE(attr_false.as_bool());
}

TEST(AttributeTest, BoolsAndNumbersConvertWhenNothingIsLost) {
	EXPECT_FALSE(attribute(0).as_bool());
	EXPECT_TRUE(attribute(1).as_bool());
	EXPECT_TRUE(attribute(-1).as_bool());
	EXPECT_TRUE(attribute(std::int64_t{ 1 } << 32).as_bool());
	EXPECT_FALSE(attribute(0.0).as_bool());
	EXPECT_TRUE(attribute(0.5).as_bool());

	EXPECT_EQ(1, attribute(true).as_integer());
	EXPECT_EQ(0, attribute(false).as_integer());
	EXPECT_EQ(5, attribute(5.0).as_integer());
	EXPECT_EQ(std::numeric_limits<std::int64_t>::min(), attribute(-0x1p63).as_integer());

	EXPECT_DOUBLE_EQ(1.0, attribute(true).as_real());
	EXPECT_DOUBLE_EQ(0.0, attribute(false).as_real());
	EXPECT_DOUBLE_EQ(-5.0, attribute(-5).as_real());
}

TEST(AttributeTest, NumericGettersRejectOtherValues) {
	for (const attribute& value : { attribute(), attribute("1"), attribute(datetime{ 2024, 6, 15 }) }) {
		SCOPED_TRACE(value.to_string());
		EXPECT_THROW((void)value.as_bool(), std::bad_variant_access);
		EXPECT_THROW((void)value.as_integer(), std::bad_variant_access);
		EXPECT_THROW((void)value.as_real(), std::bad_variant_access);
	}
	for (const double value : { 2.5, 0x1p63, std::numeric_limits<double>::quiet_NaN() }) {
		EXPECT_THROW((void)attribute(value).as_integer(), std::bad_variant_access) << value;
	}
}

TEST(AttributeTest, ConstructDouble) {
	attribute attr(1.23456);
	EXPECT_EQ(type_decimal, attr.type());
	EXPECT_DOUBLE_EQ(1.23456, attr.as_real());
}

TEST(AttributeTest, ConstructString) {
	std::string str = "Hello, World!";
	attribute attr(str);
	EXPECT_EQ(type_string, attr.type());
	EXPECT_EQ(str, attr.as_string());
}

TEST(AttributeTest, ConstructCString) {
	attribute attr("C String");
	EXPECT_EQ(type_string, attr.type());
	EXPECT_EQ("C String", attr.as_string());
}

TEST(AttributeTest, ConstructDate) {
	std::time_t now = std::time(nullptr);
	datetime dt{ now };
	attribute attr{ dt };
	EXPECT_EQ(type_date, attr.type());
	EXPECT_EQ(now, attr.as_date().timestamp());
}

// ==============================================================================
// Type Conversion Tests
// ==============================================================================

TEST(AttributeTest, IntegerToString) {
	attribute attr(123);
	EXPECT_EQ("123", attr.to_string());
}

TEST(AttributeTest, DoubleToString) {
	EXPECT_EQ("3.14", attribute(3.14).to_string());
	EXPECT_EQ("1.234567891", attribute(1.234567891).to_string());
	EXPECT_EQ("1e-10", attribute(1e-10).to_string());
	EXPECT_EQ("-0.5", attribute(-0.5).to_string());
}

TEST(AttributeTest, DoubleSerializesWithFullPrecision) {
	const attribute_map attrs{ { "value", 1.234567891 } };
	EXPECT_EQ(R"({"value": 1.234567891})", to_json_string(attrs));
	EXPECT_NE(std::string::npos, to_xml_string(attrs, "item").find("<value>1.234567891</value>"));
}

TEST(AttributeTest, BoolToString) {
	attribute attr_true(true);
	EXPECT_EQ("1", attr_true.to_string());

	attribute attr_false(false);
	EXPECT_EQ("0", attr_false.to_string());
}

TEST(AttributeTest, StringToString) {
	attribute attr("test string");
	EXPECT_EQ("test string", attr.to_string());
}

TEST(AttributeTest, NullToString) {
	attribute attr;
	EXPECT_EQ("", attr.to_string());
}

// ==============================================================================
// as_numeric() Tests
// ==============================================================================

TEST(AttributeTest, IntegerAsNumeric) {
	attribute attr(42);
	EXPECT_EQ(42, attr.as_numeric());
}

TEST(AttributeTest, DoubleAsNumeric) {
	attribute attr(3.7);
	EXPECT_EQ(3, attr.as_numeric()); // Truncates to int64_t
}

TEST(AttributeTest, BoolAsNumeric) {
	attribute attr_true(true);
	EXPECT_EQ(1, attr_true.as_numeric());

	attribute attr_false(false);
	EXPECT_EQ(0, attr_false.as_numeric());
}

TEST(AttributeTest, NullAsNumeric) {
	attribute attr;
	EXPECT_EQ(0, attr.as_numeric());
}

TEST(AttributeTest, StringAsNumeric) {
	attribute attr("12345");
	EXPECT_EQ(12345, attr.as_numeric());
}

TEST(AttributeTest, InvalidStringAsNumericThrows) {
	attribute attr("not a number");
	EXPECT_THROW(attr.as_numeric(), std::invalid_argument);
}

TEST(AttributeTest, EmptyStringAsNumericThrows) {
	attribute attr(""); // Creates empty string
	EXPECT_THROW(attr.as_numeric(), std::invalid_argument);
}

// ==============================================================================
// JSON Serialization Tests
// ==============================================================================

TEST(AttributeTest, AttributeMapToJson) {
	attribute_map attrs;
	attrs["id"] = 1;
	attrs["name"] = "John Doe";
	attrs["age"] = 30;
	attrs["active"] = true;
	attrs["score"] = 95.5;

	std::string json = to_json_string(attrs);

	// Verify it contains the expected fields
	EXPECT_NE(std::string::npos, json.find("\"id\""));
	EXPECT_NE(std::string::npos, json.find("\"name\""));
	EXPECT_NE(std::string::npos, json.find("\"John Doe\""));
	EXPECT_NE(std::string::npos, json.find("true"));
}

TEST(AttributeTest, AttributeMapToJsonWithOnly) {
	attribute_map attrs;
	attrs["id"] = 1;
	attrs["name"] = "John";
	attrs["email"] = "john@example.com";

	string_vector only = { "id", "name" };
	std::string json = to_json_string(attrs, only);

	EXPECT_NE(std::string::npos, json.find("\"id\""));
	EXPECT_NE(std::string::npos, json.find("\"name\""));
	EXPECT_EQ(std::string::npos, json.find("email")); // Should not be included
}

TEST(AttributeTest, AttributeMapToJsonWithExclude) {
	attribute_map attrs;
	attrs["id"] = 1;
	attrs["name"] = "John";
	attrs["password"] = "secret";

	string_set exclude = { "password" };
	std::string json = to_json_string(attrs, {}, exclude);

	EXPECT_NE(std::string::npos, json.find("\"id\""));
	EXPECT_NE(std::string::npos, json.find("\"name\""));
	EXPECT_EQ(std::string::npos, json.find("password")); // Should be excluded
}

TEST(AttributeTest, AttributeMapToJsonEscapesSpecialCharacters) {
	attribute_map attrs;
	attrs["name"] = "A\n\"B\"\\C";

	std::string json = to_json_string(attrs);

	EXPECT_NE(std::string::npos, json.find("\"name\""));
	EXPECT_NE(std::string::npos, json.find("A\\n\\\"B\\\"\\\\C"));
}

// ==============================================================================
// XML Serialization Tests
// ==============================================================================

TEST(AttributeTest, AttributeMapToXml) {
	attribute_map attrs;
	attrs["id"] = 1;
	attrs["name"] = "John Doe";

	std::string xml = to_xml_string(attrs, "user");

	EXPECT_NE(std::string::npos, xml.find("<user>"));
	EXPECT_NE(std::string::npos, xml.find("</user>"));
	EXPECT_NE(std::string::npos, xml.find("<id>1</id>"));
	EXPECT_NE(std::string::npos, xml.find("<name>John Doe</name>"));
}

TEST(AttributeTest, AttributeMapToXmlWithExclude) {
	attribute_map attrs;
	attrs["id"] = 1;
	attrs["name"] = "John";
	attrs["password"] = "secret";

	string_set exclude = { "password" };
	std::string xml = to_xml_string(attrs, "user", {}, exclude);

	EXPECT_NE(std::string::npos, xml.find("<id>1</id>"));
	EXPECT_EQ(std::string::npos, xml.find("password")); // Should be excluded
}

TEST(AttributeTest, AttributeMapToXmlEscapesSpecialCharacters) {
	attribute_map attrs;
	attrs["name"] = "a<&\"'b";

	std::string xml = to_xml_string(attrs, "user");

	EXPECT_NE(std::string::npos, xml.find("<name>"));
	EXPECT_NE(std::string::npos, xml.find("a&lt;&amp;&quot;&apos;b"));
}

// ==============================================================================
// Edge Cases
// ==============================================================================

TEST(AttributeTest, EmptyString) {
	attribute attr("");
	EXPECT_EQ(type_string, attr.type());
	EXPECT_EQ("", attr.as_string());
}

TEST(AttributeTest, NegativeInteger) {
	attribute attr(-42);
	EXPECT_EQ(type_integer, attr.type());
	EXPECT_EQ(-42, attr.as_integer());
}

TEST(AttributeTest, ZeroInteger) {
	attribute attr(0);
	EXPECT_EQ(type_integer, attr.type());
	EXPECT_EQ(0, attr.as_integer());
}

TEST(AttributeTest, ZeroDouble) {
	attribute attr(0.0);
	EXPECT_EQ(type_decimal, attr.type());
	EXPECT_DOUBLE_EQ(0.0, attr.as_real());
}

TEST(AttributeTest, AsNumericThrowsForDoublesOutsideInt64) {
	EXPECT_THROW((void)attribute{ std::numeric_limits<double>::quiet_NaN() }.as_numeric(), std::out_of_range);
	EXPECT_THROW((void)attribute{ 0x1p63 }.as_numeric(), std::out_of_range);
	EXPECT_THROW((void)attribute{ std::numeric_limits<double>::infinity() }.as_numeric(), std::out_of_range);
}

TEST(AttributeTest, AsNumericConvertsDoublesAtTheInt64Limits) {
	EXPECT_EQ(std::numeric_limits<std::int64_t>::min(), attribute{ -0x1p63 }.as_numeric());
	const double below{ std::nextafter(0x1p63, 0.0) };
	EXPECT_EQ(static_cast<std::int64_t>(below), attribute{ below }.as_numeric());
	EXPECT_EQ(std::int64_t{ 9223372036854774784 }, attribute{ below }.as_numeric());
	EXPECT_EQ(-2, attribute{ -2.7 }.as_numeric());
}
