#include "editor/command_service.hpp"
#include "editor/command_validation.hpp"

#include <array>
#include <iterator>

namespace frame::editor {
namespace {
using namespace command;

using namespace argument;

// Immutable rule references. The same properties and bounds drive validation
// and the two public schema projections. No runtime catalogue construction.
constexpr Rule text4096{.type = Type::String, .maxCount = 4096};
constexpr Rule namesMax100000{.type = Type::Array, .maxCount = 100000, .item = &text4096};
constexpr Property ungroupInputFields[] = {
    {"ids", &namesMax100000},
};
constexpr Rule ungroupInput{.type = Type::Object, .properties = ungroupInputFields};

constexpr Rule openObject{.type = Type::Object, .open = true};

constexpr Property batchCommandsItemFields[] = {
    {"name", &text4096, true}, {"args", &openObject}, {"as", &text4096},
};
constexpr Rule batchCommandsItem{.type = Type::Object, .properties = batchCommandsItemFields};

constexpr Rule batchCommands{.type = Type::Array, .minCount = 1, .maxCount = 1000, .item = &batchCommandsItem};
constexpr Rule flagValue{.type = Type::Boolean};
constexpr Property batchInputFields[] = {
    {"commands", &batchCommands, true}, {"continueOnError", &flagValue}, {"atomic", &flagValue},
};
constexpr Rule batchInput{.type = Type::Object, .properties = batchInputFields};

constexpr Rule namesMin1Max100000{.type = Type::Array, .minCount = 1, .maxCount = 100000, .item = &text4096};
constexpr Property groupInputFields[] = {
    {"ids", &namesMin1Max100000, true},
};
constexpr Rule groupInput{.type = Type::Object, .properties = groupInputFields};

constexpr Rule namesMax128{.type = Type::Array, .maxCount = 128, .item = &text4096};
constexpr Property createInputFields[] = {
    {"type", &text4096, true}, {"name", &text4096}, {"parent", &text4096}, {"inputs", &namesMax128},
    {"params", &openObject},
};
constexpr Rule createInput{.type = Type::Object, .properties = createInputFields};

constexpr Property updateInputFields[] = {
    {"id", &text4096, true}, {"name", &text4096}, {"parent", &text4096}, {"visible", &flagValue},
    {"enabled", &flagValue}, {"params", &openObject},
};
constexpr Rule updateInput{.type = Type::Object, .properties = updateInputFields};

constexpr Rule names{.type = Type::Array, .item = &text4096};
constexpr std::string_view selectModeTokens[] = {
    "object", "vertex", "edge", "polygon",
};
constexpr Rule selectMode{.type = Type::String, .tokens = selectModeTokens};
constexpr Rule selectComponentsItem{.type = Type::Integer, .alternate = Type::String};
constexpr Rule selectComponents{.type = Type::Array, .maxCount = 100000, .item = &selectComponentsItem};
constexpr Property selectInputFields[] = {
    {"ids", &names, true}, {"mode", &selectMode}, {"components", &selectComponents},
};
constexpr Rule selectInput{.type = Type::Object, .properties = selectInputFields};

constexpr Rule namesMin1Max10000{.type = Type::Array, .minCount = 1, .maxCount = 10000, .item = &text4096};
constexpr std::string_view transformChannelTokens[] = {
    "position", "rotation", "size",
};
constexpr Rule transformChannel{.tokens = transformChannelTokens};
constexpr Rule integerValueFrom0To2{.type = Type::Integer, .low = 0, .high = 2};
constexpr Rule numberValue{.type = Type::Number};
constexpr std::string_view transformCoordinatesTokens[] = {
    "world", "object",
};
constexpr Rule transformCoordinates{.tokens = transformCoordinatesTokens};
constexpr Property transformInputFields[] = {
    {"ids", &namesMin1Max10000}, {"channel", &transformChannel, true},
    {"axis", &integerValueFrom0To2, true}, {"value", &numberValue, true},
    {"coordinates", &transformCoordinates},
};
constexpr Rule transformInput{.type = Type::Object, .properties = transformInputFields};

constexpr std::string_view historyActionTokens[] = {
    "undo", "redo", "status", "inspect", "clear",
};
constexpr Rule historyAction{.type = Type::String, .tokens = historyActionTokens};
constexpr Property historyInputFields[] = {
    {"action", &historyAction, true},
};
constexpr Rule historyInput{.type = Type::Object, .properties = historyInputFields};

constexpr Rule noArguments{.type = Type::Object};

constexpr Property connectInputFields[] = {
    {"ids", &namesMax100000, true},
};
constexpr Rule connectInput{.type = Type::Object, .properties = connectInputFields};

constexpr Property convertInputFields[] = {
    {"id", &text4096, true},
};
constexpr Rule convertInput{.type = Type::Object, .properties = convertInputFields};

constexpr Property duplicateInputFields[] = {
    {"ids", &namesMin1Max10000, true},
};
constexpr Rule duplicateInput{.type = Type::Object, .properties = duplicateInputFields};

constexpr Rule namesMax10000{.type = Type::Array, .maxCount = 10000, .item = &text4096};
constexpr Property tagSetInputFields[] = {
    {"ids", &namesMax10000, true}, {"kind", &text4096, true}, {"enabled", &flagValue, true},
    {"uid", &text4096}, {"add", &flagValue}, {"params", &openObject},
};
constexpr Rule tagSetInput{.type = Type::Object, .properties = tagSetInputFields};

constexpr Property tagReadInputFields[] = {
    {"ids", &namesMax10000, true}, {"kind", &text4096, true},
};
constexpr Rule tagReadInput{.type = Type::Object, .properties = tagReadInputFields};

constexpr Property pluginsDescribeInputFields[] = {
    {"plugin", &text4096, true},
};
constexpr Rule pluginsDescribeInput{.type = Type::Object, .properties = pluginsDescribeInputFields};

constexpr Property pluginsCommandInputFields[] = {
    {"id", &text4096, true}, {"operation", &text4096, true}, {"args", &openObject},
};
constexpr Rule pluginsCommandInput{.type = Type::Object, .properties = pluginsCommandInputFields};

constexpr Property pluginsCreateInputFields[] = {
    {"plugin", &text4096, true}, {"type", &text4096},
};
constexpr Rule pluginsCreateInput{.type = Type::Object, .properties = pluginsCreateInputFields};

constexpr std::string_view curvesViewModeTokens[] = {
    "time", "2d", "3d",
};
constexpr Rule curvesViewMode{.tokens = curvesViewModeTokens};
constexpr Rule integerValueFrom0{.type = Type::Integer, .low = 0};
constexpr Rule curvesViewAxes{.type = Type::Array, .maxCount = 3, .item = &integerValueFrom0};
constexpr Property curvesViewInputFields[] = {
    {"open", &flagValue}, {"mode", &curvesViewMode}, {"axes", &curvesViewAxes}, {"fit", &flagValue},
};
constexpr Rule curvesViewInput{.type = Type::Object, .properties = curvesViewInputFields};

constexpr Property sceneCatalogueInputFields[] = {
    {"type", &text4096, true}, {"params", &openObject},
};
constexpr Rule sceneCatalogueInput{.type = Type::Object, .properties = sceneCatalogueInputFields};

constexpr Rule text32{.type = Type::String, .maxCount = 32};
constexpr Property programsStatusInputFields[] = {
    {"owner", &text32}, {"id", &text32},
};
constexpr Rule programsStatusInput{.type = Type::Object, .properties = programsStatusInputFields};

constexpr std::string_view programsPanelActionTokens[] = {
    "inspect", "open", "focus", "close",
};
constexpr Rule programsPanelAction{.tokens = programsPanelActionTokens};
constexpr Rule text128{.type = Type::String, .maxCount = 128};
constexpr std::string_view programsPanelModeTokens[] = {
    "auto", "overlay", "window",
};
constexpr Rule programsPanelMode{.tokens = programsPanelModeTokens};
constexpr std::string_view programsPanelAnchorTokens[] = {
    "top-left", "top-center", "top-right", "center-left", "center", "center-right", "bottom-left",
    "bottom-center", "bottom-right", "stretch",
};
constexpr Rule programsPanelAnchor{.tokens = programsPanelAnchorTokens};
constexpr Rule programsPanelX{.type = Type::Number, .alternate = Type::Null};
constexpr Rule numberValueFrom1{.type = Type::Number, .low = 1};
constexpr std::string_view programsPanelWidthOption2Tokens[] = {
    "auto",
};
constexpr Rule programsPanelWidthOption2{.tokens = programsPanelWidthOption2Tokens};
constexpr Rule nullValue{.type = Type::Null};
constexpr const Rule* programsPanelWidthChoices[] = {&numberValueFrom1, &programsPanelWidthOption2, &nullValue};
constexpr Rule programsPanelWidth{.choices = programsPanelWidthChoices};
constexpr const Rule* programsPanelMinWidthChoices[] = {&numberValueFrom1, &nullValue};
constexpr Rule programsPanelMinWidth{.choices = programsPanelMinWidthChoices};
constexpr Rule integerValueFromMinus1000To10000{.type = Type::Integer, .low = -1000, .high = 10000};
constexpr const Rule* programsPanelZIndexChoices[] = {&integerValueFromMinus1000To10000, &nullValue};
constexpr Rule programsPanelZIndex{.choices = programsPanelZIndexChoices};
constexpr Rule text64{.type = Type::String, .maxCount = 64};
constexpr Property programsPanelInputFields[] = {
    {"action", &programsPanelAction}, {"id", &text128}, {"mode", &programsPanelMode},
    {"anchor", &programsPanelAnchor}, {"x", &programsPanelX}, {"y", &programsPanelX},
    {"right", &programsPanelX}, {"bottom", &programsPanelX}, {"width", &programsPanelWidth},
    {"height", &programsPanelWidth}, {"minWidth", &programsPanelMinWidth},
    {"minHeight", &programsPanelMinWidth}, {"maxWidth", &programsPanelMinWidth},
    {"maxHeight", &programsPanelMinWidth}, {"zIndex", &programsPanelZIndex}, {"visible", &flagValue},
    {"title", &text128}, {"resizable", &flagValue}, {"background", &text64},
};
constexpr Rule programsPanelInput{.type = Type::Object, .properties = programsPanelInputFields};

constexpr std::string_view programsSurfacesActionTokens[] = {
    "list", "inspect", "open", "focus", "close", "update", "remove", "fullscreen",
};
constexpr Rule programsSurfacesAction{.tokens = programsSurfacesActionTokens};
constexpr Property programsSurfacesInputFields[] = {
    {"action", &programsSurfacesAction}, {"id", &text128}, {"enabled", &flagValue},
    {"mode", &programsPanelMode}, {"anchor", &programsPanelAnchor}, {"x", &programsPanelX},
    {"y", &programsPanelX}, {"right", &programsPanelX}, {"bottom", &programsPanelX},
    {"width", &programsPanelWidth}, {"height", &programsPanelWidth}, {"minWidth", &programsPanelMinWidth},
    {"minHeight", &programsPanelMinWidth}, {"maxWidth", &programsPanelMinWidth},
    {"maxHeight", &programsPanelMinWidth}, {"zIndex", &programsPanelZIndex}, {"visible", &flagValue},
    {"title", &text128}, {"resizable", &flagValue}, {"background", &text64},
};
constexpr Rule programsSurfacesInput{.type = Type::Object, .properties = programsSurfacesInputFields};

constexpr Rule textExact32{.type = Type::String, .minCount = 32, .maxCount = 32};
constexpr Property programsStartInputFields[] = {
    {"owner", &text32, true}, {"id", &textExact32, true},
};
constexpr Rule programsStartInput{.type = Type::Object, .properties = programsStartInputFields};

constexpr Rule anyValue{};
constexpr Rule programsInvokeArgs{.type = Type::Array, .maxCount = 128, .item = &anyValue};
constexpr Property programsInvokeInputFields[] = {
    {"owner", &text32, true}, {"id", &textExact32, true}, {"method", &text128, true},
    {"args", &programsInvokeArgs},
};
constexpr Rule programsInvokeInput{.type = Type::Object, .properties = programsInvokeInputFields};

constexpr Property programsJobInputFields[] = {
    {"jobId", &text64, true},
};
constexpr Rule programsJobInput{.type = Type::Object, .properties = programsJobInputFields};

constexpr Rule text71{.type = Type::String, .maxCount = 71};
constexpr Property programsTerminateContextInputFields[] = {
    {"context", &text71, true},
};
constexpr Rule programsTerminateContextInput{.type = Type::Object, .properties = programsTerminateContextInputFields};

constexpr Property authorDataGetInputFields[] = {
    {"owner", &text32, true},
};
constexpr Rule authorDataGetInput{.type = Type::Object, .properties = authorDataGetInputFields};

constexpr Rule integerValueFrom0To9007199254740990{.type = Type::Integer, .low = 0, .high = 9007199254740990};
constexpr Property authorDataReplaceExpectedFields[] = {
    {"epoch", &text4096, true}, {"revision", &integerValueFrom0To9007199254740990, true},
};
constexpr Rule authorDataReplaceExpected{.type = Type::Object, .properties = authorDataReplaceExpectedFields};

constexpr Rule authorDataReplaceRecords{.type = Type::Array, .maxCount = 512, .item = &anyValue};
constexpr Property authorDataReplaceInputFields[] = {
    {"owner", &text32, true}, {"expected", &authorDataReplaceExpected, true},
    {"records", &authorDataReplaceRecords, true},
};
constexpr Rule authorDataReplaceInput{.type = Type::Object, .properties = authorDataReplaceInputFields};

constexpr Property fieldsReadInputFields[] = {
    {"owner", &text32, true}, {"field", &text128, true},
};
constexpr Rule fieldsReadInput{.type = Type::Object, .properties = fieldsReadInputFields};

constexpr Rule fieldsReadBatchReads{.type = Type::Array, .minCount = 1, .maxCount = 128, .item = &fieldsReadInput};
constexpr Property fieldsReadBatchInputFields[] = {
    {"reads", &fieldsReadBatchReads, true}, {"epoch", &text4096},
};
constexpr Rule fieldsReadBatchInput{.type = Type::Object, .properties = fieldsReadBatchInputFields};

constexpr Property fieldsWriteWritesItemFields[] = {
    {"owner", &text32, true}, {"field", &text4096, true}, {"value", &anyValue, true},
    {"epoch", &text4096, true}, {"revision", &integerValueFrom0To9007199254740990, true},
};
constexpr Rule fieldsWriteWritesItem{.type = Type::Object, .properties = fieldsWriteWritesItemFields};

constexpr Rule fieldsWriteWrites{.type = Type::Array, .minCount = 1, .maxCount = 128, .item = &fieldsWriteWritesItem};
constexpr Property fieldsWriteInputFields[] = {
    {"writes", &fieldsWriteWrites, true},
};
constexpr Rule fieldsWriteInput{.type = Type::Object, .properties = fieldsWriteInputFields};

constexpr Property viewSoloInputFields[] = {
    {"enabled", &flagValue, true},
};
constexpr Rule viewSoloInput{.type = Type::Object, .properties = viewSoloInputFields};

constexpr Rule diagnosticsSoftSelectionVertices{.type = Type::Array, .maxCount = 1000, .item = &integerValueFrom0};
constexpr Property diagnosticsSoftSelectionInputFields[] = {
    {"id", &text4096, true}, {"vertices", &diagnosticsSoftSelectionVertices, true},
};
constexpr Rule diagnosticsSoftSelectionInput{.type = Type::Object, .properties = diagnosticsSoftSelectionInputFields};

constexpr std::string_view morphEditActionTokens[] = {
    "create", "add", "capture", "mode", "set", "solve", "key", "options", "inspect", "remove",
};
constexpr Rule morphEditAction{.tokens = morphEditActionTokens};
constexpr std::string_view morphEditModeTokens[] = {
    "Modelling", "Edit", "Solve",
};
constexpr Rule morphEditMode{.tokens = morphEditModeTokens};
constexpr Rule morphEditDeltasItem{.type = Type::Array, .maxCount = 2};
constexpr Rule morphEditDeltas{.type = Type::Array, .maxCount = 1000000, .item = &morphEditDeltasItem};
constexpr Rule namesMax1000000{.type = Type::Array, .maxCount = 1000000, .item = &text4096};
constexpr Rule numbersMax3{.type = Type::Array, .maxCount = 3, .item = &numberValue};
constexpr Property morphEditRegionsItemFields[] = {
    {"controls", &namesMax1000000, true}, {"center", &numbersMax3, true}, {"axis", &numbersMax3, true},
    {"angle", &numberValue, true}, {"position", &numbersMax3}, {"scale", &numbersMax3},
    {"referenceFrame", &flagValue},
};
constexpr Rule morphEditRegionsItem{.type = Type::Object, .properties = morphEditRegionsItemFields};

constexpr Rule morphEditRegions{.type = Type::Array, .maxCount = 10000, .item = &morphEditRegionsItem};
constexpr Rule integerValueFrom0To100{.type = Type::Integer, .low = 0, .high = 100};
constexpr std::string_view morphEditInterpolationTokens[] = {
    "Arc", "Linear", "Spline",
};
constexpr Rule morphEditInterpolation{.tokens = morphEditInterpolationTokens};
constexpr Rule namesMax3{.type = Type::Array, .maxCount = 3, .item = &text4096};
constexpr Property morphEditGroupsItemFields[] = {
    {"controls", &namesMax1000000, true}, {"axes", &namesMax3, true}, {"center", &numbersMax3},
};
constexpr Rule morphEditGroupsItem{.type = Type::Object, .properties = morphEditGroupsItemFields};

constexpr Rule morphEditGroups{.type = Type::Array, .maxCount = 10000, .item = &morphEditGroupsItem};
constexpr Property morphEditInputFields[] = {
    {"id", &text4096, true}, {"action", &morphEditAction, true}, {"name", &text4096}, {"pose", &text4096},
    {"mode", &morphEditMode}, {"values", &openObject}, {"deltas", &morphEditDeltas},
    {"regions", &morphEditRegions}, {"frame", &integerValueFrom0To100}, {"min", &numberValue},
    {"max", &numberValue}, {"interpolation", &morphEditInterpolation}, {"nativeCurves", &flagValue},
    {"groups", &morphEditGroups}, {"reference", &flagValue},
};
constexpr Rule morphEditInput{.type = Type::Object, .properties = morphEditInputFields};

constexpr Rule text188743680{.type = Type::String, .maxCount = 188743680};
constexpr Rule integerValueFrom1To300{.type = Type::Integer, .low = 1, .high = 300};
constexpr Rule numberValueAbove0To240{.type = Type::Number, .exclusiveLow = true, .low = 0, .high = 240};
constexpr Rule integerValueFrom0To100000{.type = Type::Integer, .low = 0, .high = 100000};
constexpr Rule integerValueFrom1To100000{.type = Type::Integer, .low = 1, .high = 100000};
constexpr std::string_view morphImportSkeletonModeTokens[] = {
    "keyframes", "poses",
};
constexpr Rule morphImportSkeletonMode{.tokens = morphImportSkeletonModeTokens};
constexpr Rule numbersMax300{.type = Type::Array, .maxCount = 300, .item = &numberValue};
constexpr Property morphImportSkeletonInputFields[] = {
    {"url", &text4096}, {"base64", &text188743680}, {"name", &text4096}, {"id", &text4096},
    {"animation", &integerValueFrom0}, {"skin", &integerValueFrom0}, {"samples", &integerValueFrom1To300},
    {"fps", &numberValueAbove0To240}, {"frameStart", &integerValueFrom0To100000},
    {"frameEnd", &integerValueFrom1To100000}, {"mode", &morphImportSkeletonMode}, {"times", &numbersMax300},
    {"inspectOnly", &flagValue}, {"clearExisting", &flagValue},
};
constexpr Rule morphImportSkeletonInput{.type = Type::Object, .properties = morphImportSkeletonInputFields};

constexpr Rule numberValueFrom0{.type = Type::Number, .low = 0};
constexpr Rule numbersMin3Max3{.type = Type::Array, .minCount = 3, .maxCount = 3, .item = &numberValue};
constexpr Rule numberValueFrom0To1{.type = Type::Number, .low = 0, .high = 1};
constexpr Rule integerValueFrom1To32{.type = Type::Integer, .low = 1, .high = 32};
constexpr std::string_view physicsConfigureCollidersItemOption1TypeTokens[] = {
    "sphere",
};
constexpr Rule physicsConfigureCollidersItemOption1Type{.tokens = physicsConfigureCollidersItemOption1TypeTokens};
constexpr Rule numberValueAbove0{.type = Type::Number, .exclusiveLow = true, .low = 0};
constexpr Property physicsConfigureCollidersItemOption1Fields[] = {
    {"type", &physicsConfigureCollidersItemOption1Type, true}, {"center", &numbersMin3Max3, true},
    {"radius", &numberValueAbove0, true},
};
constexpr Rule physicsConfigureCollidersItemOption1{.type = Type::Object, .properties = physicsConfigureCollidersItemOption1Fields};

constexpr std::string_view physicsConfigureCollidersItemOption2TypeTokens[] = {
    "capsule",
};
constexpr Rule physicsConfigureCollidersItemOption2Type{.tokens = physicsConfigureCollidersItemOption2TypeTokens};
constexpr Property physicsConfigureCollidersItemOption2Fields[] = {
    {"type", &physicsConfigureCollidersItemOption2Type, true}, {"a", &numbersMin3Max3, true},
    {"b", &numbersMin3Max3, true}, {"radius", &numberValueAbove0, true},
};
constexpr Rule physicsConfigureCollidersItemOption2{.type = Type::Object, .properties = physicsConfigureCollidersItemOption2Fields};

constexpr const Rule* physicsConfigureCollidersItemChoices[] = {&physicsConfigureCollidersItemOption1, &physicsConfigureCollidersItemOption2};
constexpr Rule physicsConfigureCollidersItem{.choices = physicsConfigureCollidersItemChoices};
constexpr Rule physicsConfigureColliders{.type = Type::Array, .maxCount = 128, .item = &physicsConfigureCollidersItem};
constexpr Property physicsConfigureInputFields[] = {
    {"id", &text4096, true}, {"enabled", &flagValue}, {"defaultMass", &numberValueFrom0},
    {"gravity", &numbersMin3Max3}, {"damping", &numberValueFrom0To1}, {"stiffness", &numberValueFrom0To1},
    {"bendStiffness", &numberValueFrom0To1}, {"followStiffness", &numberValueFrom0To1},
    {"substeps", &integerValueFrom1To32}, {"groundY", &programsPanelX},
    {"colliders", &physicsConfigureColliders}, {"remove", &flagValue},
};
constexpr Rule physicsConfigureInput{.type = Type::Object, .properties = physicsConfigureInputFields};

constexpr Property physicsSetMassesInputFields[] = {
    {"id", &text4096, true}, {"masses", &openObject}, {"defaultMass", &numberValueFrom0},
    {"replace", &flagValue},
};
constexpr Rule physicsSetMassesInput{.type = Type::Object, .properties = physicsSetMassesInputFields};

constexpr Rule integerValueFrom1To600{.type = Type::Integer, .low = 1, .high = 600};
constexpr Rule numberValueAbove0To1{.type = Type::Number, .exclusiveLow = true, .low = 0, .high = 1};
constexpr Property physicsStepInputFields[] = {
    {"id", &text4096}, {"steps", &integerValueFrom1To600}, {"dt", &numberValueAbove0To1},
};
constexpr Rule physicsStepInput{.type = Type::Object, .properties = physicsStepInputFields};

constexpr Property physicsResetInputFields[] = {
    {"id", &text4096},
};
constexpr Rule physicsResetInput{.type = Type::Object, .properties = physicsResetInputFields};

constexpr Rule integerValueFrom0To10000000{.type = Type::Integer, .low = 0, .high = 10000000};
constexpr Rule animationKeyValue{.type = Type::Number, .alternate = Type::Array, .maxCount = 3, .item = &numberValue};
constexpr std::string_view animationKeyInterpolationTokens[] = {
    "soft", "hard",
};
constexpr Rule animationKeyInterpolation{.tokens = animationKeyInterpolationTokens};
constexpr Property animationKeyInputFields[] = {
    {"id", &text4096, true}, {"path", &text4096, true}, {"frame", &integerValueFrom0To10000000, true},
    {"value", &animationKeyValue, true}, {"interpolation", &animationKeyInterpolation},
};
constexpr Rule animationKeyInput{.type = Type::Object, .properties = animationKeyInputFields};

constexpr Property animationSeekInputFields[] = {
    {"frame", &integerValueFrom0, true}, {"fromFrame", &integerValueFrom0}, {"includeObjects", &flagValue},
};
constexpr Rule animationSeekInput{.type = Type::Object, .properties = animationSeekInputFields};

constexpr Property animationTrajectoryInputFields[] = {
    {"id", &text4096, true}, {"frame", &integerValueFrom0},
};
constexpr Rule animationTrajectoryInput{.type = Type::Object, .properties = animationTrajectoryInputFields};

constexpr std::string_view animationTangentSideTokens[] = {
    "in", "out",
};
constexpr Rule animationTangentSide{.tokens = animationTangentSideTokens};
constexpr Property animationTangentInputFields[] = {
    {"id", &text4096, true}, {"frame", &integerValueFrom0, true}, {"side", &animationTangentSide, true},
    {"vector", &numbersMin3Max3, true}, {"independent", &flagValue},
};
constexpr Rule animationTangentInput{.type = Type::Object, .properties = animationTangentInputFields};

constexpr Rule animationCaptureVertices{.type = Type::Array, .maxCount = 100000, .item = &integerValueFrom0};
constexpr Property animationCaptureInputFields[] = {
    {"id", &text4096}, {"vertices", &animationCaptureVertices},
};
constexpr Rule animationCaptureInput{.type = Type::Object, .properties = animationCaptureInputFields};

constexpr Property animationSampleTransformsInputFields[] = {
    {"ids", &namesMax10000, true}, {"timeSec", &numberValue, true},
};
constexpr Rule animationSampleTransformsInput{.type = Type::Object, .properties = animationSampleTransformsInputFields};

constexpr Rule text1048576{.type = Type::String, .maxCount = 1048576};
constexpr Property docsCreateInputFields[] = {
    {"text", &text1048576, true}, {"version", &text128, true},
};
constexpr Rule docsCreateInput{.type = Type::Object, .properties = docsCreateInputFields};

constexpr Property docsDeleteInputFields[] = {
    {"version", &text128, true},
};
constexpr Rule docsDeleteInput{.type = Type::Object, .properties = docsDeleteInputFields};

constexpr Property docsReplaceInputFields[] = {
    {"start", &integerValueFrom0, true}, {"end", &integerValueFrom0, true},
    {"expected", &text1048576, true}, {"text", &text1048576, true}, {"version", &text128, true},
};
constexpr Rule docsReplaceInput{.type = Type::Object, .properties = docsReplaceInputFields};

constexpr Property docsSearchInputFields[] = {
    {"query", &text1048576, true},
};
constexpr Rule docsSearchInput{.type = Type::Object, .properties = docsSearchInputFields};

constexpr Property sceneDeleteInputFields[] = {
    {"ids", &namesMax10000, true},
};
constexpr Rule sceneDeleteInput{.type = Type::Object, .properties = sceneDeleteInputFields};

constexpr Rule numbersMin4Max4{.type = Type::Array, .minCount = 4, .maxCount = 4, .item = &numberValue};
constexpr std::string_view selectionRectangleOperationTokens[] = {
    "replace", "add", "toggle",
};
constexpr Rule selectionRectangleOperation{.tokens = selectionRectangleOperationTokens};
constexpr Property selectionRectangleInputFields[] = {
    {"rect", &numbersMin4Max4, true}, {"operation", &selectionRectangleOperation},
};
constexpr Rule selectionRectangleInput{.type = Type::Object, .properties = selectionRectangleInputFields};

constexpr Property selectionPickInputFields[] = {
    {"x", &numberValue, true}, {"y", &numberValue, true}, {"view", &integerValueFrom0},
    {"connected", &flagValue}, {"operation", &selectionRectangleOperation},
};
constexpr Rule selectionPickInput{.type = Type::Object, .properties = selectionPickInputFields};

constexpr Property materialRenameInputFields[] = {
    {"material", &text4096, true}, {"name", &text4096, true},
};
constexpr Rule materialRenameInput{.type = Type::Object, .properties = materialRenameInputFields};

constexpr Property materialCreateInputFields[] = {
    {"name", &text4096}, {"params", &openObject},
};
constexpr Rule materialCreateInput{.type = Type::Object, .properties = materialCreateInputFields};

constexpr std::string_view materialTextureSlotTokens[] = {
    "baseColor", "emissive", "roughness", "metalness", "opacity", "normal", "ao",
};
constexpr Rule materialTextureSlot{.tokens = materialTextureSlotTokens};
constexpr std::string_view materialTextureChannelTokens[] = {
    "r", "g", "b", "a", "luminance",
};
constexpr Rule materialTextureChannel{.tokens = materialTextureChannelTokens};
constexpr Property materialTextureInputFields[] = {
    {"material", &text4096, true}, {"slot", &materialTextureSlot, true}, {"url", &text4096},
    {"asset", &text4096}, {"base64", &text188743680}, {"name", &text4096},
    {"channel", &materialTextureChannel}, {"packed", &flagValue}, {"remove", &flagValue},
};
constexpr Rule materialTextureInput{.type = Type::Object, .properties = materialTextureInputFields};

constexpr Rule materialAssignFaces{.type = Type::Array, .minCount = 1, .maxCount = 500000, .item = &integerValueFrom0};
constexpr const Rule* materialAssignCellsItemChoices[] = {&integerValueFrom0, &text4096};
constexpr Rule materialAssignCellsItem{.choices = materialAssignCellsItemChoices};
constexpr Rule materialAssignCells{.type = Type::Array, .minCount = 1, .maxCount = 100000, .item = &materialAssignCellsItem};
constexpr Rule namesMin1Max1000{.type = Type::Array, .minCount = 1, .maxCount = 1000, .item = &text4096};
constexpr Property materialAssignInputFields[] = {
    {"id", &text4096, true}, {"material", &text4096, true}, {"selection", &flagValue},
    {"faces", &materialAssignFaces}, {"cells", &materialAssignCells}, {"surface", &text4096},
    {"surfaces", &namesMin1Max1000},
};
constexpr Rule materialAssignInput{.type = Type::Object, .properties = materialAssignInputFields};

constexpr std::string_view materialSurfacesActionTokens[] = {
    "list", "set", "delete", "validate",
};
constexpr Rule materialSurfacesAction{.tokens = materialSurfacesActionTokens};
constexpr Property materialSurfacesInputFields[] = {
    {"id", &text4096, true}, {"action", &materialSurfacesAction}, {"name", &text4096},
    {"cells", &materialAssignCells}, {"selection", &flagValue},
};
constexpr Rule materialSurfacesInput{.type = Type::Object, .properties = materialSurfacesInputFields};

constexpr Property materialRemoveInputFields[] = {
    {"id", &text4096, true}, {"tag", &text4096},
};
constexpr Rule materialRemoveInput{.type = Type::Object, .properties = materialRemoveInputFields};

constexpr Property uvInspectInputFields[] = {
    {"id", &text4096, true}, {"includeCells", &flagValue}, {"includeTriangles", &flagValue},
    {"maxItems", &integerValueFrom1To100000},
};
constexpr Rule uvInspectInput{.type = Type::Object, .properties = uvInspectInputFields};

constexpr Rule numbersMin2Max2{.type = Type::Array, .minCount = 2, .maxCount = 2, .item = &numberValue};
constexpr Rule uvSetCellsItemUv{.type = Type::Array, .maxCount = 1024, .item = &numbersMin2Max2};
constexpr Property uvSetCellsItemFields[] = {
    {"index", &integerValueFrom0}, {"edgeKey", &text4096}, {"uv", &uvSetCellsItemUv},
};
constexpr Rule uvSetCellsItem{.type = Type::Object, .properties = uvSetCellsItemFields};

constexpr Rule uvSetCells{.type = Type::Array, .minCount = 1, .maxCount = 200000, .item = &uvSetCellsItem};
constexpr Rule numbersMax6000000{.type = Type::Array, .maxCount = 6000000, .item = &numberValue};
constexpr Property uvSetInputFields[] = {
    {"id", &text4096, true}, {"cells", &uvSetCells}, {"triangles", &numbersMax6000000},
    {"remove", &flagValue},
};
constexpr Rule uvSetInput{.type = Type::Object, .properties = uvSetInputFields};

constexpr std::string_view uvUnwrapMethodTokens[] = {
    "atlas", "box", "planar", "cylindrical", "spherical", "grid",
};
constexpr Rule uvUnwrapMethod{.tokens = uvUnwrapMethodTokens};
constexpr std::string_view uvUnwrapAxisTokens[] = {
    "x", "y", "z",
};
constexpr Rule uvUnwrapAxis{.tokens = uvUnwrapAxisTokens};
constexpr Rule numberValueFrom0To0Point4{.type = Type::Number, .low = 0, .high = 0.4};
constexpr Rule uvUnwrapCells{.type = Type::Array, .maxCount = 200000, .item = &integerValueFrom0};
constexpr Rule uvUnwrapFaces{.type = Type::Array, .maxCount = 500000, .item = &integerValueFrom0};
constexpr Property uvUnwrapInputFields[] = {
    {"id", &text4096, true}, {"method", &uvUnwrapMethod}, {"axis", &uvUnwrapAxis},
    {"padding", &numberValueFrom0To0Point4}, {"scale", &numberValueAbove0}, {"cells", &uvUnwrapCells},
    {"faces", &uvUnwrapFaces},
};
constexpr Rule uvUnwrapInput{.type = Type::Object, .properties = uvUnwrapInputFields};

constexpr Property uvTransformInputFields[] = {
    {"id", &text4096, true}, {"translate", &numbersMin2Max2}, {"scale", &numbersMin2Max2},
    {"rotate", &numberValue}, {"pivot", &numbersMin2Max2}, {"flipU", &flagValue}, {"flipV", &flagValue},
    {"normalize", &flagValue}, {"padding", &numberValueFrom0To0Point4}, {"cells", &uvUnwrapCells},
    {"faces", &uvUnwrapFaces},
};
constexpr Rule uvTransformInput{.type = Type::Object, .properties = uvTransformInputFields};

constexpr Rule integerValueFrom64To8192{.type = Type::Integer, .low = 64, .high = 8192};
constexpr Rule numberValueAbove0To32{.type = Type::Number, .exclusiveLow = true, .low = 0, .high = 32};
constexpr Property uvRenderTemplateInputFields[] = {
    {"id", &text4096, true}, {"width", &integerValueFrom64To8192}, {"height", &integerValueFrom64To8192},
    {"background", &text4096}, {"lineColor", &text4096}, {"lineWidth", &numberValueAbove0To32},
    {"fillIslands", &flagValue}, {"includeTexture", &flagValue}, {"labels", &flagValue},
};
constexpr Rule uvRenderTemplateInput{.type = Type::Object, .properties = uvRenderTemplateInputFields};

constexpr std::string_view uvWindowActionTokens[] = {
    "open", "focus", "close", "status",
};
constexpr Rule uvWindowAction{.tokens = uvWindowActionTokens};
constexpr Property uvWindowInputFields[] = {
    {"action", &uvWindowAction, true}, {"id", &text4096},
};
constexpr Rule uvWindowInput{.type = Type::Object, .properties = uvWindowInputFields};

constexpr Rule namesMax200000{.type = Type::Array, .maxCount = 200000, .item = &text4096};
constexpr Property splineOutlineInputFields[] = {
    {"id", &text4096, true}, {"distance", &numberValue, true}, {"segments", &namesMax200000},
    {"inner", &flagValue},
};
constexpr Rule splineOutlineInput{.type = Type::Object, .properties = splineOutlineInputFields};

constexpr Rule splineLineCutLine{.type = Type::Array, .minCount = 2, .maxCount = 1000, .item = &numbersMin2Max2};
constexpr Property splineLineCutInputFields[] = {
    {"id", &text4096, true}, {"line", &splineLineCutLine, true}, {"visibleOnly", &flagValue},
    {"useSelection", &flagValue}, {"segments", &namesMax200000},
};
constexpr Rule splineLineCutInput{.type = Type::Object, .properties = splineLineCutInputFields};

constexpr Rule meshInspectVertices{.type = Type::Array, .maxCount = 10000, .item = &integerValueFrom0};
constexpr Rule numberValueFrom0To180{.type = Type::Number, .low = 0, .high = 180};
constexpr Property meshInspectInputFields[] = {
    {"id", &text4096, true}, {"vertices", &meshInspectVertices}, {"faces", &meshInspectVertices},
    {"topology", &flagValue}, {"angle", &numberValueFrom0To180},
};
constexpr Rule meshInspectInput{.type = Type::Object, .properties = meshInspectInputFields};

constexpr Rule numbersMax750000{.type = Type::Array, .maxCount = 750000, .item = &numberValue};
constexpr Rule meshReplaceIndices{.type = Type::Array, .maxCount = 1500000, .item = &integerValueFrom0};
constexpr Rule integerValueFromMinus1{.type = Type::Integer, .low = -1};
constexpr Rule meshReplaceSourceFaces{.type = Type::Array, .maxCount = 500000, .item = &integerValueFromMinus1};
constexpr Rule numbersMax3000000{.type = Type::Array, .maxCount = 3000000, .item = &numberValue};
constexpr Property meshReplaceInputFields[] = {
    {"id", &text4096, true}, {"vertices", &numbersMax750000, true}, {"indices", &meshReplaceIndices, true},
    {"sourceFaces", &meshReplaceSourceFaces}, {"uv", &numbersMax3000000},
};
constexpr Rule meshReplaceInput{.type = Type::Object, .properties = meshReplaceInputFields};

constexpr std::string_view meshEditOpTokens[] = {
    "addPoint", "lineCut", "bridge", "closeHole", "delete",
};
constexpr Rule meshEditOp{.tokens = meshEditOpTokens};
constexpr std::string_view meshEditModeTokens[] = {
    "vertex", "edge", "polygon",
};
constexpr Rule meshEditMode{.tokens = meshEditModeTokens};
constexpr Rule numberValueAbove0Below1{.type = Type::Number, .exclusiveLow = true, .exclusiveHigh = true, .low = 0, .high = 1};
constexpr Property meshEditInputFields[] = {
    {"id", &text4096, true}, {"op", &meshEditOp, true}, {"mode", &meshEditMode},
    {"vertices", &animationCaptureVertices}, {"faces", &uvUnwrapFaces}, {"edge", &text4096},
    {"t", &numberValueAbove0Below1}, {"face", &integerValueFrom0}, {"barycentric", &numbersMin3Max3},
    {"visibleOnly", &flagValue}, {"useSelection", &flagValue}, {"edges", &namesMax200000},
    {"vertex", &integerValueFrom0}, {"line", &splineLineCutLine},
};
constexpr Rule meshEditInput{.type = Type::Object, .properties = meshEditInputFields};

constexpr Property selectionLoopInputFields[] = {
    {"id", &text4096, true}, {"edge", &text4096, true},
};
constexpr Rule selectionLoopInput{.type = Type::Object, .properties = selectionLoopInputFields};

constexpr Property selectionSoftInputFields[] = {
    {"enabled", &flagValue, true}, {"radius", &numberValueAbove0},
};
constexpr Rule selectionSoftInput{.type = Type::Object, .properties = selectionSoftInputFields};

constexpr Property geometryBevelInputFields[] = {
    {"id", &text4096, true}, {"size", &numberValue, true}, {"edges", &namesMax200000},
    {"vertices", &namesMax200000}, {"round", &flagValue},
};
constexpr Rule geometryBevelInput{.type = Type::Object, .properties = geometryBevelInputFields};

constexpr std::string_view renderExportKindTokens[] = {
    "image", "video",
};
constexpr Rule renderExportKind{.tokens = renderExportKindTokens};
constexpr Property renderExportInputFields[] = {
    {"kind", &renderExportKind, true}, {"start", &integerValueFrom0}, {"end", &integerValueFrom0},
    {"download", &flagValue},
};
constexpr Rule renderExportInput{.type = Type::Object, .properties = renderExportInputFields};

constexpr Rule renderPixelsPoints{.type = Type::Array, .maxCount = 64, .item = &numbersMin2Max2};
constexpr Property renderPixelsInputFields[] = {
    {"points", &renderPixelsPoints, true}, {"linear", &flagValue}, {"view", &integerValueFrom0},
};
constexpr Rule renderPixelsInput{.type = Type::Object, .properties = renderPixelsInputFields};

constexpr Property splineInspectInputFields[] = {
    {"id", &text4096, true}, {"cells", &flagValue},
};
constexpr Rule splineInspectInput{.type = Type::Object, .properties = splineInspectInputFields};

constexpr Property splineReplaceInputFields[] = {
    {"id", &text4096, true}, {"data", &openObject, true},
};
constexpr Rule splineReplaceInput{.type = Type::Object, .properties = splineReplaceInputFields};

constexpr Property splineDeleteInputFields[] = {
    {"id", &text4096, true}, {"vertices", &namesMax100000}, {"segments", &namesMax200000},
};
constexpr Rule splineDeleteInput{.type = Type::Object, .properties = splineDeleteInputFields};

constexpr Property splineBorderInputFields[] = {
    {"id", &text4096, true}, {"segments", &namesMax200000, true}, {"enabled", &flagValue, true},
};
constexpr Rule splineBorderInput{.type = Type::Object, .properties = splineBorderInputFields};

constexpr std::string_view splineTangentsActionTokens[] = {
    "soft", "hard", "equal",
};
constexpr Rule splineTangentsAction{.tokens = splineTangentsActionTokens};
constexpr Property splineTangentsInputFields[] = {
    {"id", &text4096, true}, {"vertices", &namesMax100000, true}, {"action", &splineTangentsAction, true},
};
constexpr Rule splineTangentsInput{.type = Type::Object, .properties = splineTangentsInputFields};

constexpr Property transformApplyInputFields[] = {
    {"ids", &namesMin1Max10000}, {"position", &numbersMin3Max3}, {"rotation", &numbersMin3Max3},
    {"size", &numbersMin3Max3}, {"coordinates", &transformCoordinates},
};
constexpr Rule transformApplyInput{.type = Type::Object, .properties = transformApplyInputFields};

constexpr Rule numbersMin16Max16{.type = Type::Array, .minCount = 16, .maxCount = 16, .item = &numberValue};
constexpr Property transformSetLiveBatchItemsItemFields[] = {
    {"id", &text4096}, {"position", &numbersMin3Max3}, {"rotation", &numbersMin3Max3},
    {"scale", &numbersMin3Max3}, {"matrix", &numbersMin16Max16},
};
constexpr Rule transformSetLiveBatchItemsItem{.type = Type::Object, .properties = transformSetLiveBatchItemsItemFields};

constexpr Rule transformSetLiveBatchItems{.type = Type::Array, .minCount = 1, .maxCount = 4096, .item = &transformSetLiveBatchItemsItem};
constexpr std::string_view transformSetLiveBatchCoordinatesTokens[] = {
    "local", "world",
};
constexpr Rule transformSetLiveBatchCoordinates{.tokens = transformSetLiveBatchCoordinatesTokens};
constexpr Property transformSetLiveBatchInputFields[] = {
    {"items", &transformSetLiveBatchItems, true}, {"coordinates", &transformSetLiveBatchCoordinates},
};
constexpr Rule transformSetLiveBatchInput{.type = Type::Object, .properties = transformSetLiveBatchInputFields};

constexpr const Rule* measureGapFromChoices[] = {&text4096, &namesMin1Max10000};
constexpr Rule measureGapFrom{.choices = measureGapFromChoices};
constexpr std::string_view measureGapModeTokens[] = {
    "all", "projection", "closest", "swept",
};
constexpr Rule measureGapMode{.tokens = measureGapModeTokens};
constexpr Rule numberValueFrom0To1000000000{.type = Type::Number, .low = 0, .high = 1000000000};
constexpr Rule numberValueFrom0Point000001To10{.type = Type::Number, .low = 0.000001, .high = 10};
constexpr Rule namesMin2Max2{.type = Type::Array, .minCount = 2, .maxCount = 2, .item = &text4096};
constexpr const Rule* measureGapSweepExcludePairsItemChoices[] = {&text4096, &namesMin2Max2};
constexpr Rule measureGapSweepExcludePairsItem{.choices = measureGapSweepExcludePairsItemChoices};
constexpr Rule measureGapSweepExcludePairs{.type = Type::Array, .maxCount = 10000, .item = &measureGapSweepExcludePairsItem};
constexpr Property measureGapSweepFields[] = {
    {"min", &numberValue, true}, {"max", &numberValue, true}, {"clearance", &numberValueFrom0To1000000000},
    {"tolerance", &numberValueFrom0Point000001To10}, {"exclude", &namesMax10000},
    {"excludePairs", &measureGapSweepExcludePairs},
};
constexpr Rule measureGapSweep{.type = Type::Object, .properties = measureGapSweepFields};

constexpr Property measureGapInputFields[] = {
    {"from", &measureGapFrom, true}, {"to", &measureGapFrom, true}, {"direction", &numbersMin3Max3},
    {"mode", &measureGapMode}, {"sweep", &measureGapSweep}, {"exclude", &namesMax10000},
    {"excludePairs", &measureGapSweepExcludePairs},
};
constexpr Rule measureGapInput{.type = Type::Object, .properties = measureGapInputFields};

constexpr Rule numberValueFrom0Point000001To1000000000{.type = Type::Number, .low = 0.000001, .high = 1000000000};
constexpr std::string_view beltRouteRollersItemSideTokens[] = {
    "tooth", "back",
};
constexpr Rule beltRouteRollersItemSide{.tokens = beltRouteRollersItemSideTokens};
constexpr Rule integerValueFromMinus1To1{.type = Type::Integer, .low = -1, .high = 1};
constexpr Property beltRouteRollersItemFields[] = {
    {"id", &text4096}, {"center", &numbersMin3Max3}, {"axis", &numbersMin3Max3},
    {"pitchRadius", &numberValueFrom0Point000001To1000000000}, {"side", &beltRouteRollersItemSide},
    {"wrapSign", &integerValueFromMinus1To1}, {"twistDeg", &numberValue}, {"twistAfterDeg", &numberValue},
};
constexpr Rule beltRouteRollersItem{.type = Type::Object, .properties = beltRouteRollersItemFields};

constexpr Rule beltRouteRollers{.type = Type::Array, .maxCount = 256, .item = &beltRouteRollersItem};
constexpr Rule numberValueFrom0Point01To1000000{.type = Type::Number, .low = 0.01, .high = 1000000};
constexpr Rule numberValueFrom0To1000000{.type = Type::Number, .low = 0, .high = 1000000};
constexpr Property beltRouteSectionFields[] = {
    {"width", &numberValueFrom0Point01To1000000}, {"backingOffset", &numberValueFrom0To1000000},
    {"tipOffset", &numberValueFrom0To1000000},
};
constexpr Rule beltRouteSection{.type = Type::Object, .properties = beltRouteSectionFields};

constexpr Rule numberValueFrom0Point5To45{.type = Type::Number, .low = 0.5, .high = 45};
constexpr std::string_view beltRouteCreateModeTokens[] = {
    "none", "spline", "surface",
};
constexpr Rule beltRouteCreateMode{.tokens = beltRouteCreateModeTokens};
constexpr Property beltRouteCreateFields[] = {
    {"mode", &beltRouteCreateMode}, {"name", &text4096}, {"parent", &text4096}, {"material", &text4096},
};
constexpr Rule beltRouteCreate{.type = Type::Object, .properties = beltRouteCreateFields};

constexpr Property beltRouteInputFields[] = {
    {"rollers", &beltRouteRollers, true}, {"closed", &flagValue}, {"startAttachment", &numbersMin3Max3},
    {"endAttachment", &numbersMin3Max3}, {"section", &beltRouteSection}, {"initialTwistDeg", &numberValue},
    {"approxAngleDeg", &numberValueFrom0Point5To45}, {"create", &beltRouteCreate},
};
constexpr Rule beltRouteInput{.type = Type::Object, .properties = beltRouteInputFields};

constexpr Property stockAuditInputFields[] = {
    {"sheets", &measureGapFrom}, {"cutterAllowance", &numberValueFrom0To1000000},
    {"edgeAllowance", &numberValueFrom0To1000000}, {"checkSheetEdge", &flagValue},
};
constexpr Rule stockAuditInput{.type = Type::Object, .properties = stockAuditInputFields};

constexpr std::string_view viewWindowActionTokens[] = {
    "open", "focus", "close",
};
constexpr Rule viewWindowAction{.tokens = viewWindowActionTokens};
constexpr Property viewWindowInputFields[] = {
    {"index", &integerValueFrom0, true}, {"action", &viewWindowAction, true},
};
constexpr Rule viewWindowInput{.type = Type::Object, .properties = viewWindowInputFields};

constexpr Rule numbersMax27{.type = Type::Array, .maxCount = 27, .item = &numberValue};
constexpr std::string_view viewSetShadingTokens[] = {
    "solid", "wireframe", "solid-wire", "isoparms", "solid-isoparms", "off", "render", "render-wire",
    "render-isoparms",
};
constexpr Rule viewSetShading{.tokens = viewSetShadingTokens};
constexpr std::string_view viewSetModeTokens[] = {
    "object", "vertex", "edge", "polygon",
};
constexpr Rule viewSetMode{.tokens = viewSetModeTokens};
constexpr Property viewSetInputFields[] = {
    {"index", &integerValueFrom0}, {"single", &flagValue}, {"camera", &numbersMax27},
    {"shading", &viewSetShading}, {"mode", &viewSetMode}, {"coordinates", &transformCoordinates},
    {"snap", &flagValue}, {"quantize", &flagValue}, {"pivot", &flagValue}, {"uv", &flagValue},
    {"focus", &text4096}, {"focusSelection", &flagValue},
};
constexpr Rule viewSetInput{.type = Type::Object, .properties = viewSetInputFields};

constexpr Property viewProjectInputFields[] = {
    {"point", &numbersMin3Max3, true}, {"id", &text4096},
};
constexpr Rule viewProjectInput{.type = Type::Object, .properties = viewProjectInputFields};

constexpr Property viewPickInputFields[] = {
    {"x", &numberValue, true}, {"y", &numberValue, true},
};
constexpr Rule viewPickInput{.type = Type::Object, .properties = viewPickInputFields};

constexpr Property sceneMergeInputFields[] = {
    {"url", &text4096, true},
};
constexpr Rule sceneMergeInput{.type = Type::Object, .properties = sceneMergeInputFields};

constexpr Rule text{.type = Type::String};
constexpr Property sceneOpenInputFields[] = {
    {"path", &text4096}, {"url", &text}, {"base64", &text}, {"name", &text4096},
};
constexpr Rule sceneOpenInput{.type = Type::Object, .properties = sceneOpenInputFields};

constexpr Property diagnosticsPixelsInputFields[] = {
    {"points", &renderPixelsPoints, true}, {"presentation", &flagValue},
};
constexpr Rule diagnosticsPixelsInput{.type = Type::Object, .properties = diagnosticsPixelsInputFields};

constexpr Property sceneFileSyncInputFields[] = {
    {"verify", &flagValue},
};
constexpr Rule sceneFileSyncInput{.type = Type::Object, .properties = sceneFileSyncInputFields};

constexpr Property sceneFileReloadInputFields[] = {
    {"baseVersion", &text4096, true}, {"version", &text4096, true},
};
constexpr Rule sceneFileReloadInput{.type = Type::Object, .properties = sceneFileReloadInputFields};

constexpr Rule integerValueFrom1To1000{.type = Type::Integer, .low = 1, .high = 1000};
constexpr Property sceneFileChangesInputFields[] = {
    {"offset", &integerValueFrom0}, {"limit", &integerValueFrom1To1000}, {"cursor", &integerValueFrom0},
};
constexpr Rule sceneFileChangesInput{.type = Type::Object, .properties = sceneFileChangesInputFields};

constexpr std::string_view sceneFileRequestActionTokens[] = {
    "open", "saveAs", "save",
};
constexpr Rule sceneFileRequestAction{.tokens = sceneFileRequestActionTokens};
constexpr Rule text255{.type = Type::String, .maxCount = 255};
constexpr Property sceneFileRequestInputFields[] = {
    {"action", &sceneFileRequestAction, true}, {"name", &text255},
};
constexpr Rule sceneFileRequestInput{.type = Type::Object, .properties = sceneFileRequestInputFields};

constexpr Property sceneHostConnectInputFields[] = {
    {"url", &text4096, true}, {"token", &text4096, true},
};
constexpr Rule sceneHostConnectInput{.type = Type::Object, .properties = sceneHostConnectInputFields};

constexpr Property sceneSaveInputFields[] = {
    {"path", &text4096}, {"strictMaterials", &flagValue},
};
constexpr Rule sceneSaveInput{.type = Type::Object, .properties = sceneSaveInputFields};

constexpr Property sceneSaveAsInputFields[] = {
    {"path", &text4096}, {"name", &text4096}, {"ids", &namesMin1Max10000}, {"includeData", &flagValue},
    {"download", &flagValue}, {"createOnly", &flagValue}, {"strictMaterials", &flagValue},
};
constexpr Rule sceneSaveAsInput{.type = Type::Object, .properties = sceneSaveAsInputFields};

constexpr std::string_view sceneExportFormatTokens[] = {
    "hash", "stl", "glb", "ply", "vtk", "3mf", "html",
};
constexpr Rule sceneExportFormat{.tokens = sceneExportFormatTokens};
constexpr Property sceneExportInputFields[] = {
    {"includeData", &flagValue}, {"format", &sceneExportFormat}, {"ids", &namesMin1Max10000},
    {"name", &text4096}, {"transfer", &flagValue}, {"download", &flagValue},
    {"strictMaterials", &flagValue},
};
constexpr Rule sceneExportInput{.type = Type::Object, .properties = sceneExportInputFields};

constexpr Rule integerValueFrom1To1048576{.type = Type::Integer, .low = 1, .high = 1048576};
constexpr Property sceneExportReadInputFields[] = {
    {"id", &text4096, true}, {"offset", &integerValueFrom0}, {"length", &integerValueFrom1To1048576},
};
constexpr Rule sceneExportReadInput{.type = Type::Object, .properties = sceneExportReadInputFields};

constexpr Rule integerValueFrom0To4294967295{.type = Type::Integer, .low = 0, .high = 4294967295};
constexpr Rule integerValueFrom0To1000{.type = Type::Integer, .low = 0, .high = 1000};
constexpr Property diagnosticsReplicasInputFields[] = {
    {"id", &text4096, true}, {"offset", &integerValueFrom0To4294967295},
    {"limit", &integerValueFrom0To1000},
};
constexpr Rule diagnosticsReplicasInput{.type = Type::Object, .properties = diagnosticsReplicasInputFields};

constexpr Rule diagnosticsAppearanceCorners{.type = Type::Array, .maxCount = 64, .item = &integerValueFrom0};
constexpr Property diagnosticsAppearanceInputFields[] = {
    {"id", &text4096, true}, {"corners", &diagnosticsAppearanceCorners},
    {"faces", &diagnosticsAppearanceCorners},
};
constexpr Rule diagnosticsAppearanceInput{.type = Type::Object, .properties = diagnosticsAppearanceInputFields};

constexpr Property diagnosticsMeshInputFields[] = {
    {"id", &text4096, true}, {"geometry", &flagValue}, {"cells", &diagnosticsAppearanceCorners},
    {"volumeOrigin", &numbersMin3Max3},
};
constexpr Rule diagnosticsMeshInput{.type = Type::Object, .properties = diagnosticsMeshInputFields};

constexpr Property diagnosticsNormalsInputFields[] = {
    {"id", &text4096, true}, {"corners", &diagnosticsAppearanceCorners},
};
constexpr Rule diagnosticsNormalsInput{.type = Type::Object, .properties = diagnosticsNormalsInputFields};

constexpr std::string_view meshCreateStorageTokens[] = {
    "auto", "texture",
};
constexpr Rule meshCreateStorage{.tokens = meshCreateStorageTokens};
constexpr Property meshCreateInputFields[] = {
    {"name", &text4096}, {"vertices", &numbersMax750000, true}, {"indices", &meshReplaceIndices, true},
    {"storage", &meshCreateStorage}, {"creaseAngle", &numberValueFrom0To180},
};
constexpr Rule meshCreateInput{.type = Type::Object, .properties = meshCreateInputFields};

constexpr Rule integerValueFrom1To120{.type = Type::Integer, .low = 1, .high = 120};
constexpr Property diagnosticsFrameInputFields[] = {
    {"frames", &integerValueFrom1To120},
};
constexpr Rule diagnosticsFrameInput{.type = Type::Object, .properties = diagnosticsFrameInputFields};

constexpr Rule integerValueFrom0To60000{.type = Type::Integer, .low = 0, .high = 60000};
constexpr Property sceneFileWaitInputFields[] = {
    {"after", &integerValueFrom0, true}, {"timeoutMs", &integerValueFrom0To60000},
};
constexpr Rule sceneFileWaitInput{.type = Type::Object, .properties = sceneFileWaitInputFields};

constexpr Rule text256{.type = Type::String, .maxCount = 256};
constexpr Rule integerValueFrom1To86400{.type = Type::Integer, .low = 1, .high = 86400};
constexpr Property collabJoinInputFields[] = {
    {"name", &text256, true}, {"task", &text4096}, {"ttlSeconds", &integerValueFrom1To86400},
};
constexpr Rule collabJoinInput{.type = Type::Object, .properties = collabJoinInputFields};

constexpr Property collabUpdateInputFields[] = {
    {"session", &text64, true}, {"name", &text256}, {"task", &text4096},
    {"ttlSeconds", &integerValueFrom1To86400},
};
constexpr Rule collabUpdateInput{.type = Type::Object, .properties = collabUpdateInputFields};

constexpr Property collabLeaveInputFields[] = {
    {"session", &text64, true},
};
constexpr Rule collabLeaveInput{.type = Type::Object, .properties = collabLeaveInputFields};

constexpr Property collabParticipantsInputFields[] = {
    {"offset", &integerValueFrom0}, {"limit", &integerValueFrom1To1000},
};
constexpr Rule collabParticipantsInput{.type = Type::Object, .properties = collabParticipantsInputFields};

constexpr Property collabClaimsInputFields[] = {
    {"offset", &integerValueFrom0}, {"limit", &integerValueFrom1To1000}, {"session", &text64},
    {"ids", &namesMin1Max1000}, {"descendants", &flagValue},
};
constexpr Rule collabClaimsInput{.type = Type::Object, .properties = collabClaimsInputFields};

constexpr Property collabClaimInputFields[] = {
    {"session", &text64, true}, {"ids", &namesMin1Max1000, true}, {"task", &text4096},
    {"descendants", &flagValue},
};
constexpr Rule collabClaimInput{.type = Type::Object, .properties = collabClaimInputFields};

constexpr Property collabReleaseInputFields[] = {
    {"session", &text64, true}, {"claim", &text64},
};
constexpr Rule collabReleaseInput{.type = Type::Object, .properties = collabReleaseInputFields};

constexpr Property collabMessageInputFields[] = {
    {"session", &text64, true}, {"to", &text64}, {"text", &text4096, true},
};
constexpr Rule collabMessageInput{.type = Type::Object, .properties = collabMessageInputFields};

constexpr Property collabEventsInputFields[] = {
    {"session", &text64}, {"stream", &text64}, {"after", &integerValueFrom0},
    {"limit", &integerValueFrom1To1000},
};
constexpr Rule collabEventsInput{.type = Type::Object, .properties = collabEventsInputFields};

constexpr Property collabRunExpectedFields[] = {
    {"epoch", &text4096, true}, {"revision", &integerValueFrom0, true},
};
constexpr Rule collabRunExpected{.type = Type::Object, .properties = collabRunExpectedFields};

constexpr Property collabRunInputFields[] = {
    {"session", &text64, true}, {"requestId", &text128, true}, {"name", &text4096, true},
    {"args", &openObject}, {"document", &text64}, {"expected", &collabRunExpected},
};
constexpr Rule collabRunInput{.type = Type::Object, .properties = collabRunInputFields};

constexpr Property collabRequestInputFields[] = {
    {"session", &text64, true}, {"requestId", &text128, true}, {"includeResult", &flagValue},
};
constexpr Rule collabRequestInput{.type = Type::Object, .properties = collabRequestInputFields};

// One row per public operation. The order is the numeric ABI.
constexpr CommandSpec definitions[] = {
    {Operation::Ungroup, "scene.ungroup", Atomic | CommitReceipt, ResultType::PromotedObjects,
     R"help(Ungroup selected Group roots, preserving child world transforms in one Undo.)help", &ungroupInput},
    {Operation::Batch, "api.batch", CommitReceipt, ResultType::BatchReceipt,
     R"help(Run commands in one FIFO slot. Use as and $ref for earlier results. Ordinary errors retain completed edits. Atomic commands share one Undo or roll back.)help", &batchInput},
    {Operation::Group, "scene.group", Atomic | CommitReceipt, ResultType::BranchObject,
     R"help(Group selected roots at the first Browser row, preserving hierarchy and world transforms.)help", &groupInput},
    {Operation::Create, "scene.create", Atomic | CommitReceipt, ResultType::Handler,
     R"help(Create a primitive, editable spline, group, Target, light or generator. New groups and Targets start at the parent origin. Explicit names are preserved. Omitted names use the final parameters. Parent and inputs accept object IDs or hashes.)help", &createInput},
    {Operation::Update, "scene.update", Atomic | CommitReceipt, ResultType::Handler,
     R"help(Update metadata and parameters in one Undo. Target references resolve to a HASH. The final parent and reference must not create a transform cycle.)help", &updateInput},
    {Operation::Select, "scene.select", CommitReceipt, ResultType::Selection,
     R"help(Select objects or Vertex/Polygon components on one editable mesh or spline. Spline keys can include segment and handle IDs in Edge/Vertex. Object selection returns objects and ids in authored order, count and primary (the first requested hash or null).)help", &selectInput},
    {Operation::Transform, "transform.set", Atomic | CommitReceipt, ResultType::Handler,
     R"help(Set Position/Rotation/Size axis. Optional ids target whole objects in world coordinates by default and leave them selected in Object mode with Pivot Edit off; omit ids for the current object/component selection. One native Undo.)help", &transformInput},
    {Operation::History, "edit.history", CommitReceipt, ResultType::History,
     R"help(Undo or redo one transaction. Return the current selection and changed (false on an empty stack). Status and inspect report both depths, memory and host labels. Clear discards both stacks and returns status. Excluded from atomic batches.)help", &historyInput},
    {Operation::Inspect, "scene.inspect", ReadOnly | Atomic | CommitReceipt, ResultType::SceneDescription,
     R"help(Read scene, selection, camera and performance state. Groups and Targets report direct inputs in authored order and world bounds in mm. Empty branches use a 12 pixel helper radius in the active view. No geometry readback.)help", &noArguments},
    {Operation::Connect, "scene.connect", Atomic | CommitReceipt, ResultType::Handler,
     R"help(Convert one stage and connect compatible selected object families.)help", &connectInput},
    {Operation::Convert, "scene.convert", Atomic | CommitReceipt, ResultType::Handler,
     R"help(One To Editable step: Unite -> evaluated polygon mesh; parametric solid -> spline patch -> polygon mesh; parametric curve -> editable spline; Instance -> independent authored hierarchy; Group, Cloner or Symmetry -> named group of editable evaluated objects.)help", &convertInput},
    {Operation::Duplicate, "scene.duplicate", Atomic | CommitReceipt, ResultType::PromotedObjects,
     R"help(Copy the requested branches in one Undo and return the copied roots in document order.)help", &duplicateInput},
    {Operation::TagList, "tag.list", ReadOnly, ResultType::Handler,
     R"help(Open Plugins and list installed native plugin tags without executing unused modules.)help", &noArguments},
    {Operation::TagSet, "tag.set", Write, ResultType::Handler,
     R"help(Assign, edit, add or remove a registered plugin tag on native objects/groups in one Undo transaction. Existing tag identity is preserved; multiple-instance tags accept add:true or uid.)help", &tagSetInput},
    {Operation::TagRead, "tag.read", ReadOnly, ResultType::Handler,
     R"help(Read validated registered plugin tag parameters and stable tag identities without loading unused modules.)help", &tagReadInput},
    {Operation::PluginsList, "plugins.list", ReadOnly, ResultType::Handler,
     R"help(Open Plugins and list installed metadata without executing unused JavaScript.)help", &noArguments},
    {Operation::PluginsDescribe, "plugins.describe", ReadOnly, ResultType::Handler,
     R"help(Load and discover one plugin operation registry and argument schemas.)help", &pluginsDescribeInput},
    {Operation::PluginsCommand, "plugins.command", Write, ResultType::Handler,
     R"help(Run a registered plugin operation after schema validation. Slice starts a background job; status observes completion.)help", &pluginsCommandInput},
    {Operation::PluginsCreate, "plugins.create", Write, ResultType::Handler,
     R"help(Load one installed plugin and add its object using native Undo.)help", &pluginsCreateInput},
    {Operation::CurvesInspect, "curves.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect open Curves channels, dependency plot mode (time, 2d or 3d surface), axis assignment and computed surface triangulation.)help", &noArguments},
    {Operation::CurvesView, "curves.view", Write, ResultType::Handler,
     R"help(Open or close Curves and switch between Time, 2D Y(X) curve and 3D Z(X,Y) surface dependency modes.)help", &curvesViewInput},
    {Operation::SceneCatalogue, "scene.catalogue", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read implemented parameter choices and manufacturer dimensions for a primitive without creating geometry. Hardware size and length choices depend on family.)help", &sceneCatalogueInput},
    {Operation::ProgramsDescribe, "programs.describe", ReadOnly | DataOnly, ResultType::Handler,
     R"help(Describe Scene Control execution, panel registration and descriptor format. Does not run source.)help", &noArguments},
    {Operation::ProgramsStatus, "programs.status", ReadOnly | DataOnly, ResultType::Handler,
     R"help(Inspect current program instances, contexts and bounded execution diagnostics without waiting for user code.)help", &programsStatusInput},
    {Operation::ProgramsPanel, "programs.panel", DataOnly, ResultType::Handler,
     R"help(Inspect, open, focus, close or configure the Scene Control panel (or a specific surface by id, including switching between overlay and external window).)help", &programsPanelInput},
    {Operation::ProgramsSurfaces, "programs.surfaces", DataOnly, ResultType::Handler,
     R"help(Manage unlimited Scene Control inline overlays and external windows (list, inspect, open, focus, close, update placement/mode, remove, or toggle fullscreen).)help", &programsSurfacesInput},
    {Operation::ProgramsStart, "programs.start", DataOnly, ResultType::Handler,
     R"help(Start a persisted Scene program outside the command queue; returns a job receipt immediately. Main JavaScript and named Workers are supported.)help", &programsStartInput},
    {Operation::ProgramsStop, "programs.stop", DataOnly, ResultType::Handler,
     R"help(Invalidate managed API access immediately and cooperatively release one instance. Does not promise to interrupt arbitrary synchronous main-thread code.)help", &programsStartInput},
    {Operation::ProgramsRestart, "programs.restart", DataOnly, ResultType::Handler,
     R"help(Stop then start one program as a managed asynchronous job; source and dependency revisions are rechecked.)help", &programsStartInput},
    {Operation::ProgramsInvoke, "programs.invoke", DataOnly, ResultType::Handler,
     R"help(Invoke a running program method outside the Frame FIFO and return a job receipt. This structured API accepts JSON; native SDK messaging separately supports transferables.)help", &programsInvokeInput},
    {Operation::ProgramsJob, "programs.job", ReadOnly | DataOnly, ResultType::Handler,
     R"help(Read one bounded runtime job result/error. Pending, failed and cancelled work are distinct from completed work.)help", &programsJobInput},
    {Operation::ProgramsTerminateContext, "programs.terminateContext", DataOnly, ResultType::Handler,
     R"help(Force-terminate a named Worker context and report every affected instance. This does not roll back prior scene changes.)help", &programsTerminateContextInput},
    {Operation::AuthorDataGet, "authorData.get", ReadOnly | DataOnly | Authoring | DetachedReply, ResultType::Handler,
     R"help(Read inert scene/object author records without activating plugins or settling GPU work.)help", &authorDataGetInput},
    {Operation::AuthorDataInspect, "authorData.inspect", ReadOnly | DataOnly | Authoring | DetachedReply, ResultType::Handler,
     R"help(Inspect inert author records and exact typed reference availability.)help", &authorDataGetInput},
    {Operation::AuthorDataReplace, "authorData.replace", Authoring | DetachedReply | NativeFields, ResultType::Handler,
     R"help(Replace native author records atomically with revision checks. Sources stay inert; ready program descriptors reconcile asynchronously outside this transaction.)help", &authorDataReplaceInput},
    {Operation::FieldsList, "fields.list", ReadOnly | DataOnly | Authoring | NativeFields, ResultType::Handler,
     R"help(Discover native metadata and scalar/enum parameters, including declared units/ranges and authoring access, without loading plugins.)help", &authorDataGetInput},
    {Operation::FieldsRead, "fields.read", ReadOnly | DataOnly | Authoring | NativeFields, ResultType::Handler,
     R"help(Read native metadata or a current scalar/enum parameter; observation is not simulation completion.)help", &fieldsReadInput},
    {Operation::FieldsReadBatch, "fields.readBatch", ReadOnly | DataOnly | Authoring, ResultType::Handler,
     R"help(Read up to 128 ordered native fields in one synchronous epoch/frame observation; per-item availability, bounded output, no settlement.)help", &fieldsReadBatchInput},
    {Operation::FieldsWrite, "fields.write", Authoring | NativeFields, ResultType::Handler,
     R"help(Write metadata and declared non-animated scalar parameters with epoch/revision CAS; preflight every target before one native Undo transaction.)help", &fieldsWriteInput},
    {Operation::AppDescribe, "app.describe", ReadOnly | Atomic, ResultType::Handler,
     R"help(Discover API version, supported object parameters, units and limitations.)help", &noArguments},
    {Operation::ViewSolo, "view.solo", Write, ResultType::Handler,
     R"help(Isolate the selected objects and descendants without changing saved visibility flags. An empty selection cannot enable Solo.)help", &viewSoloInput},
    {Operation::DiagnosticsImport, "diagnostics.import", ReadOnly, ResultType::Handler,
     R"help(Read the last successful import report, including HASH unavailable plugins/tags and omitted extension records, or interchange omissions and approximations. No geometry readback.)help", &noArguments},
    {Operation::DiagnosticsSoftSelection, "diagnostics.softSelection", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read actual soft influence weights for selected mesh vertex IDs without retaining CPU geometry.)help", &diagnosticsSoftSelectionInput},
    {Operation::MorphEdit, "morph.edit", Write, ResultType::Handler,
     R"help(Morph Tag r248: edit pose trajectories in the native Curves editor, set region keys/options, and solve selected component targets. Display weights and pose frames use 0..100; region angles use degrees.)help", &morphEditInput},
    {Operation::MorphImportSkeleton, "morph.importSkeleton", Write, ResultType::Handler,
     R"help(Import a skeletal animation from a glTF/GLB (same-origin URL or base64) and bake it into native Morph Tag linear poses + timeline keyframes on an existing spline_patch/mesh (or newly imported skinned mesh). Spline cages automatically rotate incident cubic handles via 3x3 polar decomposition.)help", &morphImportSkeletonInput},
    {Operation::PhysicsInspect, "physics.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect spline cage vertex-mass physics configuration, dynamic/pinned counts, and runtime energy/displacement.)help", &convertInput},
    {Operation::PhysicsConfigure, "physics.configure", Write, ResultType::Handler,
     R"help(Configure or remove spline cage vertex-mass XPBD physics (gravity in mm/s^2, damping, stretch/bend/follow stiffness, substeps, groundY, sphere/capsule colliders) in one Undo.)help", &physicsConfigureInput},
    {Operation::PhysicsSetMasses, "physics.setMasses", Write, ResultType::Handler,
     R"help(Assign per-vertex masses on a spline cage (0 = pinned/kinematic, > 0 = dynamic mass) in one Undo.)help", &physicsSetMassesInput},
    {Operation::PhysicsStep, "physics.step", Write, ResultType::Handler,
     R"help(Advance spline cage vertex-mass physics by 1..600 steps (default 1 step at dt=1/60 s) and push updated cage & handles directly to GPU.)help", &physicsStepInput},
    {Operation::PhysicsReset, "physics.reset", Write, ResultType::Handler,
     R"help(Reset spline cage vertex-mass physics back to its rest pose and zero velocities.)help", &physicsResetInput},
    {Operation::AnimationKey, "animation.key", Atomic, ResultType::Handler,
     R"help(Set a native PSR or numeric attribute key using the shared curve editor and editor Undo.)help", &animationKeyInput},
    {Operation::AnimationSeek, "animation.seek", Write, ResultType::Handler,
     R"help(Evaluate all native transform, parameter, material and tag curves at a frame. An optional fromFrame guards a paused playhead. Set includeObjects to false for a compact acknowledgement.)help", &animationSeekInput},
    {Operation::AnimationTrajectory, "animation.trajectory", ReadOnly, ResultType::Handler,
     R"help(Read position key vertices, spatial tangent vectors and evaluated world positions without creating scene objects.)help", &animationTrajectoryInput},
    {Operation::AnimationTangent, "animation.tangent", Atomic, ResultType::Handler,
     R"help(Edit a native position key spatial tangent in parent coordinates, preserving its time handles and editor Undo.)help", &animationTangentInput},
    {Operation::AnimationCapture, "animation.capture", Write, ResultType::Handler,
     R"help(Capture selected spline controls or selected/explicit mesh vertices into native XYZ curves at the current timeline frame.)help", &animationCaptureInput},
    {Operation::AnimationLoop, "animation.loop", Write, ResultType::Handler,
     R"help(Enable or disable continuous simulation at timeline wrap.)help", &viewSoloInput},
    {Operation::AnimationPlay, "animation.play", Write, ResultType::Handler,
     R"help(Start the shared 60 fps timeline and await each simulation frame.)help", &noArguments},
    {Operation::AnimationPause, "animation.pause", Write, ResultType::Handler,
     R"help(Pause the shared timeline after its current simulation frame.)help", &noArguments},
    {Operation::AnimationSampleTransforms, "animation.sampleTransforms", ReadOnly | Atomic, ResultType::Handler,
     R"help(Sample native affine world matrices at physical seconds, including parent, Target and camera transforms, without seeking the timeline.)help", &animationSampleTransformsInput},
    {Operation::AnimationInspect, "animation.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read authored animation channels from the same timeline/curve editor.)help", &physicsResetInput},
    {Operation::EditCopy, "edit.copy", Write, ResultType::Handler,
     R"help(Copy selected native objects to the GPU-owned clipboard, preserving source-time geometry and authoring.)help", &noArguments},
    {Operation::EditPaste, "edit.paste", Write, ResultType::Handler,
     R"help(Paste an independent clipboard copy through the native copy Undo transaction.)help", &noArguments},
    {Operation::DocsGet, "docs.get", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read the full current scene documentation and concurrency version.)help", &noArguments},
    {Operation::DocsCreate, "docs.create", Write, ResultType::Handler,
     R"help(Create scene documentation with expected version; stored in native HASH.)help", &docsCreateInput},
    {Operation::DocsUpdate, "docs.update", Write, ResultType::Handler,
     R"help(Replace current documentation only at the expected version.)help", &docsCreateInput},
    {Operation::DocsDelete, "docs.delete", Write, ResultType::Handler,
     R"help(Delete documentation only at the expected version.)help", &docsDeleteInput},
    {Operation::DocsReplace, "docs.replace", Write, ResultType::Handler,
     R"help(Replace an exact UTF-16 text range with version and original text checks.)help", &docsReplaceInput},
    {Operation::DocsSearch, "docs.search", ReadOnly | Atomic | DetachedReply, ResultType::Handler,
     R"help(Search literal text in scene documentation; at most 1000 matches.)help", &docsSearchInput},
    {Operation::DocsInspect, "docs.inspect", ReadOnly | Atomic | DetachedReply, ResultType::Handler,
     R"help(Inspect documentation presence and native HASH references without deleting stale mentions.)help", &noArguments},
    {Operation::InstanceFiles, "instance.files", ReadOnly, ResultType::Handler,
     R"help(Inspect linked-file instances, loaded content versions, errors and granted project folder identities. Pending changes settle through the native importer.)help", &noArguments},
    {Operation::SceneNew, "scene.new", ReplaceDocument | ResetDocument, ResultType::Handler,
     R"help(Create an empty document using the native scene lifecycle; reset file target, materials, timeline and history.)help", &noArguments},
    {Operation::SceneDelete, "scene.delete", Atomic, ResultType::Handler,
     R"help(Delete explicit objects and descendants using the normal recoverable editor Undo.)help", &sceneDeleteInput},
    {Operation::SelectionInvert, "selection.invert", Write, ResultType::Handler,
     R"help(Invert vertices, edges or polygons within the active editable objects.)help", &noArguments},
    {Operation::SelectionRectangle, "selection.rectangle", Write, ResultType::Handler,
     R"help(Select the objects/components inside a CSS rectangle using the native GPU marquee operation.)help", &selectionRectangleInput},
    {Operation::SelectionPick, "selection.pick", Write, ResultType::Handler,
     R"help(Pick at CSS client coordinates in the main window or the specified view window, optionally select the connected component. Object Replace clicks within 8 CSS pixels cycle through transparent owners; with Solid off, only displayed lines are hit. Selection mode comes from view.set or scene.select.)help", &selectionPickInput},
    {Operation::MaterialRename, "material.rename", Atomic, ResultType::Handler,
     R"help(Rename a shared material in one Undo step.)help", &materialRenameInput},
    {Operation::MaterialCreate, "material.create", Atomic, ResultType::Handler,
     R"help(Create a material with native percentage parameters h/s/l/emm/rough/metal/opac (transparency)/bump/heightBump/sss, ior (1 to 4), sssRadius (mean free path in mm) and normalY (+1 OpenGL / -1 DirectX) and native Undo. Without a normal image, bump controls OpenGL normals estimated from base color.)help", &materialCreateInput},
    {Operation::MaterialTexture, "material.texture", Write, ResultType::Handler,
     R"help(Load, instance or remove a material image through the editor. asset reuses an existing image UID and preserves target slot settings. Packed ORM shares one asset; channel selects R/G/B/A or luminance.)help", &materialTextureInput},
    {Operation::MaterialAssign, "material.assign", Atomic, ResultType::Handler,
     R"help(Assign a material to an owner, persistent named patch surface(s), explicit patch cells/keys, explicit triangle IDs, or the current polygon/Spline Patch cell selection.)help", &materialAssignInput},
    {Operation::MaterialSurfaces, "material.surfaces", Atomic, ResultType::Handler,
     R"help(List, define, delete, or validate persistent named patch surfaces (stored by canonical cell edge-key signatures across tessellation rebuilds and HASH save/open).)help", &materialSurfacesInput},
    {Operation::DiagnosticsMaterials, "diagnostics.materials", ReadOnly | Atomic, ResultType::Handler,
     R"help(Validate all material tags, named patch surfaces, and face masks across the scene or a single object before saving.)help", &physicsResetInput},
    {Operation::MaterialRemove, "material.remove", Atomic, ResultType::Handler,
     R"help(Remove material tags from an object through the native tag deletion transaction. Omit tag to remove all its material tags.)help", &materialRemoveInput},
    {Operation::UvInspect, "uv.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect UV coordinates, bounds, area, island count, flipped polygons/patches, and active texture metadata on a spline_patch or polygon mesh.)help", &uvInspectInput},
    {Operation::UvSet, "uv.set", Atomic, ResultType::Handler,
     R"help(Create, replace, partially update, or remove UV coordinates on a spline_patch (face-varying per cell) or polygon mesh (per triangle corner) in one native Undo.)help", &uvSetInput},
    {Operation::UvUnwrap, "uv.unwrap", Atomic, ResultType::Handler,
     R"help(Generate non-overlapping or projected UVs (atlas, box, planar, cylindrical, spherical, grid) on a spline_patch or polygon mesh in one native Undo.)help", &uvUnwrapInput},
    {Operation::UvTransform, "uv.transform", Atomic, ResultType::Handler,
     R"help(Translate, scale, rotate, flip, or normalize UV coordinates (whole object or selected cells/faces) in one native Undo.)help", &uvTransformInput},
    {Operation::UvRenderTemplate, "uv.renderTemplate", ReadOnly, ResultType::Handler,
     R"help(Render a UV layout wireframe template PNG (up to 8192x8192) for AI texture painting or inspection.)help", &uvRenderTemplateInput},
    {Operation::UvWindow, "uv.window", Write, ResultType::Handler,
     R"help(Open, focus, close, or inspect the detached uvedit UV inspection window.)help", &uvWindowInput},
    {Operation::SplineOutline, "spline.outline", Atomic, ResultType::Handler,
     R"help(Offset segments whose two endpoints are selected, or explicitly supplied cubic segments, on a Float64 worker with one Undo transaction.)help", &splineOutlineInput},
    {Operation::SplineLineCut, "spline.lineCut", Atomic, ResultType::Handler,
     R"help(Cut editable cubic splines with a finite screen polyline, preserving curves and connecting intersections inside filled cells in one Undo. Explicit segments restrict subdivision to those edges. Set useSelection to false to cut across the editable surface.)help", &splineLineCutInput},
    {Operation::MeshInspect, "mesh.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read explicit native vertex/triangle IDs and positions (up to 32 MiB). Topology reports exact-position welded incidence, raw dihedral angles and the applicable crease policy. An optional angle override is only for polygons.)help", &meshInspectInput},
    {Operation::MeshReplace, "mesh.replace", Atomic, ResultType::Handler,
     R"help(Replace an editable polygon mesh through native topology publication and one Undo. sourceFaces maps each new triangle to its old material selection; -1 is unassigned. Existing UV requires explicit new corner UVs. Morph owners reject.)help", &meshReplaceInput},
    {Operation::MeshEdit, "mesh.edit", Atomic, ResultType::Handler,
     R"help(Edit native polygon topology in one Undo transaction. Add Point uses a min:max edge key with t measured from the lower vertex ID, or a face and barycentric weights. Line Cut takes CSS screen points in the active view. Set useSelection to false to ignore the current component selection. Bridge requires boundary edge keys min:max. Delete removes selected vertex/edge incident faces or selected polygons.)help", &meshEditInput},
    {Operation::SelectionLoop, "selection.loop", Write, ResultType::Handler,
     R"help(Follow a polygon edge loop using the Frame direction/length rule. Edge keys are minVertex:maxVertex.)help", &selectionLoopInput},
    {Operation::SelectionSoft, "selection.soft", Write, ResultType::Handler,
     R"help(Enable surface-distance cosine falloff for vertex transforms. Radius is in world millimetres.)help", &selectionSoftInput},
    {Operation::GeometryBevel, "geometry.bevel", Atomic, ResultType::Handler,
     R"help(Bevel selected authored spline vertices/edges using the original Float64 profile kernel. Polygon mesh Bevel is unavailable.)help", &geometryBevelInput},
    {Operation::MeshToSplinePatch, "mesh.toSplinePatch", Atomic, ResultType::Handler,
     R"help(Recognize polygon surfaces as editable spline cages. A partial result groups the recognized patch and the remaining polygon mesh.)help", &convertInput},
    {Operation::RenderStart, "render.start", Write, ResultType::Handler,
     R"help(Toggle the enabled Camera's viewport preview.)help", &noArguments},
    {Operation::RenderExport, "render.export", Write, ResultType::Handler,
     R"help(Render the current frame as AVIF/WebP or the inclusive animation range as HEVC/AV1/H.264 MP4 at Camera output resolution.)help", &renderExportInput},
    {Operation::RenderStop, "render.stop", Write, ResultType::Handler,
     R"help(Stop Camera rendering or export and hide its preview.)help", &noArguments},
    {Operation::RenderPixels, "render.pixels", ReadOnly, ResultType::Handler,
     R"help(Read display RGBA (or linear HDR radiance for Path tracer) at up to 64 normalized coordinates in the last Camera output or active Path tracer view.)help", &renderPixelsInput},
    {Operation::RenderInspect, "render.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read Camera viewport preview and export status.)help", &noArguments},
    {Operation::SplineInspect, "spline.inspect", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read one authored/evaluated spline cage; optional cells returns freshly resolved editable cell loops.)help", &splineInspectInput},
    {Operation::SplineReplace, "spline.replace", Atomic, ResultType::Handler,
     R"help(Replace an editable spline/patch cage in one Undo transaction. Validated by the HASH codec and shared spline kernel.)help", &splineReplaceInput},
    {Operation::SplineRebuild, "spline.rebuild", Atomic, ResultType::Handler,
     R"help(Rebuild a surface from source with a fresh resolver; diagnostic oracle, no source or Undo changes.)help", &convertInput},
    {Operation::SplineDelete, "spline.delete", Atomic, ResultType::Handler,
     R"help(Dissolve spline vertices along unbranched paths or cut explicit segments in one Undo.)help", &splineDeleteInput},
    {Operation::SplineBorder, "spline.border", Atomic, ResultType::Handler,
     R"help(Set or clear geometric border segments and resolve the smaller fill region out of the surface.)help", &splineBorderInput},
    {Operation::SplineTangents, "spline.tangents", Atomic, ResultType::Handler,
     R"help(Set Soft/Hard/Equal Tangents on explicit authored vertex IDs; uses the UI spline command.)help", &splineTangentsInput},
    {Operation::TransformApply, "transform.apply", Atomic, ResultType::Handler,
     R"help(Set Position/Rotation/Size in ONE native Undo. Optional ids address whole objects (default World, Object mode, Pivot Edit off) and leave targets selected; otherwise uses current selection. Millimetres/degrees. Size uses initial axes, then rotation, then position. Flat dimensions stay zero.)help", &transformApplyInput},
    {Operation::TransformSetLiveBatch, "transform.setLiveBatch", Write, ResultType::Handler,
     R"help(High-rate non-Undo batch transform update for virtual controllers and live kinematics (mm/degrees). Updates local or world transforms without recording Undo or changing selection.)help", &transformSetLiveBatchInput},
    {Operation::MeasureGap, "measure.gap", ReadOnly | Atomic, ResultType::Handler,
     R"help(Measure directional signed projection gap, exact 3D surface-to-surface closest points (including Instance/Symmetry/Cloner copies), and optional swept travel clearance along a direction. Uses shared C++23/WASM BVH exact triangle-triangle and 1-Lipschitz swept solver. Does not change selection.)help", &measureGapInput},
    {Operation::BeltRoute, "belt.route", Atomic, ResultType::Handler,
     R"help(Solve exact belt pitch-line routing (external/internal common tangents, 3D span twists, pulley wrap angles, invariant pitch length) using the shared C++23/WASM kernel, and optionally create a pitch-line spline or 3D belt surface in 1 Undo.)help", &beltRouteInput},
    {Operation::StockAudit, "stock.audit", ReadOnly | Atomic, ResultType::Handler,
     R"help(Audit stock sheet cut layouts using the shared C++23/WASM kernel: separate consumed (installed) part area from unconsumed spares and flag contour gaps below cutterAllowance.)help", &stockAuditInput},
    {Operation::ViewWindows, "view.windows", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect main and additional independent camera instances sharing one live scene and GPU device.)help", &noArguments},
    {Operation::ViewWindow, "view.window", CloseView, ResultType::Handler,
     R"help(Open an additional independent view from a main view (0..3), or focus/close an additional instance. Opening needs browser popup permission. Main views remain in place.)help", &viewWindowInput},
    {Operation::ViewSet, "view.set", Write, ResultType::Handler,
     R"help(Set active view, single/quad, shading, selection mode and transform options; focus an object if requested.)help", &viewSetInput},
    {Operation::ViewProject, "view.project", ReadOnly | Atomic, ResultType::Handler,
     R"help(Project a world point (or local point on an object) to CSS screen coordinates in the active view.)help", &viewProjectInput},
    {Operation::ViewPick, "view.pick", ReadOnly | Atomic, ResultType::Handler,
     R"help(Read navigation world-space target under a CSS screen point: native mesh, plugin surface, visible spline or finite XZ guide fallback.)help", &viewPickInput},
    {Operation::SceneMerge, "scene.merge", MergeDocument, ResultType::Handler,
     R"help(Merge a same-origin scene URL into the current scene using native import and one Undo.)help", &sceneMergeInput},
    {Operation::SceneOpen, "scene.open", ReplaceDocument | ResetDocument, ResultType::Handler,
     R"help(Open an authorized local HASH path through the file host, or a same-origin HASH/OBJ/STL/glTF/GLB/PLY/VTK/3MF/SVG/STEP/DXF URL, or base64 + filename (no inline file-size cap). Replaces the current scene using the normal importer.)help", &sceneOpenInput},
    {Operation::SceneShare, "scene.share", ReadOnly | SaveDocument, ResultType::Handler,
     R"help(Return a portable v1 scene link containing gzip-compressed HASH, without uploading or changing clipboard.)help", &noArguments},
    {Operation::DiagnosticsPixels, "diagnostics.pixels", ReadOnly, ResultType::Handler,
     R"help(Read up to 64 RGBA pixels at active-view CSS coordinates. presentation includes native component hover; SVG overlays are excluded.)help", &diagnosticsPixelsInput},
    {Operation::SceneFile, "scene.file", ReadOnly | DataOnly | IOStatus, ResultType::Handler,
     R"help(Inspect the current project file binding, browser permission request and last host receipt.)help", &noArguments},
    {Operation::SceneFileSync, "scene.file.sync", ReplaceDocument, ResultType::Handler,
     R"help(Check the saved project version. A clean scene follows disk changes; a dirty scene retains its draft. Set verify to check the content even if metadata is unchanged.)help", &sceneFileSyncInput},
    {Operation::SceneFileReload, "scene.file.reload", ReplaceDocument, ResultType::Handler,
     R"help(Replace this draft with the reviewed disk version. Obtain both versions from scene.file first.)help", &sceneFileReloadInput},
    {Operation::SceneFileChanges, "scene.file.changes", ReadOnly | DataOnly | IOStatus, ResultType::Handler,
     R"help(Read saved changes by event cursor, with paged objects and properties. Omit cursor for the latest change.)help", &sceneFileChangesInput},
    {Operation::SceneFileRequest, "scene.file.request", Write, ResultType::Handler,
     R"help(Use the native browser picker for HASH open/saveAs, or renew permission and save. With browser activation it starts immediately; otherwise returns pending with an existing toolbar button target. Inspect scene.file for completion.)help", &sceneFileRequestInput},
    {Operation::SceneFileCancel, "scene.file.cancel", Write, ResultType::Handler,
     R"help(Cancel a pending file request before its native picker starts.)help", &noArguments},
    {Operation::SceneHostConnect, "scene.host.connect", Write, ResultType::Handler,
     R"help(Attach an authorized local filesystem host to this PWA document without reload. Use the URL and ephemeral token printed by tools/file-host.mjs.)help", &sceneHostConnectInput},
    {Operation::SceneHostDisconnect, "scene.host.disconnect", Write, ResultType::Handler,
     R"help(Disconnect this document from its local loopback file host without changing the current scene or file target.)help", &noArguments},
    {Operation::SceneSave, "scene.save", SaveDocument, ResultType::Handler,
     R"help(Save HASH to the current file, or bind an authorized local path. Streams without the inline data limit. Set strictMaterials:true to reject saving when material diagnostics report unresolved surfaces or stale masks.)help", &sceneSaveInput},
    {Operation::SceneSaveAs, "scene.saveAs", SaveDocument, ResultType::Handler,
     R"help(Save HASH to an authorized local path and bind it. Set createOnly to require a new file. Set strictMaterials:true to reject saving on material warnings. Omit path to hand a named HASH file to the AI as a chunk-readable Blob transfer. ids exports a part with descendants/dependencies; download optionally requests a browser download. No picker or 16 MiB limit.)help", &sceneSaveAsInput},
    {Operation::SceneExport, "scene.export", ReadOnly | SaveDocument, ResultType::Handler,
     R"help(Serialize HASH (default), a self-contained HTML Player with Scene Control and bundled dependencies, or visible evaluated STL/PLY/VTK/3MF/GLB. HTML export preserves the current HASH file binding. ids exports only HASH parts, descendants and declared dependencies in world placement. includeData returns uncapped base64; transfer returns a Blob URL and chunk reader for large files. Release transfers after saving.)help", &sceneExportInput},
    {Operation::SceneExportRead, "scene.export.read", ReadOnly | DataOnly, ResultType::Handler,
     R"help(Read a retained export transfer as base64, up to 1 MiB per call. Pass the byte offset from the previous nextOffset. File length has no 16 MiB cap.)help", &sceneExportReadInput},
    {Operation::SceneExportRelease, "scene.export.release", ReadOnly | DataOnly, ResultType::Handler,
     R"help(Release an AI export Blob and revoke its download URL after the receiving chat has saved the file. Safe to repeat.)help", &convertInput},
    {Operation::DiagnosticsReplicas, "diagnostics.replicas", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect shared derived occurrences, triangle counts and placement matrices without geometry readback.)help", &diagnosticsReplicasInput},
    {Operation::DiagnosticsAppearance, "diagnostics.appearance", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect imported UV corners and material polygon sets with explicit bounded GPU readback.)help", &diagnosticsAppearanceInput},
    {Operation::DiagnosticsMesh, "diagnostics.mesh", ReadOnly | Atomic, ResultType::Handler,
     R"help(Explicit geometry validation/digest (up to 32 MiB readback), or lightweight mesh summary.)help", &diagnosticsMeshInput},
    {Operation::DiagnosticsNormals, "diagnostics.normals", ReadOnly | Atomic, ResultType::Handler,
     R"help(Inspect native shading aliases and sampled corner normals (up to 32 MiB temporary GPU readback).)help", &diagnosticsNormalsInput},
    {Operation::MeshCreate, "mesh.create", Atomic, ResultType::Handler,
     R"help(Create explicit triangle geometry in millimetres; storage auto/buffer or texture-backed. For large assets use scene.open.)help", &meshCreateInput},
    {Operation::DiagnosticsFrame, "diagnostics.frame", ReadOnly | Atomic, ResultType::Handler,
     R"help(Render frames and collect CPU/GPU timing; no selection or scene changes.)help", &diagnosticsFrameInput},
    {Operation::SceneFileWait, "scene.file.wait", ReadOnly | Coordination, ResultType::Handler,
     R"help(Wait for a saved project or linked-file change after a cursor from scene.file. Returns immediately on a missed update and releases the editor while waiting.)help", &sceneFileWaitInput},
    {Operation::CollabJoin, "collab.join", Coordination, ResultType::Handler,
     R"help(Join this Frame page as a chat/agent. Presence, notes and messages are ephemeral and advisory; no objects are locked. Keep the returned participant ID for later calls.)help", &collabJoinInput},
    {Operation::CollabUpdate, "collab.update", Coordination, ResultType::Handler,
     R"help(Heartbeat or update participant/task. Attributed requests also renew presence. Default idle expiry is 30 minutes; active requests do not expire.)help", &collabUpdateInput},
    {Operation::CollabLeave, "collab.leave", Coordination, ResultType::Handler,
     R"help(Leave and remove this participant's advisory notes. Queued requests recheck presence; already admitted effects are not rolled back. Safe to repeat.)help", &collabLeaveInput},
    {Operation::CollabParticipants, "collab.participants", ReadOnly | Coordination, ResultType::Handler,
     R"help(List active chats/tasks, current document token and coordination policy without waiting for native GPU/editor work.)help", &collabParticipantsInput},
    {Operation::CollabClaims, "collab.claims", ReadOnly | Coordination, ResultType::Handler,
     R"help(List advisory work notes. Optional ids filter overlapping hierarchy scopes; shared materials/Instance sources outside the hierarchy require separate notes.)help", &collabClaimsInput},
    {Operation::CollabClaim, "collab.claim", Coordination, ResultType::Handler,
     R"help(Mark native objects/groups (or scene) as your working scope. Descendants are included by default. Overlaps are returned as information and always allowed; claims never block native/UI edits.)help", &collabClaimInput},
    {Operation::CollabRelease, "collab.release", Coordination, ResultType::Handler,
     R"help(Release one of your work notes, or all when claim is omitted. No scene/history changes.)help", &collabReleaseInput},
    {Operation::CollabMessage, "collab.message", Coordination, ResultType::Handler,
     R"help(Publish a coordination message, optionally addressed to another participant. Messages are public within this page; read them through collab.events.)help", &collabMessageInput},
    {Operation::CollabEvents, "collab.events", ReadOnly | Coordination, ResultType::Handler,
     R"help(Poll bounded command/presence/message history using stream and after cursor. nextCursor advances over addressed messages too. truncated/reset requires a fresh participants/claims/scene read.)help", &collabEventsInput},
    {Operation::CollabRun, "collab.run", Coordination, ResultType::Handler,
     R"help(Run one native command or api.batch with participant attribution and a unique request ID. Repeating identical arguments returns its receipt without executing again. Optional document/expected pins reject stale work. Result retention is bounded; expired result payloads never cause re-execution. Check state and batch partial results.)help", &collabRunInput},
    {Operation::CollabRequest, "collab.request", ReadOnly | Coordination, ResultType::Handler,
     R"help(Inspect a request, including pending state, without waiting for the native FIFO. Request IDs remain reserved for the participant lifetime; large/old payloads may have resultAvailable:false.)help", &collabRequestInput},
};

// Help is already present in the synchronous browser projection. Keep it
// available to native handlers without sending a second copy in WASM.
#ifdef __EMSCRIPTEN__
constexpr auto catalog = [] {
    auto entries = std::to_array(definitions);
    for (auto& entry : entries) entry.description = {};
    return entries;
}();
#else
constexpr auto& catalog = definitions;
#endif

// The public names are fixed. Resolve views without allocating a string or
// rebuilding a hash map per bridge, worker or editor.
constexpr size_t bucket(std::string_view key) {
    uint32_t hash = 2166136261u;
    for (const unsigned char c : key) hash = (hash ^ c) * 16777619u;
    return hash % (3 * std::size(catalog));
}
constexpr auto index = [] {
    std::array<uint16_t, 3 * std::size(catalog)> slots{};
    for (size_t i = 0; i < std::size(catalog); ++i) {
        auto p = bucket(catalog[i].name);
        while (slots[p]) p = (p + 1) % slots.size();
        slots[p] = static_cast<uint16_t>(i + 1);
    }
    return slots;
}();
constexpr const CommandSpec* lookup(std::string_view name) {
    for (auto p = bucket(name); index[p]; p = (p + 1) % index.size()) {
        const auto& entry = catalog[index[p] - 1];
        if (entry.name == name) return &entry;
    }
    return nullptr;
}
static_assert([] {
    for (size_t i = 0; i < std::size(catalog); ++i) {
        const auto& entry = catalog[i];
        if (static_cast<uint32_t>(entry.operation) != i + 1 || lookup(entry.name) != &entry ||
            entry.name.empty() || !entry.input || entry.input->type != Type::Object ||
            (entry.has(Coordination) && entry.has(Atomic))) return false;
    }
    return true;
}());
} // namespace

std::span<const CommandSpec> publicCommands() { return catalog; }
const CommandSpec* publicCommand(Operation operation) {
    const auto id = static_cast<uint32_t>(operation);
    return id && id <= std::size(catalog) ? &catalog[id - 1] : nullptr;
}
const CommandSpec* publicCommand(std::string_view name) { return lookup(name); }
} // namespace frame::editor
