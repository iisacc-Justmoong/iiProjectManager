#pragma once
#include "ProjectManager.h"

namespace iiProjectManager::detail {
[[nodiscard]] Page querySnapshot(const Snapshot& snapshot, const Query& query);
[[nodiscard]] RelationPage queryRelations(const Snapshot& snapshot, const RelationQuery& query);
void validateQuery(const Query& query);
void validateQuery(const RelationQuery& query);
} // namespace iiProjectManager::detail
