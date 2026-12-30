cmake_minimum_required(VERSION 3.5)
project(MagmaPay CXX)

# Custom file extension configuration
if(NOT DEFINED DEFAULT_SOURCE_EXTENSION)
    set(DEFAULT_SOURCE_EXTENSION "cc" CACHE STRING "Default source file extension (e.g., cc, cpp, cxx)")
endif()
if(NOT DEFINED DEFAULT_HEADER_EXTENSION)
    set(DEFAULT_HEADER_EXTENSION "h" CACHE STRING "Default header file extension (e.g., h, hpp, hxx)")
endif()

include(CheckIncludeFileCXX)

check_include_file_cxx(any HAS_ANY)
check_include_file_cxx(string_view HAS_STRING_VIEW)
check_include_file_cxx(coroutine HAS_COROUTINE)
# Drogon's coroutine API (drogon::Task/co_await) needs C++20 std::coroutine.
# Do NOT probe-select the standard: <coroutine> fails its feature test under
# the compiler-default gnu++17 mode, silently downgrading to C++17 and
# breaking every TU that includes drogon coroutine headers. Default to
# C++20 explicitly unless the user picked a standard.
if ("${CMAKE_CXX_STANDARD}" STREQUAL "")
    set(CMAKE_CXX_STANDARD 20)
endif ()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(${PROJECT_NAME} main.${DEFAULT_SOURCE_EXTENSION})

# ##############################################################################
# If you include the drogon source code locally in your project, use this method
# to add drogon
# add_subdirectory(drogon)
# target_link_libraries(${PROJECT_NAME} PRIVATE drogon)
#
# and comment out the following lines
find_package(Drogon CONFIG REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE Drogon::Drogon)

# Crypto (SHA-256/HMAC/PBKDF2/AES-GCM in core/auth)
find_package(OpenSSL REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE OpenSSL::Crypto)

# ##############################################################################

if (CMAKE_CXX_STANDARD LESS 17)
    message(FATAL_ERROR "c++17 or higher is required")
elseif (CMAKE_CXX_STANDARD LESS 20)
    message(STATUS "use c++17")
    add_compile_options(-fcoroutines)
else ()
    message(STATUS "use c++20")
endif ()

aux_source_directory(controllers CTL_SRC)
aux_source_directory(filters FILTER_SRC)
aux_source_directory(plugins PLUGIN_SRC)
aux_source_directory(models MODEL_SRC)
aux_source_directory(core CORE_SRC)
aux_source_directory(workers WORKER_SRC)
aux_source_directory(integrations INTEGRATION_SRC)
aux_source_directory(gateways GATEWAY_SRC)
aux_source_directory(gateways/registry GATEWAY_REGISTRY_SRC)
aux_source_directory(gateways/mtn MTN_GATEWAY_SRC)
aux_source_directory(gateways/mock MOCK_GATEWAY_SRC)
aux_source_directory(gateways/paystack PAYSTACK_GATEWAY_SRC)
aux_source_directory(gateways/flutterwave FLUTTERWAVE_GATEWAY_SRC)
aux_source_directory(gateways/hubtel HUBTEL_GATEWAY_SRC)
aux_source_directory(core/auth AUTH_SRC)
aux_source_directory(core/http HTTP_CORE_SRC)
aux_source_directory(core/merchants MERCHANT_SRC)
aux_source_directory(core/payments PAYMENT_SRC)
aux_source_directory(core/ledger LEDGER_SRC)
aux_source_directory(core/portal PORTAL_SRC)
aux_source_directory(core/settlement SETTLEMENT_SRC)
aux_source_directory(core/reporting REPORTING_SRC)
aux_source_directory(core/audit AUDIT_SRC)
aux_source_directory(core/webhooks WEBHOOK_SRC)
aux_source_directory(core/compliance COMPLIANCE_SRC)
aux_source_directory(core/ops OPS_SRC)
aux_source_directory(gateways/vodafone VODAFONE_GATEWAY_SRC)
aux_source_directory(gateways/airteltigo AIRTELTIGO_GATEWAY_SRC)
aux_source_directory(gateways/ghipss GHIPSS_GATEWAY_SRC)
aux_source_directory(gateways/card CARD_GATEWAY_SRC)
aux_source_directory(integrations/erp ERP_SRC)
# core/db and core/http are header-only beyond the aux glob above

drogon_create_views(${PROJECT_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/views
                    ${CMAKE_CURRENT_BINARY_DIR})
# use the following line to create views with namespaces.
# drogon_create_views(${PROJECT_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/views
#                     ${CMAKE_CURRENT_BINARY_DIR} TRUE)
# use the following line to create views with namespace CHANGE_ME prefixed
# and path namespaces.
# drogon_create_views(${PROJECT_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/views
#                     ${CMAKE_CURRENT_BINARY_DIR} TRUE CHANGE_ME)

target_include_directories(${PROJECT_NAME}
                           PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                   ${CMAKE_CURRENT_SOURCE_DIR}/models
                                   ${CMAKE_CURRENT_SOURCE_DIR}/gateways)
target_sources(${PROJECT_NAME}
               PRIVATE
               ${SRC_DIR}
               ${CTL_SRC}
               ${FILTER_SRC}
               ${PLUGIN_SRC}
               ${MODEL_SRC}
               ${CORE_SRC}
               ${WORKER_SRC}
               ${INTEGRATION_SRC}
               ${GATEWAY_SRC}
               ${GATEWAY_REGISTRY_SRC}
               ${AUTH_SRC}
               ${HTTP_CORE_SRC}
               ${MERCHANT_SRC}
               ${LEDGER_SRC}
               ${PORTAL_SRC}
               ${SETTLEMENT_SRC}
               ${REPORTING_SRC}
               ${AUDIT_SRC}
               ${WEBHOOK_SRC}
               ${COMPLIANCE_SRC}
               ${OPS_SRC}
               ${ERP_SRC}
               ${MTN_GATEWAY_SRC}
               ${MOCK_GATEWAY_SRC}
               ${PAYSTACK_GATEWAY_SRC}
               ${FLUTTERWAVE_GATEWAY_SRC}
               ${HUBTEL_GATEWAY_SRC}
               ${VODAFONE_GATEWAY_SRC}
               ${AIRTELTIGO_GATEWAY_SRC}
               ${GHIPSS_GATEWAY_SRC}
               ${CARD_GATEWAY_SRC}
               ${PAYMENT_SRC})
# ##############################################################################
# uncomment the following line for dynamically loading views
# set_property(TARGET ${PROJECT_NAME} PROPERTY ENABLE_EXPORTS ON)

# ##############################################################################

add_subdirectory(test)
