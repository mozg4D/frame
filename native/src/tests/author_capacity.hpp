#pragma once

#include "editor/author_contract.hpp"
#include "scene/scene_data.hpp"

namespace frame::tests {

inline void authorHistoryCapacity(void (*check)(bool, const char*)) {
    using namespace editor::author;
    const auto record = [](u64 id) {
        AuthorRecord r{};
        r.id = Guid128{id, 1}.toHex();
        r.kind = "source";
        r.format = "text";
        r.payload = "inert";
        return r;
    };
    const auto tombstones = [](u64 count) {
        AuthorEnvelope env{};
        for (u64 i = 0; i < count; ++i) env.retired.insert(Guid128{i, 2}.toHex());
        return env;
    };
    const auto old = record(1), fresh = record(2), extra = record(3);
    const Guid128 owner{10, 1};
    std::string error;

    auto before = tombstones(4095);
    before.records.emplace(old.id, old);
    auto after = before;
    after.records.emplace(fresh.id, fresh);
    check(preflightAuthorTransition(before, after, error) == AuthorStatus::Ok,
          "G21-01 one new ID fits with 4095 retired and one existing live ID");
    auto later = after;
    later.records.emplace(extra.id, extra);
    check(preflightAuthorTransition(after, later, error) == AuthorStatus::LimitExceeded,
          "G21-01 a second addition must not invalidate the first inverse");
    AuthorDataStore store;
    store.restoreEnvelope(owner, after);
    restoreAuthorHistory(store, owner, before);
    const auto* undone = store.find(owner);
    check(undone && undone->records.size() == 1 && undone->retired.size() == 4096 &&
          undone->retired.contains(fresh.id) && store.reservedIds() == 4097,
          "G21-01 the inverse retires exactly the fresh ID");
    store.eraseOwner(owner);
    store.clearReplayLimits();
    check(store.empty() && store.hasReservations(owner) && store.reservedIds() == 4097,
          "Deleting the owner and clearing history preserve all reservations");
    store.restoreEnvelope(owner, before);
    const auto* restored = store.find(owner);
    check(restored && restored->retired.contains(fresh.id) && !store.replace(owner, fresh),
          "An older restored owner cannot silently reuse a later ID");
    restoreAuthorHistory(store, owner, after);
    const auto* redone = store.find(owner);
    check(redone && redone->records.contains(fresh.id) && !redone->retired.contains(fresh.id) &&
          store.reservedIds() == 4097, "Redo revives the original record without double charging");
    store.clear();
    check(store.reservedIds() == 0 && store.reservedOwners() == 0 && store.replace(owner, fresh),
          "Document replacement starts a fresh ledger");

    const auto one = tombstones(1);
    const AuthorEnvelope* additions[] = {&one, &one};
    store.clear();
    for (u64 i = 0; i < 4095; ++i) store.restoreEnvelope({i + 1, 3}, one);
    check(preflightAuthorLedger(store, {}, nullptr, additions, error) == AuthorStatus::LimitExceeded &&
          store.reservedOwners() == 4095 && !store.hasReservations({}),
          "Two-owner transfer at 4095 owners refuses without a partial allocation");
    check(preflightAuthorLedger(store, {}, &one, {}, error) == AuthorStatus::Ok,
          "The root can use the last namespace");
    store.restoreEnvelope({}, one);
    store.eraseOwner({1, 3});
    check(!store.replace(owner, fresh) && store.reservedOwners() == 4096,
          "Deleting one of 4096 owners does not release its namespace");

    store.clear();
    const auto full = tombstones(4096);
    for (u64 i = 0; i < 15; ++i) store.restoreEnvelope({i + 1, 4}, full);
    store.restoreEnvelope(owner, before);
    auto changed = before;
    changed.records.at(old.id).name = "edited";
    check(store.reservedIds() == 65536 && preflightAuthorLedger(store, owner, &changed, {}, error) == AuthorStatus::Ok,
          "An existing record can change at the document ID limit");
    const auto generation = store.globalCasGeneration();
    check(preflightAuthorLedger(store, owner, &after, {}, error) == AuthorStatus::LimitExceeded &&
          !store.replace(owner, fresh) && store.reservedIds() == 65536 && store.globalCasGeneration() == generation,
          "A fresh ID at 65536 is refused without invalidating observers");
    store.discardOwner({1, 4});
    check(store.reservedIds() == 61440 && store.reservedOwners() == 15 &&
          preflightAuthorLedger(store, owner, &after, {}, error) == AuthorStatus::Ok,
          "Cancelling an unpublished owner releases only that provisional allocation");
}

} // namespace frame::tests
