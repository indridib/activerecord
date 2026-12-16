// ============================================================================
// windows_h_test.cpp
//
// SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
// SPDX-License-Identifier: MIT
// See file LICENSE for details
//
// The public headers compile after <windows.h> without NOMINMAX, so its min and
// max macros are active. Keep <windows.h> the first include.
//

#ifdef _WIN32
#include <windows.h>
#if !defined(min) || !defined(max)
#error "windows.h must define the min and max macros here; is NOMINMAX defined?"
#endif
#endif

#include <activerecord/activerecord.h>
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
#include <gtest/gtest.h>

TEST(WindowsHeaderTest, PublicHeadersCompileAfterWindowsH) {
	SUCCEED();
}
