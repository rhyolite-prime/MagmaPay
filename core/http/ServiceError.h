#pragma once

#include <drogon/HttpResponse.h>
#include <exception>
#include <string>
#include <utility>

namespace magmapay {

// Domain/service error carrying an HTTP status + stable error code.
// Controllers catch ApiError and render the standard envelope.
struct ApiError : public std::exception {
    drogon::HttpStatusCode status;
    std::string code;
    std::string message;

    ApiError(drogon::HttpStatusCode status_, std::string code_, std::string message_)
        : status(status_), code(std::move(code_)), message(std::move(message_)) {}

    const char* what() const noexcept override { return message.c_str(); }

    static ApiError badRequest(const std::string& code, const std::string& msg) {
        return {drogon::k400BadRequest, code, msg};
    }
    static ApiError unauthorized(const std::string& code, const std::string& msg) {
        return {drogon::k401Unauthorized, code, msg};
    }
    static ApiError forbidden(const std::string& code, const std::string& msg) {
        return {drogon::k403Forbidden, code, msg};
    }
    static ApiError notFound(const std::string& code, const std::string& msg) {
        return {drogon::k404NotFound, code, msg};
    }
    static ApiError conflict(const std::string& code, const std::string& msg) {
        return {drogon::k409Conflict, code, msg};
    }
    static ApiError tooMany(const std::string& code, const std::string& msg) {
        return {drogon::k429TooManyRequests, code, msg};
    }
    static ApiError badGateway(const std::string& code, const std::string& msg) {
        return {drogon::k502BadGateway, code, msg};
    }
    static ApiError unavailable(const std::string& code, const std::string& msg) {
        return {drogon::k503ServiceUnavailable, code, msg};
    }
};

}  // namespace magmapay
