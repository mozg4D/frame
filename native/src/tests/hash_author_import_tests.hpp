#pragma once

// Include after the native harness defines CHECK. File and API tests exercise
// decodeHashBytes first. This test deliberately edits the decoded document.
static void testHashAuthorAdmission(frame::JobSystem& jobs) {
    using namespace frame;
    EntityCreateDesc group{};
    group.kind = EntityKind::Group;
    group.guid = Guid128::fromSeed(301);
    group.name = "Imported";
    const auto key = Guid128::fromSeed(302).toHex();
    hash::HashDocument doc{};
    {
        SceneStore source;
        source.createEntity(group);
        AuthorRecord record{};
        record.id = key;
        record.kind = "source";
        record.format = "text";
        record.payload = "retained";
        CHECK(source.authorData().replace({}, record) && source.authorData().replace(group.guid, record),
              "G10-05 one record ID can belong to two owners");
        std::vector<u8> bytes;
        CHECK(hash::exportSceneToHash(source, {}, bytes) && hash::decodeHashBytes(bytes, doc),
              "G10-05 valid HASH seed decodes");
    }
    if (doc.objects.size() != 1u || !doc.globalParameters || !doc.objects[0].parameters) {
        CHECK(false, "G10-05 expected scene and group parameters");
        return;
    }

    for (bool merge : {false, true}) for (bool root : {false, true}) {
        auto bad = doc;
        auto& params = root ? *bad.globalParameters : *bad.objects[0].parameters;
        auto* envelope = params.findKeyMut("authorData");
        auto* records = envelope ? envelope->findKeyMut("records") : nullptr;
        if (!records || records->arrayVal.size() != 1u) {
            CHECK(false, "G10-05 expected one record");
            return;
        }
        records->arrayVal.push_back(records->arrayVal.front());

        std::vector<CanonicalMesh> meshes(1);
        SceneStore dst;
        dst.setCanonicalMeshesRef(&meshes);
        EntityCreateDesc original{};
        original.kind = EntityKind::Group;
        original.name = "Original";
        original.guid = Guid128::fromSeed(303);
        const EntityId owner = dst.createEntity(original);
        dst.selectSingle(owner);
        CHECK(dst.setNameWithUndo(owner, "Redo") && dst.undo(), "G6-07 seed pending Redo");
        const auto before = dst.captureSelection();
        const auto order = dst.orderedGuids();
        const auto bytes = dst.historyBytes();
        const auto generation = dst.authorData().globalCasGeneration();
        hash::HashImportResult result{};
        auto apply = [&](const hash::HashDocument& input) {
            return merge ? hash::mergeHashToScene(input, dst, meshes, jobs, result)
                         : hash::importHashToScene(input, dst, meshes, jobs, result);
        };
        CHECK(!apply(bad), "G10-05 reject a duplicate introduced after decode");
        if (root) {
            auto repeated = doc;
            repeated.objects.push_back(doc.objects.front());
            repeated.objects.back().name = "Repeated owner";
            CHECK(!apply(repeated), "G10-05 reject duplicate object owners before Open or Merge");
        }
        if (!merge && root) {
            // Each envelope fits alone. A nonempty scene plus 4096 new object
            // namespaces exceeds the replacement ledger by one owner.
            auto many = doc;
            many.objects.resize(4096u, doc.objects.front());
            for (size_t i = 0; i < many.objects.size(); ++i)
                many.objects[i].id = Guid128::fromSeed(400u + i);
            CHECK(!apply(many), "G10-05 reject a replacement with 4097 reserved owners");
        }
        CHECK(result.importedEntities == 0u && meshes.size() == 1u && dst.orderedGuids() == order &&
              dst.captureSelection().primary == before.primary && dst.captureSelection().ordered == before.ordered &&
              dst.authorData().globalCasGeneration() == generation && dst.authorData().empty() &&
              dst.undoDepth() == 0 && dst.redoDepth() == 1 && dst.historyBytes() == bytes,
              "G6-07 refusal preserves meshes, selection, author state and both history branches");
        CHECK(dst.redo() && dst.isAlive(owner) && dst.names()[dst.toDense(owner)] == "Redo" && dst.undo(),
              "G6-07 the next Redo and Undo still work");
        CHECK(apply(doc) && dst.findByGuid(group.guid).isValid() && dst.authorData().get(group.guid, key),
              "G6-07 a valid import after refusal remains usable");
    }
}
