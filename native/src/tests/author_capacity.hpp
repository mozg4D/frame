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
    using Ledger = author_rules::ReservationLedger;
    Ledger usage{4095, 65535};
    check(usage.admit(0, 1) == Ledger::Status::Ok && usage.owners == 4096 && usage.ids == 65536,
          "Ledger admits both exact document boundaries");
    check(usage.admit(1, 1) == Ledger::Status::Ok && usage.admit(1, 2) == Ledger::Status::DocumentLimit &&
          usage.admit(1, 0) == Ledger::Status::Conflict && usage.ids == 65536,
          "Ledger rejects shrinking a live set and does not charge failed additions");
    usage.exchange(1, 0);
    check(usage.owners == 4095 && usage.ids == 65535 && usage.admit(0, 4609) == Ledger::Status::OwnerLimit,
          "Rollback releases a provisional owner and checks per-owner capacity first");
    Ledger empty;
    check(empty.admit(0, 4608) == Ledger::Status::Ok && empty.owners == 1 &&
          empty.admit(4608, 4609) == Ledger::Status::OwnerLimit && empty.ids == 4608,
          "One full owner can hold live IDs and tombstones without consuming another namespace");

    const auto old = record(1), fresh = record(2), extra = record(3);
    const Guid128 owner{10, 1};
    std::string error;

    auto before = tombstones(4095);
    before.records.emplace(old.id, old);
    auto after = before;
    after.records.emplace(fresh.id, fresh);
    u32 bound = kInvalidU32;
    check(preflightAuthorTransition(before, after, error, bound) == AuthorStatus::Ok,
          "G21-01 one new ID fits with 4095 retired and one existing live ID");
    auto later = after;
    later.records.emplace(extra.id, extra);
    check(preflightAuthorTransition(after, later, error, bound) == AuthorStatus::LimitExceeded,
          "G21-01 a second addition must not invalidate the first inverse");
    AuthorDataStore store;
    store.restoreEnvelope(owner, after);
    restoreAuthorHistory(store, owner, before);
    const auto* undone = store.find(owner);
    check(undone && undone->records.size() == 1 && undone->retired.size() == 4096 &&
          undone->retired.contains(fresh.id) && store.reservedIds() == 4097,
          "G21-01 the inverse retires exactly the fresh ID");
    store.eraseOwner(owner);
    check(store.empty() && store.hasReservations(owner) && store.reservedIds() == 4097,
          "Deleting the owner preserves all reservations");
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

inline void authorHistoryExchange(void (*check)(bool, const char*)) {
    using namespace editor::author;
    SceneStore scene;
    EntityCreateDesc row{};
    row.kind = EntityKind::Group;
    row.name = "Initial";
    const auto id = scene.createEntity(row);
    const auto owner = scene.guids()[scene.toDense(id)];
    auto& store = scene.authorData();
    const auto publish = [&](Guid128 target, AuthorEnvelope next) {
        const auto* current = store.find(target);
        const AuthorEnvelope empty{};
        std::string error;
        auto limit = scene.authorReplayLimit(target);
        if (preflightAuthorTransition(current ? *current : empty, next, error, limit) != AuthorStatus::Ok ||
            preflightAuthorLedger(store, target, &next, {}, error) != AuthorStatus::Ok) return false;
        HistoryEntry entry{};
        scene.publishAuthorChange(&entry, target, std::move(next), limit);
        scene.commitHistory(std::move(entry));
        return true;
    };
    AuthorRecord record{};
    record.id = Guid128{1, 8}.toHex();
    record.name = "Live";
    record.kind = "source";
    record.format = "text";
    record.payload = "inert";
    AuthorEnvelope first;
    first.revision = 1;
    first.records.emplace(record.id, record);
    if (!publish(owner, first) || !scene.setNameWithUndo(id, "Renamed"))
        return check(false, "Stage author and UI steps");
    SceneStore independent = scene;
    const auto revision = scene.historyReplayRevision();
    check(scene.undo() && scene.names()[scene.toDense(id)] == "Initial" && store.get(owner, record.id) &&
          scene.undo() && store.find(owner) && store.find(owner)->retired.contains(record.id) &&
          !store.get(owner, record.id) && scene.historyReplayRevision() == revision + 2,
          "UI and author Undo advance the replay revision and retain the inactive ID");
    check(independent.authorData().get(owner, record.id) && independent.undoDepth() == 2 &&
          independent.undo() && independent.authorData().get(owner, record.id),
          "A copied scene owns an independent author history");
    independent.destroyEntity(id);
    check(!independent.undo() && independent.undoDepth() == 1 && independent.redoDepth() == 1 &&
          independent.authorData().hasReservations(owner) && !independent.authorData().find(owner),
          "Missing owner blocks replay before publishing an orphan envelope");
    if (!scene.redo() || !scene.beginAtomicBatch(2)) return check(false, "Begin provisional author changes");
    const auto beforeRollback = scene.historyReplayRevision();
    auto next = first;
    ++next.revision;
    auto fresh = record;
    fresh.id = Guid128{2, 8}.toHex();
    next.records.emplace(fresh.id, fresh);
    const bool staged = publish(owner, next) && publish({}, first);
    check(scene.rollbackAtomicBatch() && staged && scene.historyReplayRevision() == beforeRollback &&
          store.get(owner, record.id) && !store.get(owner, fresh.id) && !store.find({}) &&
          store.reservedIds() == 1 && scene.redoDepth() == 1 && scene.redo() &&
          scene.names()[scene.toDense(id)] == "Renamed",
          "Rollback restores prior and absent namespaces exactly, preserving pending Redo");
    const EntityId removed[] = {id};
    check(scene.deleteEntitiesWithUndo(removed, true) && !store.find(owner) && scene.undo() &&
          scene.undo() && scene.undo() && !store.get(owner, record.id) && scene.redo() &&
          store.get(owner, record.id) && scene.redo() && store.reservedIds() == 1,
          "A restored owner supports a second complete author and UI replay");
    scene.coalesceUndoEntriesSince(0, "Author and name");
    const EntityId roots[] = {scene.findByGuid(owner)};
    const auto copies = scene.duplicateEntities(roots);
    check(copies.size() == 1 && scene.authorReplayLimit(owner) == kMaxAuthorRetired &&
          scene.authorReplayLimit(scene.guids()[scene.toDense(copies.front())]) == kInvalidU32,
          "Coalesced inverses constrain the original owner alone");
    scene.clearHistory();
    check(scene.authorReplayLimit(owner) == kInvalidU32 && store.reservedIds() == 2,
          "Clearing history releases inverse bounds but preserves allocated IDs");
}

inline void duplicateSelectionHistory(void (*check)(bool, const char*)) {
    SceneStore scene;
    EntityCreateDesc row{};
    row.kind = EntityKind::Group;
    const EntityId roots[] = {scene.createEntity(row), scene.createEntity(row)};
    const EntityId witness = scene.createEntity(row);
    const EntityId prior[] = {roots[1], roots[0]};
    scene.setSelectionWithPrimary(prior, roots[0]);
    const auto before = scene.captureSelection();
    const auto copies = scene.duplicateEntities(roots);
    if (copies.size() != 2) return check(false, "Create two independent copy roots");
    const auto after = scene.captureSelection();
    check(scene.selectedEntity() == copies.front() && after.ordered.size() == 2,
          "Duplicate selects the first copied root as primary");
    const auto matches = [&](const HistorySelection& saved) {
        const auto live = scene.captureSelection();
        return live.ordered == saved.ordered && live.primary == saved.primary;
    };
    scene.selectSingle(witness);
    check(scene.undo() && matches(before), "Duplicate Undo restores ordered membership and independent primary");
    scene.selectSingle(witness);
    check(scene.redo() && matches(after), "Duplicate Redo ignores later changes to the live selection");
    scene.destroyEntity(roots[0]);
    const auto count = scene.count();
    check(!scene.undo() && scene.count() == count && matches(after) && scene.undoDepth() == 1,
          "Missing prior selection blocks replay before removing copies");

    // Child-before-parent authoring, two roots in the opposite request order
    // and no key space left above the first original row.
    SceneStore branches;
    EntityCreateDesc group{};
    group.kind = EntityKind::Group;
    group.siblingOrder = 30;
    const auto outer = branches.createEntity(group);
    group.parent = outer;
    group.siblingOrder = 20;
    const auto parent = branches.createEntity(group);
    group.siblingOrder = 10;
    const auto peer = branches.createEntity(group);
    group.parent = parent;
    group.siblingOrder = kInvalidSiblingOrder + 1;
    const auto child = branches.createEntity(group);
    branches.selectSingle(outer);
    const EntityId requested[] = {child, parent, peer, parent};
    const auto order = [&] {
        std::vector<Guid128> result;
        for (auto s : branches.authoredSlots()) result.push_back(branches.guids()[s]);
        return result;
    };
    const auto original = order();
    const auto firstKey = branches.siblingOrderOf(child);
    SceneStore::PendingDuplicate pending;
    const auto temporary = branches.duplicateEntities(requested, false, nullptr, &pending);
    check(temporary.size() == 2 && pending.created.size() == 3 && !branches.undoDepth(),
          "A staged multi-root copy retains one creation per covered row");
    branches.finishDuplicate(pending, false);
    check(order() == original && branches.selectedEntity() == outer && !branches.undoDepth() &&
          branches.siblingOrderOf(child) == firstKey && pending.created.empty(),
          "Cancelling a copy restores the crowded row prefix and selection");
    const auto created = branches.duplicateEntities(requested);
    if (created.size() != 2) return check(false, "Expected two requested roots");
    const auto copied = order();
    const auto ordered = branches.authoredSlots();
    check(ordered.size() == 7 && branches.entityIds()[ordered[1]] == created[1] &&
          branches.entityIds()[ordered[2]] == created[0] &&
          branches.parentOf(branches.entityIds()[ordered[0]]) == created[0] &&
          branches.parentOf(created[0]) == outer && branches.parentOf(created[1]) == outer &&
          branches.selectedEntity() == created[0] && std::equal(original.begin(), original.end(), copied.begin()+3),
          "Preserve authored rows, request order, internal and external parents");
    check(branches.undo() && order() == original && branches.siblingOrderOf(child) == firstKey &&
          branches.selectedEntity() == outer && branches.redo() && order() == copied,
          "Duplicate Undo and Redo restore exact GUID order with a displaced prefix");
}

inline void browserCopySelectionHistory(void (*check)(bool, const char*)) {
    SceneStore scene;
    EntityCreateDesc d{};
    d.kind = EntityKind::Group;
    d.siblingOrder = 4;
    const EntityId source = scene.createEntity(d);
    d.siblingOrder = 2;
    const EntityId target = scene.createEntity(d);
    d.siblingOrder = 3;
    const EntityId witness = scene.createEntity(d);
    d.siblingOrder = 1;
    d.parent = source;
    const EntityId child = scene.createEntity(d);
    const EntityId prior[] = {target, witness};
    scene.setSelectionWithPrimary(prior, witness);
    const auto before = scene.captureSelection();
    const auto rows = scene.orderedGuids();
    const auto flat = [&]() {
        std::vector<Guid128> result;
        for (auto slot : scene.authoredSlots()) result.push_back(scene.guids()[slot]);
        return result;
    };
    const auto original = flat();
    const EntityId requested[] = {child, source};
    check(!scene.reparentOrReorderRootsWithUndo(requested, child, 0, true) && !scene.undoDepth() &&
          flat() == original && scene.selectedEntity() == witness, "Reject a copy drop inside its own branch");
    check(scene.reparentOrReorderRootsWithUndo(requested, target, 0, true),
          "Copy and place one complete branch using explicit rows");
    const auto after = scene.captureSelection();
    const auto copied = scene.orderedGuids();
    const auto root = scene.selectedEntity();
    check(scene.count() == 6 && after.ordered.size() == 1 && scene.parentOf(root) == target &&
          scene.childrenOf(root).size() == 1, "A covered child stays under its copy root");
    if (scene.childrenOf(root).empty()) return;
    auto placed = original;
    placed.insert(placed.begin() + 2, {scene.guids()[scene.toDense(scene.childrenOf(root).front())],
                                       scene.guids()[scene.toDense(root)]});
    check(flat() == placed, "Copy preserves flat order even when a child precedes its parent");
    const auto matches = [&](const HistorySelection& saved) {
        const auto actual = scene.captureSelection();
        return saved.ordered == actual.ordered && saved.primary == actual.primary;
    };
    scene.selectSingle(source);
    check(scene.undo() && scene.orderedGuids() == rows && flat() == original && matches(before),
          "Browser copy Undo restores the unrelated ordered selection and primary");
    scene.selectSingle(target);
    check(scene.redo() && scene.orderedGuids() == copied && flat() == placed && matches(after),
          "Browser copy Redo restores the copied focus and all rows");
}

inline void authorCopyCapacity(void (*check)(bool, const char*)) {
    authorHistoryExchange(check);
    duplicateSelectionHistory(check);
    browserCopySelectionHistory(check);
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
          scene.authorReplayLimit(copy) == kInvalidU32 && store.find(copy)->retired == one.retired,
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
