#pragma once

#include <drogon/orm/DbClient.h>
#include <coroutine>
#include <memory>
#include <utility>

namespace magmapay::db {

// Awaitable commit for coroutine transactions (same pattern as BusinessDesk):
// resetting the transaction triggers Drogon's commit-on-destruction; the
// commit callback resumes the coroutine with success/failure.
//
// Ownership contract: callers MUST move their TransactionPtr in
// (std::move(tx)) — keeping a copy alive across the co_await leaves the
// transaction uncommitted forever (coroutine suspended, backend idle in
// transaction). After the move the caller's pointer is null; guard later
// tx->rollback() calls with `if (tx)`.
//
// Bind the awaitable to a NAMED variable (CommitTransaction c{...};
// co_await c;) rather than a prvalue temporary: with GCC, prvalue
// temporaries in a co_await expression are copied into the coroutine
// frame without proper move semantics, double-owning the shared_ptr
// (premature free / double-free under ASan). Named locals are constructed
// in place in the frame and are unaffected. The same rule applies to any
// heap-owning temporary (strings, optionals) passed to a co_awaited call:
// hoist it to a named local first.
//
// The result lives in heap state captured by the callback, so the
// callback never dereferences the awaitable itself.
struct CommitTransaction {
    std::shared_ptr<drogon::orm::Transaction> transaction;
    struct State {
        bool ok = false;
    };
    std::shared_ptr<State> state = std::make_shared<State>();

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> continuation) {
        auto tx = std::move(transaction);
        auto st = state;
        tx->setCommitCallback([st, continuation](bool ok) {
            st->ok = ok;
            continuation.resume();
        });
        // tx goes out of scope here; with the caller's reference moved
        // away this drops the last copy and drogon commits on destruction,
        // invoking the callback above with the outcome.
    }
    bool await_resume() const noexcept { return state->ok; }
};

}  // namespace magmapay::db
