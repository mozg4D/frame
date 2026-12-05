#pragma once

#include <filesystem>

namespace frame { class JobSystem; }

// CPU-only behavioral coverage; returns the number of failed assertions.
int runCoreCoverageCombinations(frame::JobSystem& jobs,
                               const std::filesystem::path& repoRoot);
unsigned coreCoverageAssertionCount();
