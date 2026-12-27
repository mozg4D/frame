#pragma once

#include "editor/author_contract.hpp"
#include "scene/scene_store.hpp"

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

inline void authorCopyCapacity(void (*check)(bool, const char*)) {
    SceneStore scene;
    EntityCreateDesc d{};
    d.kind = EntityKind::Group;
    d.name = "Parent";
    const EntityId parent = scene.createEntity(d);
    d.parent = parent;
    d.name = "Child";
    const EntityId child = scene.createEntity(d);
    scene.selectSingle(parent);
    const EntityId roots[] = {parent};
    auto& store = scene.authorData();
    AuthorEnvelope one;
    one.retired.insert(Guid128{1, 3}.toHex());
    for (u64 i = 1; i <= 4092; ++i) {
        const Guid128 deleted{i, 2};
        store.restoreEnvelope(deleted, one);
        store.eraseOwner(deleted);
    }
    one.replayLimit = 1;
    for (EntityId id : {parent, child}) store.restoreEnvelope(scene.guids()[scene.toDense(id)], one);

    if (!scene.beginAtomicBatch(1)) return check(false, "Begin provisional Duplicate");
    const auto staged = scene.duplicateEntities(roots);
    const bool rolledBack = scene.rollbackAtomicBatch();
    check(staged.size() == 1 && rolledBack && scene.count() == 2 && scene.selectedEntity() == parent &&
          store.reservedOwners() == 4094 && !scene.undoDepth(),
          "Atomic rollback releases both unpublished owners and preserves selection");

    const auto created = scene.duplicateEntities(roots);
    if (created.size() != 1) return check(false, "Duplicate with two free namespaces");
    const Guid128 copy = scene.guids()[scene.toDense(created.front())];
    check(scene.count() == 4 && store.reservedOwners() == 4096 && store.find(copy) &&
          store.find(copy)->replayLimit == kInvalidU32 && store.find(copy)->retired == one.retired,
          "Duplicate preserves tombstones but starts an independent history");
    check(scene.undo() && scene.count() == 2 && scene.selectedEntity() == parent &&
          store.reservedOwners() == 4096 && !store.find(copy) && store.hasReservations(copy),
          "Undo of a committed Duplicate preserves both reservations");
    const auto generation = store.globalCasGeneration();
    std::string error;
    check(scene.duplicateEntities(roots, true, &error).empty() && !error.empty() &&
          scene.count() == 2 && scene.selectedEntity() == parent &&
          generation == store.globalCasGeneration() && !scene.undoDepth() && scene.redoDepth() == 1,
          "Rejected Duplicate leaves pending Redo, owners and selection unchanged");
    check(scene.redo() && scene.count() == 4 && scene.selectedEntity() == scene.findByGuid(copy) &&
          store.reservedOwners() == 4096 && store.find(copy) && store.find(copy)->retired == one.retired,
          "Redo reuses the original owner pair without double charging");
    const EntityId restored[] = {scene.findByGuid(copy)};
    check(scene.deleteEntitiesWithUndo(restored, true) && !store.find(copy) && store.hasReservations(copy) &&
          scene.undo() && store.find(copy) && store.reservedIds() == 4096,
          "Delete and Undo restore a retired-only hierarchy at the exact ledger boundary");
}

} // namespace frame::tests
