#pragma once

#include "core/frame_value.hpp"
#include "core/types.hpp"
#include "editor/author_contract.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::plugin {

enum class PluginStatus : u32 {
    Ok                   = 0,
    InvalidManifest      = 1,
    InvalidRecord        = 2,
    RecordTypeMismatch   = 3,
    RecordAddressOverlap = 4,
    UnknownTag           = 5,
    InvalidTagParams     = 6,
    InvalidTagOption     = 7,
    TagNotFound          = 8,
    DuplicateDeclaration = 9,
};

bool isValidPluginId(std::string_view id) noexcept;
bool isValidObjectType(std::string_view type) noexcept;
bool isValidTagKind(std::string_view kind) noexcept;
bool isValidHex32(std::string_view hex) noexcept;
bool isValidRecordType(i64 recordType) noexcept;
bool isValidCommandName(std::string_view name) noexcept;
bool isSafeLocalAssetPath(std::string_view path) noexcept;

// Validates a plugin tag declaration (FramePluginTags.meta/declaration contract)
// and emits canonical normalized metadata {fields, fieldOptions, ranges, units, vectors, multiple, inherit}.
PluginStatus validatePluginTagDeclaration(const hash::FrameValue& tagFv,
                                          hash::FrameValue& outMetaFv,
                                          std::string& outError);

// Validates and normalizes tag parameters against a tag declaration (fields, ranges, fieldOptions).
PluginStatus validatePluginTagParams(const hash::FrameValue& tagDeclFv,
                                     const hash::FrameValue& valuesFv,
                                     bool bestEffort,
                                     hash::FrameValue& outNormalized,
                                     std::string& outError);

// Validates a complete plugin manifest (`plugin.json` or native `manifest.json`).
PluginStatus validateManifest(const hash::FrameValue& manifestFv,
                              std::string_view expectedDirId,
                              std::span<const std::string_view> existingObjectTypes,
                              std::span<const std::string_view> existingTagKinds,
                              std::string& outError,
                              bool requireCanonical = false);

// Validates `plugins/index.json` and `plugins/icons.json` catalogues.
PluginStatus validatePluginCatalogue(const hash::FrameValue& pathsFv, std::string& outError);
PluginStatus validatePluginIconCatalogue(const hash::FrameValue& rowsFv, std::string& outError);

// Validates a plugin binary/text HASH record value against type & optional manifest `recordTypes`.
PluginStatus validatePluginRecordValue(std::string_view keyHex32,
                                       i64 recordType,
                                       const hash::FrameValue* manifestRecordTypes,
                                       const hash::FrameValue& valueFv,
                                       std::string& outError);

struct ExistingTagSummary {
    u32              targetIndex = 0u;
    std::string_view kind;
    std::string_view uid;
    const hash::FrameValue* params = nullptr;
};

enum class TagPlanAction : u8 {
    Noop   = 0,
    Add    = 1,
    Update = 2,
    Remove = 3,
};

struct TagTargetPlan {
    TagPlanAction action = TagPlanAction::Noop;
    u32 matchedTag = kInvalidU32;
    u32 parameters = kInvalidU32;
};

// Target order is implicit. New tags share one normalized set of defaults
// and changes, while matched instances keep their individual parameters.
struct TagSetPlan {
    std::vector<TagTargetPlan> targets;
    hash::FrameValue common;
    std::vector<hash::FrameValue> overrides;

    const hash::FrameValue& params(const TagTargetPlan& step) const {
        return step.parameters == kInvalidU32 ? common : overrides[step.parameters];
    }
};

PluginStatus planPluginTagSet(const hash::FrameValue& tagDeclFv,
                              std::string_view kind,
                              u32 targetCount,
                              bool enabled,
                              bool add,
                              std::optional<std::string_view> uidHex32,
                              const hash::FrameValue* changesFv,
                              std::span<const ExistingTagSummary> existingTags,
                              TagSetPlan& outPlan,
                              std::string& outError);

// Remaps authoring references (`authorData`, `instanceCloud`, `tags`, `plugin`, `recordValues`)
// across copy/merge/localize identically on Desktop and PWA.
PluginStatus remapPluginAuthoring(hash::FrameValue& authoringFv,
                                  const author::StringMap& idMap,
                                  const author::StringMap& authorOwnerMap,
                                  const author::StringMap& rootRecordMap,
                                  bool hasRootMap,
                                  const author::StringMap& tagIdMap,
                                  std::span<const std::string_view> availablePluginRefFields,
                                  bool pluginAvailable,
                                  std::span<const std::string_view> availableTagKinds,
                                  std::string& outError);

} // namespace frame::editor::plugin
