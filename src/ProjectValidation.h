#pragma once
#include "ProjectManager.h"

namespace iiProjectManager::detail {
[[nodiscard]] ValidationReport validateHeader(const Snapshot& snapshot);
[[nodiscard]] ValidationReport validateGraph(const Snapshot& snapshot);
void requireValid(const ValidationReport& report);
} // namespace iiProjectManager::detail
