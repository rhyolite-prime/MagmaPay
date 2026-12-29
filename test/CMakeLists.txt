cmake_minimum_required(VERSION 3.5)
project(MagmaPay_test CXX)

add_executable(${PROJECT_NAME} test_main.cc health_test.cc crypto_test.cc
               password_test.cc totp_test.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../controllers/HealthCtrl.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/Crypto.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/PasswordHasher.cc
               ${CMAKE_CURRENT_SOURCE_DIR}/../core/auth/TotpService.cc)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ##############################################################################
# If you include the drogon source code locally in your project, use this method
# to add drogon 
# target_link_libraries(${PROJECT_NAME} PRIVATE drogon)
#
# and comment out the following lines
target_link_libraries(${PROJECT_NAME} PRIVATE Drogon::Drogon)
target_link_libraries(${PROJECT_NAME} PRIVATE OpenSSL::Crypto)

ParseAndAddDrogonTests(${PROJECT_NAME})
