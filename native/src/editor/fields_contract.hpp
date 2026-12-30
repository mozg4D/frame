#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::fields {

// Authoritative FrameFields / FrameParameters contract constants shared by
// Windows DX12 and WebAssembly PWA (zero Win32/DX12/exception/RTTI headers).

enum class ValueKind : u8 {
    Number  = 0,
    Boolean = 1,
    String  = 2,
    Enum    = 3,
};

enum FieldFlags : u16 {
    kFieldNone         = 0u,
    kFieldHasMin       = 1u << 0,
    kFieldHasMax       = 1u << 1,
    kFieldIsInteger    = 1u << 2,
    kFieldHasUnit      = 1u << 3,
    kFieldReadWrite    = 1u << 4,
    kFieldDynNutType   = 1u << 5,
    kFieldDynWasherType= 1u << 6,
    kFieldDynBoltType  = 1u << 7,
    kFieldDynCarPreset = 1u << 8,
    kFieldDynHwSize    = 1u << 9,
};

struct NativeParamSpec {
    std::string_view key;
    std::string_view unit;
    ValueKind        kind   = ValueKind::Number;
    u16              flags  = kFieldNone;
    f64              minVal = 0.0;
    f64              maxVal = 0.0;
    std::span<const std::string_view> staticChoices{};
};

enum class FieldStatus : u32 {
    Ok                   = 0,
    InvalidArgument      = 1,
    InvalidName          = 2,
    DuplicateTarget      = 3,
    MissingOwner         = 4,
    AmbiguousOwner       = 5,
    UnsupportedField     = 6,
    ReadOnlyField        = 7,
    ReadOnlyAnimated     = 8,
    EpochConflict        = 9,
    RevisionConflict     = 10,
    ValueUnavailable     = 11,
    TypeMismatch         = 12,
    OutOfRange           = 13,
    NotInteger           = 14,
    InvalidEnum          = 15,
    InvalidParamString   = 16,
    BatchLimitExceeded   = 17,
};

enum class FieldAccess : u8 {
    Unsupported = 0,
    ReadOnly    = 1,
    ReadWrite   = 2,
};

enum class FieldPhase : u8 {
    None      = 0,
    Current   = 1,
    Authoring = 2,
};

struct FieldClassification {
    bool                   supported    = false;
    bool                   isMetadata   = false;
    bool                   isAnimated   = false;
    bool                   isReadWrite  = false;
    bool                   schemaAvail  = false;
    FieldAccess            access       = FieldAccess::Unsupported;
    FieldPhase             phase        = FieldPhase::None;
    ValueKind              kind         = ValueKind::String;
    const NativeParamSpec* spec         = nullptr;
    std::string_view       unavailableReason;
};

// Fixed-layout ABI row for batched WASM preflight (`frame_wasm_field_write_preflight_v1`).
// Mirrors validateWriteBatch decisions identically across PWA and Native DX12.
enum WriteRowFlags : u32 {
    kWriteFlagNone          = 0u,
    kWriteFlagDuplicate     = 1u << 0,
    kWriteFlagMissingOwner  = 1u << 1,
    kWriteFlagAmbiguousOwner= 1u << 2,
    kWriteFlagUnsupported   = 1u << 3,
    kWriteFlagReadWrite     = 1u << 4,
    kWriteFlagAnimated      = 1u << 5,
    kWriteFlagEpochMatch    = 1u << 6,
    kWriteFlagRevisionMatch = 1u << 7,
    kWriteFlagValueAvail    = 1u << 8,
    kWriteFlagIsMetadata    = 1u << 9,
    kWriteFlagIsName        = 1u << 10,
    kWriteFlagValueValid    = 1u << 11,
    kWriteFlagTypeOk        = 1u << 12,
    kWriteFlagHasMin        = 1u << 13,
    kWriteFlagHasMax        = 1u << 14,
    kWriteFlagIsInteger     = 1u << 15,
    kWriteFlagEnumOk        = 1u << 16,
    kWriteFlagParamStringOk = 1u << 17,
    kWriteFlagOwnerInvalid  = 1u << 18,
    kWriteFlagFieldInvalid  = 1u << 19,
};

struct alignas(8) FieldWriteCheckRow {
    f64 numValue = 0.0; // 0
    f64 minVal   = 0.0; // 8
    f64 maxVal   = 0.0; // 16
    u32 flags    = 0u;  // 24
    u32 valueKind= 0u;  // 28 (0=Number, 1=Boolean, 2=String, 3=Enum)
};
static_assert(sizeof(FieldWriteCheckRow) == 32u && alignof(FieldWriteCheckRow) == 8u);

// Strict Unicode validation (preserves exact authored code units; zero normalization).
std::optional<size_t> utf16LengthUtf8(std::string_view utf8);
bool isValidUtf16WellFormed(std::span<const u16> utf16);

bool validateNativeNameUtf8(std::string_view utf8);
bool validateNativeNameUtf16(std::span<const u16> utf16);

bool validateFieldIdUtf8(std::string_view utf8);
bool validateFieldIdUtf16(std::span<const u16> utf16);

bool validateParamStringUtf8(std::string_view utf8);
bool validateParamStringUtf16(std::span<const u16> utf16);

// Authoritative built-in 33-type native parameter catalog (matches index.html `definitions`).
bool isKnownNativeType(std::string_view typeName);
std::span<const NativeParamSpec> nativeParamsForType(std::string_view typeName);
const NativeParamSpec* findNativeParam(std::string_view typeName, std::string_view paramKey);

// Resolves static or dynamic choice list (DIN hardware / Car presets) into `outChoices`.
// Returns false if the parameter does not have a choice list.
bool resolveParamChoices(std::string_view typeName,
                         const NativeParamSpec& spec,
                         std::string_view currentHardwareType,
                         std::vector<std::string>& outChoices);

// Single-source classification for metadata (`name`, `visible`) and `param:<key>`.
FieldClassification classifyField(std::string_view typeName,
                                  std::string_view fieldId,
                                  bool isPluginOrIgnored = false,
                                  bool isAnimated        = false,
                                  bool isReferenceField  = false);

// Scalar numeric constraint check matching JS `FrameParameters.validate`.
FieldStatus validateNumericValue(bool hasMin, f64 minVal, bool hasMax, f64 maxVal, bool isInt, f64 value);

// Shared batch preflight validator invoked identically by Native DX12 and Web WASM.
FieldStatus validateWriteBatch(std::span<const FieldWriteCheckRow> rows, u32& outFailedIndex);

// Fixed-layout ABI rows for batched descriptor projection (`frame_wasm_field_descriptor_batch_v1`).
enum FieldObsFlags : u32 {
    kObsNone            = 0u,
    kObsOwnerMissing    = 1u << 0,
    kObsOwnerAmbiguous  = 1u << 1,
    kObsIsMetadata      = 1u << 2,
    kObsSupported       = 1u << 3,
    kObsDeclaredRW      = 1u << 4,
    kObsAnimated        = 1u << 5,
    kObsRuntimeLoaded   = 1u << 6,
    kObsUnitKnown       = 1u << 7,
    kObsHasMin          = 1u << 8,
    kObsHasMax          = 1u << 9,
    kObsIsInteger       = 1u << 10,
    kObsValuePresent    = 1u << 11,
    kObsValueValid      = 1u << 12,
};

enum class FieldAvailability : u8 {
    Available        = 0,
    MissingOwner     = 1,
    AmbiguousOwner   = 2,
    UnsupportedField = 3,
    MissingValue     = 4,
    InvalidValue     = 5,
};

enum class WriteUnavailableReason : u8 {
    None          = 0,
    AnimatedField = 1,
};

struct alignas(8) FieldObserveInput {
    f64 minVal    = 0.0; // 0
    f64 maxVal    = 0.0; // 8
    u32 flags     = 0u;  // 16
    u32 valueKind = 0u;  // 20 (0=Number,1=Boolean,2=String,3=Enum)
};
static_assert(sizeof(FieldObserveInput) == 24u && alignof(FieldObserveInput) == 8u);

struct alignas(8) FieldDescriptorOut {
    f64 minVal           = 0.0; // 0
    f64 maxVal           = 0.0; // 8
    u8  availability     = 0u;  // 16 (FieldAvailability)
    u8  access           = 0u;  // 17 (FieldAccess)
    u8  phase            = 0u;  // 18 (FieldPhase)
    u8  writeUnavailable = 0u;  // 19 (WriteUnavailableReason)
    u8  schemaAvailable  = 0u;  // 20
    u8  runtimeLoaded    = 0u;  // 21
    u8  unitKnown        = 0u;  // 22
    u8  valueKind        = 0u;  // 23
    u32 outFlags         = 0u;  // 24 (bit0=hasMin,1=hasMax,2=isInt,3=hasRevision,4=emitValue)
    u32 reserved         = 0u;  // 28
};
static_assert(sizeof(FieldDescriptorOut) == 32u && alignof(FieldDescriptorOut) == 8u);

const char* availabilityName(FieldAvailability a) noexcept;
const char* accessName(FieldAccess a) noexcept;
const char* phaseName(FieldPhase p) noexcept;
const char* writeUnavailableName(WriteUnavailableReason r) noexcept;

void planFieldReadBatch(std::span<const FieldObserveInput> inputs,
                        std::span<FieldDescriptorOut> outputs) noexcept;

const char* statusErrorCode(FieldStatus status);
const char* statusErrorMessage(FieldStatus status);

// Static catalogue strings and a borrow of the original definition.
struct NativeFieldOption {
    const char* type;
    const char* key;
    const char* unit;
    const NativeParamSpec* spec;
};
std::span<const NativeFieldOption> nativeFieldOptions();

} // namespace frame::editor::fields
