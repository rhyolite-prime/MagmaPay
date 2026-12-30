cmake_minimum_required(VERSION 3.5)
project(MagmaPay_test CXX)

add_executable(${PROJECT_NAME} test_main.cc health_test.cc crypto_test.cc
               password_test.cc totp_test.cc gateway_contract_test.cc payment_test.cc
               payout_test.cc statement_test.cc settlement_test.cc phase7_test.cc phase8_test.cc phase9_test.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../controllers/HealthCtrl.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/Crypto.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/PasswordHasher.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/TotpService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/GatewayAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/ProviderHttp.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/paystack/PaystackAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/flutterwave/FlutterwaveAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/hubtel/HubtelAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/mtn/MtnMoMoAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/mock/MockGatewayAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/vodafone/VodafoneAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/airteltigo/AirtelTigoAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/ghipss/GhipssAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/card/CardPspAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/registry/GatewayRegistry.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../gateways/registry/GatewayRouter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/payments/PayoutService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/portal/StatementService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/settlement/ReconciliationService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/reporting/ReportingService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/audit/AuditService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/payments/BeneficiaryService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/payments/PaymentService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/ledger/LedgerService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/ApiKeyService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/webhooks/WebhookService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../integrations/erp/ErpAdapter.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/ScreeningMatcher.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/MonitoringRules.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/ReturnsCalc.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/KycPolicy.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/KycService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/ScreeningService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/PlatformConfig.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/MonitoringService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/SarService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/ReturnsService.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/compliance/ComplianceService.cc)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..
                                                  ${CMAKE_CURRENT_SOURCE_DIR}/../gateways)

# ##############################################################################
# If you include the drogon source code locally in your project, use this method
# to add drogon 
# target_link_libraries(${PROJECT_NAME} PRIVATE drogon)
#
# and comment out the following lines
target_link_libraries(${PROJECT_NAME} PRIVATE Drogon::Drogon)
target_link_libraries(${PROJECT_NAME} PRIVATE OpenSSL::Crypto)

ParseAndAddDrogonTests(${PROJECT_NAME})
