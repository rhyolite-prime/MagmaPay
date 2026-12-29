#pragma once

#include <drogon/orm/DbClient.h>
#include <coroutine>
#include <memory>
#include <utility>

namespace magmapay::db {

// Awaitable commit for coroutine transactions (same pattern as BusinessDesk):
// resetting the transaction triggers Drogon's commit-on-destruction; the
// commit callback resumes the coroutine with success/failure.
struct CommitTransaction {
    std::shared_ptr<drogon::orm::Transaction> transaction;
    bool committed = false;

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> continuation) {
        transaction->setCommitCallback(
            [this, continuation](bool ok) {
                committed = ok;
                continuation.resume();
            });
        transaction.reset();
    }
    bool await_resume() const noexcept { return committed; }
};

}  // namespace magmapay::db
