#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/spline_patch.hpp"

#include <string>
#include <vector>

namespace frame::stock_audit {

struct StockContourInput {
    std::string              id;
    std::string              name;
    SplineCageData           cage;
    Mat4d                    worldMatrix = Mat4d::identity(); // World transform in mm
    f64                      coordScale  = 1.0;               // 1.0 for mm cages, 1000.0 for metre cages
    u32                      consumerCount = 0;
    std::vector<std::string> consumerIds;
};

struct StockSheetInput {
    std::string                    id;
    std::string                    name;
    SplineCageData                 sheetCage;
    Mat4d                          worldMatrix        = Mat4d::identity();
    f64                            coordScale         = 1.0;
    f64                            cutterAllowanceMm  = 0.0;   // Minimum required gap between cut contours (mm)
    f64                            edgeAllowanceMm    = 0.0;   // Minimum required gap to sheet border (mm)
    bool                           checkSheetEdge     = false; // If true, also flag edge gaps < edgeAllowanceMm
    std::vector<StockContourInput> contours;
};

struct StockContourReport {
    std::string              id;
    std::string              name;
    f64                      areaMm2         = 0.0;
    f64                      perimeterMm     = 0.0;
    f64                      widthMm         = 0.0;
    f64                      heightMm        = 0.0;
    f64                      minGapToPeerMm  = 0.0; // -1 if no peers
    f64                      minGapToEdgeMm  = 0.0; // Negative if outside sheet
    bool                     consumed        = false;
    bool                     spare           = false;
    bool                     outOfBounds     = false;
    u32                      consumerCount   = 0;
    std::vector<std::string> consumerIds;
};

struct StockClearanceViolation {
    std::string kind; // "contour-contour" | "contour-edge" | "out-of-bounds"
    std::string idA;
    std::string nameA;
    std::string idB;
    std::string nameB;
    f64         gapMm       = 0.0;
    f64         requiredMm  = 0.0;
    bool        overlapping = false;
    Vec3d       pointA{};
    Vec3d       pointB{};
};

struct StockSheetReport {
    bool                                 ok                = false;
    std::string                          error;
    std::string                          id;
    std::string                          name;
    f64                                  sheetAreaMm2      = 0.0;
    f64                                  sheetWidthMm      = 0.0;
    f64                                  sheetHeightMm     = 0.0;
    f64                                  installedAreaMm2  = 0.0;
    f64                                  spareAreaMm2      = 0.0;
    f64                                  totalUsedAreaMm2  = 0.0;
    f64                                  wasteAreaMm2      = 0.0;
    f64                                  installedYieldPct = 0.0;
    f64                                  spareYieldPct     = 0.0;
    f64                                  totalYieldPct     = 0.0;
    u32                                  installedCount    = 0;
    u32                                  spareCount        = 0;
    f64                                  cutterAllowanceMm = 0.0;
    f64                                  edgeAllowanceMm   = 0.0;
    f64                                  minContourGapMm   = -1.0;
    std::vector<StockContourReport>      contours;
    std::vector<StockClearanceViolation> clearanceViolations;
};

StockSheetReport auditStockSheet(const StockSheetInput& input);

struct StockAuditSummary {
    u32 sheetCount        = 0;
    u32 installedCount    = 0;
    u32 spareCount        = 0;
    u32 violationCount    = 0;
    f64 sheetAreaMm2      = 0.0;
    f64 installedAreaMm2  = 0.0;
    f64 spareAreaMm2      = 0.0;
    f64 totalUsedAreaMm2  = 0.0;
    f64 wasteAreaMm2      = 0.0;
    f64 installedYieldPct = 0.0;
    f64 spareYieldPct     = 0.0;
    f64 totalYieldPct     = 0.0;
};

struct StockBatchSpare {
    u32 sheetIndex   = 0;
    u32 contourIndex = 0;
};

struct StockBatchViolation {
    u32 sheetIndex     = 0;
    u32 violationIndex = 0;
};

struct StockAuditBatchReport {
    bool                             ok                = false;
    std::string                      error;
    f64                              cutterAllowanceMm = 0.0;
    f64                              edgeAllowanceMm   = 0.0;
    StockAuditSummary                summary{};
    std::vector<StockSheetReport>    sheets;
    std::vector<StockBatchSpare>     spares;
    std::vector<StockBatchViolation> clearanceViolations;
};

StockAuditBatchReport auditStockBatch(std::span<const StockSheetInput> sheets,
                                      f64 cutterAllowanceMm,
                                      f64 edgeAllowanceMm,
                                      bool checkSheetEdge);

} // namespace frame::stock_audit
