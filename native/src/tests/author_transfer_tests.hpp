#pragma once

// Build binary fixtures through the existing API adapter. Expectations below
// are checked on the saved, typed references, including legacy string links.
static void setFixtureRefs(AuthorRecord& record, const std::vector<std::string>& refs) {
    using namespace editor::ai_detail;
    hash::FrameValue values;
    values.kind = hash::FrameValue::Kind::Array;
    for (const auto& ref : refs) {
        MiniJson item;
        if (!parseMiniJsonValue(ref, item)) {
            CHECK(false, "Malformed reference fixture");
            return;
        }
        values.arrayVal.push_back(jsonFrameValue(item, JsonNumbers::Author));
    }
    if (!hash::encodeFrameValue(values, record.rawRefsValue)) CHECK(false, "Encode reference fixture");
}

static bool singleLegacyRef(const AuthorRecord& record, const std::string& expected) {
    hash::FrameValue refs;
    return hash::decodeFrameValue(record.rawRefsValue, refs) && refs.kind == hash::FrameValue::Kind::Array &&
           refs.arrayVal.size() == 1 && refs.arrayVal[0].kind == hash::FrameValue::Kind::String &&
           refs.arrayVal[0].strVal == expected;
}

// Included after the native test harness defines CHECK.
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void testAuthorTransfer() {
    using namespace frame;
    JobSystem jobs(1);
    const auto id = [](u64 n) { return Guid128::fromSeed(n).toHex(); };
    const auto addGroup = [](SceneStore& scene, std::string name, Guid128 guid,
                             EntityId parent = EntityId::invalid(), i32 rank = kInvalidSiblingOrder) {
        EntityCreateDesc d{};
        d.name = std::move(name);
        d.guid = guid;
        d.kind = EntityKind::Group;
        d.parent = parent;
        d.siblingOrder = rank;
        return scene.createEntity(d);
    };
    const auto record = [](std::string key, std::string name, std::vector<std::string> refs = {}) {
        AuthorRecord r{};
        r.id = std::move(key);
        r.name = std::move(name);
        r.kind = "source";
        r.format = "text";
        r.payload = r.name;
        r.revision = 3;
        if (!refs.empty()) setFixtureRefs(r, refs);
        return r;
    };
    const auto link = [](const std::string& key) {
        return "{\"kind\":\"record\",\"owner\":\"scene\",\"id\":\"" + key + "\"}";
    };
    const auto refValue = [](const AuthorRecord* r, size_t index, const char* field) -> std::string {
        hash::FrameValue refs{};
        if (!r || !hash::decodeFrameValue(r->rawRefsValue, refs) || refs.arrayVal.size() <= index) return {};
        const auto* v = refs.arrayVal[index].findKey(field);
        return v ? v->strVal : std::string{};
    };
    const auto snapshot = [](const SceneStore& scene, hash::HashDocument& doc) {
        std::vector<u8> bytes;
        return hash::exportSceneToHash(scene, {}, bytes, 1000.0, true) && hash::decodeHashBytes(bytes, doc);
    };
    const auto parent = Guid128::fromSeed(10001), child = Guid128::fromSeed(10002);
    const auto first = id(1), second = id(2), unused = id(3), retired = id(10003);
    {
        SceneStore src, part;
        const auto picked = addGroup(src, "Picked", parent);
        const auto target = addGroup(src, "Dependency", child);
        const auto nested = Guid128::fromSeed(10004);
        addGroup(src, "Nested", nested, target);
        addGroup(src, "Unrelated", Guid128::fromSeed(10005));
        AuthorEnvelope root{};
        root.revision = 8;
        root.retired = {retired, unused};
        src.authorData().restoreEnvelope({}, root);
        AuthorEnvelope local{};
        local.records.emplace(first, record(first, "Follow", {
            "{\"kind\":\"object\",\"owner\":\"" + child.toHex() + "\"}",
            "{\"kind\":\"record\",\"owner\":\"scene\",\"id\":\"" + unused + "\",\"unresolved\":true}"}));
        src.authorData().restoreEnvelope(parent, local);
        setFixtureRefs(local.records.at(first), {link(retired), "{\"kind\":\"object\",\"owner\":\"" + parent.toHex() + "\"}"});
        src.authorData().restoreEnvelope(nested, local);
        std::string reason;
        CHECK(editor::buildSubsetSceneForIds(src, {picked}, part, reason) && part.count() == 3 &&
              part.findByGuid(nested).isValid(), "G7-03 single-owner export follows external subtrees once across cycles");
        const auto* data = part.authorData().find({});
        CHECK(data && data->revision == 8 && data->records.empty() && data->retired.size() == 1 &&
              data->retired.contains(retired), "G7-03 preserve only reachable retired IDs in a retired-only subset");
        hash::HashDocument doc;
        SceneStore reopened;
        std::vector<CanonicalMesh> meshes;
        hash::HashImportResult result{};
        CHECK(snapshot(part, doc) && hash::importHashToScene(doc, reopened, meshes, jobs, result) &&
              reopened.authorData().find({}) && reopened.authorData().find({})->retired.contains(retired),
              "G7-03 HASH reopen preserves a retired-only reservation");
    }
    {
        // Authored order differs from both construction and Browser traversal.
        SceneStore src;
        const auto other = addGroup(src, "Standalone", Guid128::fromSeed(11), {}, 32);
        const auto group = addGroup(src, "Assembly", parent, {}, 16);
        addGroup(src, "Child", child, group, 0);
        const EntityId requested[] = {other, group};
        SceneClipboard clip;
        hash::HashDocument doc;
        CHECK(src.selectObjectRows(requested) && clip.copySelected(src) && snapshot(src, doc),
              "G15-03/04 capture a mixed multi-root source");
        for (bool paste : {true, false}) for (bool crowded : {false, true}) {
            SceneStore dst;
            const auto rank = crowded ? kInvalidSiblingOrder + 1 : 16;
            const auto resident = addGroup(dst, "Resident", Guid128::fromSeed(12), {}, rank);
            dst.selectSingle(resident);
            const auto previous = dst.captureSelection();
            std::vector<CanonicalMesh> meshes;
            hash::HashImportResult result{};
            CHECK(paste ? clip.paste(dst).size() == 2 : hash::mergeHashToScene(doc, dst, meshes, jobs, result),
                  "G15 admit two roots and a child");
            const auto order = dst.authoredSlots();
            if (order.size() != 4) { CHECK(false, "G15 expected four rows"); continue; }
            const auto& names = dst.names();
            const auto& guids = dst.guids();
            const auto authored = [&] {
                std::vector<Guid128> ids;
                for (const auto slot : dst.authoredSlots()) ids.push_back(dst.guids()[slot]);
                return ids;
            };
            const auto applied = authored();
            const auto selected = dst.captureSelection();
            const std::vector<Guid128> expected{guids[order[1]], guids[order[2]]};
            CHECK(names[order[0]] == "Child" && names[order[1]] == "Assembly" &&
                  names[order[2]] == "Standalone" && names[order[3]] == "Resident" &&
                  dst.parentOf(dst.entityIds()[order[0]]) == dst.entityIds()[order[1]] && dst.hasCustomSiblingOrder() &&
                  selected.ordered == expected && selected.primary == expected.front(),
                  "G15 prepend in authored order and focus the first inserted root");
            CHECK(dst.undo() && dst.count() == 1 && dst.siblingOrderOf(resident) == rank && !dst.hasCustomSiblingOrder() &&
                  dst.captureSelection().ordered == previous.ordered && dst.captureSelection().primary == previous.primary,
                  "G15 ordered transfer Undo restores original row keys and focus");
            CHECK(dst.redo() && dst.hasCustomSiblingOrder() && dst.captureSelection().ordered == expected &&
                  dst.captureSelection().primary == expected.front() && authored() == applied,
                  "G15 ordered transfer Redo preserves membership, primary and flat order");
            if (!crowded) {
                SceneStore silent;
                const auto kept = addGroup(silent, "Resident", Guid128::fromSeed(13));
                silent.selectSingle(kept);
                const bool ok = paste ? !clip.paste(silent, false).empty() :
                    hash::mergeHashToScene(doc, silent, meshes, jobs, result, 0.001, false);
                CHECK(ok && silent.undoDepth() == 0 && silent.count() == 4 &&
                      silent.authoredSlots().front() == silent.toDense(kept) &&
                      (paste ? silent.selectedCount() == 2 : silent.selectedEntity() == kept),
                      "G15 silent import retains prior append, focus and history behavior");
            }
        }
    }
    {
        // A native-only reference is valid under its original legacy record ID.
        // It must not silently become unreadable under a newly minted 32-hex ID.
        const std::string bare = "\"" + parent.toHex() + "\"", opaque = "{\"id\":\"src-0\"}",
            typed = "{\"kind\":\"object\",\"owner\":\"" + parent.toHex() + "\"}";
        for (const auto& legacy : {bare, opaque, typed, std::string{}}) {
            SceneStore source;
            addGroup(source, "Imported", parent);
            AuthorEnvelope local{};
            local.records.emplace("link8", record("link8", "Local", {bare}));
            source.authorData().restoreEnvelope(parent, local);
            if (!legacy.empty()) {
                AuthorEnvelope root{};
                root.records.emplace("ctrl-1", record("ctrl-1", "Imported", {legacy}));
                source.authorData().restoreEnvelope({}, root);
            }
            hash::HashDocument doc, saved;
            hash::HashImportResult result{};
            std::vector<CanonicalMesh> openedMeshes;
            SceneStore opened;
            CHECK(snapshot(source, doc) && hash::importHashToScene(doc, opened, openedMeshes, jobs, result) &&
                  snapshot(opened, saved), "G15-04 legacy native links survive unmodified Open and Save");
            for (bool interactive : {false, true}) {
                SceneStore dst;
                std::vector<CanonicalMesh> meshes;
                dst.setCanonicalMeshesRef(&meshes);
                const auto old = addGroup(dst, "Resident", parent);
                dst.selectSingle(old);
                AuthorEnvelope existing{};
                existing.revision = 7;
                existing.records.emplace("ctrl-1", record("ctrl-1", "Resident", {opaque}));
                dst.authorData().restoreEnvelope({}, existing);
                CHECK(dst.setNameWithUndo(old, "Pending") && dst.undo(), "G15-04 seed legacy transfer Redo");
                const auto generation = dst.authorData().globalCasGeneration(), bytes = dst.historyBytes();
                const bool ok = hash::mergeHashToScene(saved, dst, meshes, jobs, result, 0.001, interactive);
                if (legacy == bare || legacy == opaque) {
                    CHECK(!ok && result.authorError.code && std::string_view(result.authorError.code) == "INVALID_ARGUMENT" &&
                          dst.count() == 1 && dst.selectedEntity() == old && meshes.empty() &&
                          dst.authorData().globalCasGeneration() == generation && dst.authorData().reservedIds() == 1 &&
                          !dst.undoDepth() && dst.redoDepth() == 1 && dst.historyBytes() == bytes,
                          "G15-04 reject incompatible root remap before publishing any objects or history");
                    CHECK(dst.redo() && dst.names()[dst.toDense(old)] == "Pending" && dst.undo(),
                          "G15-04 rejected legacy remap leaves Redo and Undo usable");
                    continue;
                }
                Guid128 fresh{};
                for (const auto guid : dst.orderedGuids()) if (guid != parent) fresh = guid;
                const auto* owner = dst.authorData().get(fresh, "link8");
                const auto* root = dst.authorData().find({});
                CHECK(ok && fresh.isValid() && owner && singleLegacyRef(*owner, fresh.toHex()) &&
                      root && root->records.contains("ctrl-1") && snapshot(dst, doc),
                      "C-79/C-81 object-local legacy links remap and remain readable");
                if (legacy.empty()) {
                    CHECK(root && root->revision == 7 && root->records.size() == 1,
                          "G15-04 no incoming root leaves existing legacy links untouched");
                } else {
                    bool remapped = false;
                    if (root) for (const auto& [mappedId, rec] : root->records)
                        if (author_rules::isValidHex32(mappedId) && refValue(&rec, 0, "owner") == fresh.toHex()) remapped = true;
                    CHECK(remapped, "C-147 typed legacy root links receive fresh canonical IDs");
                }
            }
        }
    }
    for (bool interactive : {false, true}) {
        SceneStore scene;
        AuthorEnvelope base{}, incoming{};
        base.records.emplace(first, record(first, "Resident"));
        HistoryEntry older;
        scene.publishAuthorChange(&older, {}, std::move(base), 2);
        scene.commitHistory(std::move(older));
        constexpr size_t payloadBytes = 65536;
        auto& item = incoming.records.emplace(second, record(second, "Incoming")).first->second;
        item.payload.assign(payloadBytes, 'x');
        AuthorTransfer plan;
        const auto input = editor::author::authorEnvelopeValue(incoming);
        if (plan.prepare(scene, input).code) { CHECK(false, "G15 prepare a two-ID transfer"); continue; }
        HistoryEntry history;
        plan.publishRoot(scene, interactive ? &history : nullptr);
        const auto* live = scene.authorData().find({});
        CHECK(live && live->records.size() == 2 && scene.authorReplayLimit({}) == 2,
              "G15 both publication modes retain the active replay limit");
        AuthorTransfer extra;
        const auto excess = extra.prepare(scene, input);
        CHECK(excess.code && std::string_view(excess.code) == "LIMIT_EXCEEDED",
              "G15 the prior replay limit blocks a third identity after publication");
        if (!interactive) {
            CHECK(scene.undoDepth() == 1 && history.ops.empty(), "G15 silent author transfer adds no inverse");
            continue;
        }
        const auto* op = history.ops.size() == 1 ? std::get_if<HistoryAuthorOp>(&history.ops.front()) : nullptr;
        CHECK(op && op->hadEnvelope && op->alternate.records.size() == 1 && op->alternate.records.contains(first) &&
              op->inverseLimit > scene.authorReplayLimit({}),
              "G15 only the displaced root belongs to transfer history");
        scene.commitHistory(std::move(history));
        const auto applied = scene.historyBytes();
        CHECK(scene.undo() && scene.historyBytes() >= applied + payloadBytes,
              "G15 Undo charges the transferred payload to Redo");
        const auto undone = scene.historyBytes();
        CHECK(scene.redo() && scene.historyBytes() + payloadBytes / 2 < undone,
              "G15 Redo returns the payload to the live root");
    }
    for (const u32 count : {1u, 2u}) {
        SceneStore src;
        const auto group = addGroup(src, "Imported", parent);
        addGroup(src, "Child", child, group);
        AuthorEnvelope root{};
        root.revision = 5;
        root.retired.insert(retired);
        root.records.emplace(first, record(first, "First", {link(first), link(count == 1 ? first : second),
            "{\"kind\":\"object\",\"owner\":\"" + child.toHex() + "\"}"}));
        if (count == 2) root.records.emplace(second, record(second, "Second", {link(first)}));
        root.records.emplace(unused, record(unused, "Incoming only", {link(first)}));
        src.authorData().restoreEnvelope({}, root);
        AuthorEnvelope local{};
        local.revision = 7;
        local.records.emplace(first, record(first, "Owner", {link(first)}));
        for (auto owner : {parent, child}) src.authorData().restoreEnvelope(owner, local);
        src.selectSingle(group);
        SceneClipboard clip;
        CHECK(clip.copySelected(src) && clip.count() == 2, "G15-03 copy freezes both owners");
        if (count == 1) {
            SceneClipboard single;
            src.selectSingle(src.findByGuid(child));
            CHECK(single.copySelected(src) && single.count() == 1, "G15-03 single copy excludes the parent");
            SceneStore dst;
            const auto a = addGroup(dst, "A", Guid128::fromSeed(41));
            const auto b = addGroup(dst, "B", Guid128::fromSeed(42));
            const auto c = addGroup(dst, "C", Guid128::fromSeed(43));
            const EntityId order[] = {c, a, b};
            dst.setSelectionWithPrimary(order, a);
            const auto before = dst.captureSelection();
            const auto roots = single.paste(dst);
            const auto after = dst.captureSelection();
            CHECK(roots.size() == 1 && dst.count() == 4 && !dst.parentOf(roots.front()).isValid() &&
                  after.ordered.size() == 1 && after.primary == after.ordered.front() &&
                  dst.authorData().get(after.primary, first) && dst.authorData().find({}) &&
                  dst.authorData().find({})->records.size() == 1 &&
                  refValue(&dst.authorData().find({})->records.begin()->second, 2, "owner") == after.primary.toHex(),
                  "G15-03 a copied child becomes a root and owns its remapped incoming link");
            CHECK(dst.undo() && dst.captureSelection().ordered == before.ordered &&
                  dst.captureSelection().primary == before.primary, "G15-03 Undo preserves selection chronology and focus");
            CHECK(dst.redo() && dst.captureSelection().ordered == after.ordered &&
                  dst.captureSelection().primary == after.primary, "G15-03 Redo restores the pasted primary");
            src.selectSingle(group);
        }
        SceneStore subset;
        std::string reason;
        CHECK(editor::buildSubsetSceneForIds(src, {group}, subset, reason), "G7-03 export selected group");
        const auto* subsetRoot = subset.authorData().find({});
        CHECK(subsetRoot && subsetRoot->revision == root.revision && subsetRoot->records.size() == count &&
              !subsetRoot->records.contains(unused) && subsetRoot->retired == root.retired,
              "G7-03 subset retains reachable root cycles and reservations without incoming records");
        hash::HashDocument doc;
        CHECK(snapshot(subset, doc), "G15-04 synthetic subset encodes and decodes");
        src.clear(); // Copy remains independent of the source document.
        for (const bool paste : {true, false}) {
            const auto apply = [&](SceneStore& dst, std::vector<CanonicalMesh>& meshes, AuthorTransferError& error) {
                if (paste) return !clip.paste(dst, true, &error).empty();
                hash::HashImportResult result{};
                const bool ok = hash::mergeHashToScene(doc, dst, meshes, jobs, result, 0.001, true);
                error = std::move(result.authorError);
                return ok;
            };
            if (count == 1) {
                SceneStore dst;
                std::vector<CanonicalMesh> meshes;
                dst.setCanonicalMeshesRef(&meshes);
                auto& store = dst.authorData();
                AuthorEnvelope past{};
                past.retired.insert(first);
                // An absent child still owns its namespace. The new group,
                // child and root must fit together in the last three slots.
                for (u64 i = 0; i < 4093; ++i) {
                    const auto owner = i ? Guid128::fromSeed(50000 + i) : child;
                    store.restoreEnvelope(owner, past);
                    store.eraseOwner(owner);
                }
                if (!paste && doc.objects.size() == 2) {
                    auto duplicate = doc;
                    duplicate.objects.back().id = duplicate.objects.front().id;
                    hash::HashImportResult result{};
                    const auto generation = store.globalCasGeneration();
                    CHECK(!hash::mergeHashToScene(duplicate, dst, meshes, jobs, result, 0.001, true) &&
                          dst.count() == 0 && store.globalCasGeneration() == generation && dst.undoDepth() == 0,
                          "G15-04 duplicate source identities cannot alias two remapped envelopes");
                }
                AuthorTransferError error;
                CHECK(apply(dst, meshes, error) && !error.code && dst.count() == 2 &&
                      !dst.findByGuid(child).isValid() && !store.find(child) && store.hasReservations(child) &&
                      store.reservedOwners() == 4096 && store.reservedIds() == 4096,
                      "G15 a fresh child never revives an unrelated absent owner");
                const auto order = dst.orderedGuids();
                CHECK(dst.undo() && dst.count() == 0 && store.reservedOwners() == 4096 &&
                      store.reservedIds() == 4096, "G15 Undo retains every object and root reservation");
                const auto generation = store.globalCasGeneration();
                CHECK(!apply(dst, meshes, error) && error.code && std::string_view(error.code) == "LIMIT_EXCEEDED" &&
                      store.globalCasGeneration() == generation && dst.count() == 0 && dst.redoDepth() == 1,
                      "G15 a repeated transfer cannot steal a pending Redo namespace");
                CHECK(dst.redo() && dst.orderedGuids() == order && store.reservedIds() == 4096,
                      "G15 Redo revives the original namespaces without another charge");
            }
            struct Case { u32 live, retired; bool ok; };
            for (const auto test : {Case{511 - count, 0, true}, Case{512 - count, 0, true},
                                    Case{513 - count, 0, false}, Case{512, 0, false},
                                    Case{1, 4096 - count, true}, Case{1, 4097 - count, false},
                                    Case{1, 4096, false}}) {
                SceneStore dst;
                std::vector<CanonicalMesh> meshes;
                dst.setCanonicalMeshesRef(&meshes);
                const auto existing = addGroup(dst, "Existing", parent);
                dst.selectSingle(existing);
                AuthorEnvelope before{};
                before.revision = 17;
                for (u32 i = 1; i <= test.live; ++i) before.records.emplace(id(i), record(id(i), "Resident"));
                for (u32 i = 0; i < test.retired; ++i) before.retired.insert(id(i + 20000));
                dst.authorData().restoreEnvelope({}, before);
                CHECK(dst.setNameWithUndo(existing, "Pending redo") && dst.undo(), "G15 create pending Redo");
                const auto order = dst.orderedGuids();
                const auto selected = dst.captureSelection();
                const auto generation = dst.authorData().globalCasGeneration();
                const auto bytes = dst.historyBytes();
                const auto materials = dst.materials().size();
                AuthorTransferError error;
                const bool ok = apply(dst, meshes, error);
                CHECK(test.ok ? !error.code : error.code && std::string_view(error.code) == "LIMIT_EXCEEDED",
                      "G15 transfer reports typed capacity failure");
                CHECK(ok == test.ok, paste ? "G15-03 Paste admission" : "G15-04 Merge admission");
                const auto* after = dst.authorData().find({});
                if (!test.ok) {
                    CHECK(after && after->revision == before.revision && after->records.size() == before.records.size() &&
                          after->retired == before.retired && dst.authorData().globalCasGeneration() == generation &&
                          dst.orderedGuids() == order && dst.captureSelection().ordered == selected.ordered &&
                          dst.captureSelection().primary == selected.primary && dst.materials().size() == materials &&
                          dst.historyBytes() == bytes && dst.undoDepth() == 0 && dst.redoDepth() == 1,
                          "G15 refusal preserves scene, root CAS, selection and pending history");
                    CHECK(dst.redo() && dst.names()[dst.toDense(existing)] == "Pending redo" && dst.undo(),
                          "G15 rejected transfer leaves replay usable");
                    continue;
                }
                if (!ok || !after) continue;
                std::string a, b;
                for (const auto& [key, r] : after->records) {
                    if (r.name == "First") a = key;
                    if (r.name == "Second") b = key;
                }
                const auto* left = dst.authorData().get({}, a);
                const auto* right = dst.authorData().get({}, b);
                const auto mergedOrder = dst.orderedGuids();
                const auto mergedSelection = dst.captureSelection();
                CHECK(dst.count() == 3 && dst.undoDepth() == 1 && dst.redoDepth() == 0 &&
                      after->revision == before.revision + 1 && after->retired == before.retired &&
                      after->records.size() == before.records.size() + count && after->records.at(first).name == "Resident" &&
                      left && left->revision == 3 && a != first && refValue(left, 0, "id") == a &&
                      refValue(left, 1, "id") == (count == 1 ? a : b) && (count == 1 || (right && refValue(right, 0, "id") == a)),
                      "G15 transfer preserves resident identities and cycles in one reversible step");
                for (const auto& owner : mergedOrder) {
                    if (owner == parent) continue;
                    const auto* r = dst.authorData().get(owner, first);
                    const auto eid = dst.findByGuid(owner);
                    CHECK(r && refValue(r, 0, "id") == a, "G15 both owners share a cloned record without renaming local IDs");
                    if (dst.parentOf(eid).isValid())
                        CHECK(refValue(left, 2, "owner") == owner.toHex(), "G15 root object ref points to copied child");
                }
                CHECK(dst.undo() && dst.orderedGuids() == order && dst.captureSelection().ordered == selected.ordered,
                      "G15 transfer Undo restores both order and selection");
                const auto* undone = dst.authorData().find({});
                CHECK(undone && undone->revision == before.revision && undone->records.size() == before.records.size() &&
                      undone->retired.size() == before.retired.size() + count && undone->retired.contains(a) &&
                      (count == 1 || undone->retired.contains(b)), "G15 Undo retires exactly the admitted IDs");
                CHECK(dst.redo() && dst.orderedGuids() == mergedOrder &&
                      dst.captureSelection().ordered == mergedSelection.ordered && dst.authorData().get({}, a),
                      "G15 Redo restores exact owner and root IDs");
                if (count == 1 && test.live == 510) {
                    CHECK(apply(dst, meshes, error) && dst.undo() && dst.undo(), "G15 Undo two transfers");
                    const auto* both = dst.authorData().find({});
                    CHECK(both && both->retired.size() == 2 && both->retired.contains(a),
                          "G15 older transfer Undo preserves the subsequent reservation");
                    CHECK(dst.redo() && dst.authorData().find({})->retired.size() == 1 && dst.redo() &&
                          dst.authorData().find({})->records.size() == 512,
                          "G15 successive Redo restores live IDs in order");
                }
                if (test.live == 1 && test.retired == 4096 - count) {
                    hash::HashDocument again;
                    hash::HashImportResult ir{};
                    SceneStore opened;
                    CHECK(snapshot(dst, again) && hash::importHashToScene(again, opened, meshes, jobs, ir) &&
                          opened.authorData().get({}, a) && opened.authorData().find({})->retired == before.retired,
                          "G15 transferred live and retired IDs survive reopen");
                }
            }
        }
    }
}
