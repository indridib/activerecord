# ==============================================================================
# tests/CMakeLists.txt
#
# SPDX-FileCopyrightText: 2020-2026 Indridi Bjornsson
# SPDX-License-Identifier: MIT
# See file LICENSE for details
#
# GoogleTest-based testing for ActiveRecord library
# ==============================================================================

include(FetchContent)
include(${PROJECT_SOURCE_DIR}/cmake/Sanitizers.cmake)

# Download GoogleTest automatically
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.14.0
  GIT_SHALLOW    TRUE
)

# For Windows static runtime (/MT): ensure GoogleTest uses the same CRT.
set(gtest_force_shared_crt OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(googletest)

# Enable GoogleTest's CMake integration
include(GoogleTest)

# ==============================================================================
# Unit Tests
# ==============================================================================

add_executable(unit_tests
  unit/attribute_test.cpp
  unit/connection_factory_test.cpp
  unit/connection_url_test.cpp
  unit/datetime_test.cpp
  unit/model_test.cpp
  unit/model_size_test.cpp
  unit/sql_builder_test.cpp
  unit/config_test.cpp
  unit/sql_injection_test.cpp
  unit/typed_model_test.cpp
  unit/transaction_test.cpp
  unit/validation_test.cpp
  unit/schema_test.cpp
  unit/parse_number_test.cpp
  unit/query_chaining_test.cpp
  unit/ddl_test.cpp
  unit/relations_test.cpp
  unit/callbacks_test.cpp
  unit/windows_h_test.cpp
)

target_link_libraries(unit_tests PRIVATE
  activerecord::activerecord
  GTest::gtest_main
)

# Apply same warning settings as main library
if(COMMAND ar_set_default_warnings)
  ar_set_default_warnings(unit_tests)
endif()
if(COMMAND ar_enable_sanitizers)
  ar_enable_sanitizers(unit_tests)
endif()

# Add a single test that runs all unit tests
add_test(NAME AllUnitTests COMMAND unit_tests)

# ==============================================================================
# Integration Tests (require at least one database adapter)
# ==============================================================================

if(AR_SQLITE OR AR_MYSQL OR AR_POSTGRES OR AR_MSSQL)
  # Parameterized over every enabled adapter (see integration/test_adapters.h)
  set(INTEGRATION_TEST_SOURCES
    integration/adapter_tests.cpp
    integration/database_operations_test.cpp
    integration/datetime_integration_test.cpp
    integration/ddl_integration_test.cpp
    integration/relations_integration_test.cpp
    integration/callbacks_integration_test.cpp
    integration/quoting_integration_test.cpp
    integration/transaction_integration_test.cpp
  )

  # SQLite-specific adapter tests
  if(AR_SQLITE)
    list(APPEND INTEGRATION_TEST_SOURCES
      integration/sqlite_adapter_test.cpp
    )
  endif()

  # SQL Server Unicode tests
  if(AR_MSSQL)
    list(APPEND INTEGRATION_TEST_SOURCES
      integration/mssql_unicode_test.cpp
    )
  endif()

  add_executable(integration_tests ${INTEGRATION_TEST_SOURCES})

  target_link_libraries(integration_tests PRIVATE
    activerecord::activerecord
    GTest::gtest_main
  )

  if(COMMAND ar_set_default_warnings)
    ar_set_default_warnings(integration_tests)
  endif()
  if(COMMAND ar_enable_sanitizers)
    ar_enable_sanitizers(integration_tests)
  endif()

  # Add a single test that runs all integration tests
  add_test(NAME AllIntegrationTests COMMAND integration_tests)
else()
  message(STATUS "No database adapters enabled; skipping integration tests")
endif()
