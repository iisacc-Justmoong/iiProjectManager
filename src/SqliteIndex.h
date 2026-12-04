#pragma once
#include "ProjectManager.h"

struct sqlite3;

namespace iiProjectManager {
// A rebuildable index over metadata only. The host owns and supplies an open
// SQLite connection and must give this object exclusive use of it for its life.
// Constructing or reading the index does not create or migrate a database.
class SqliteIndex final : public SemanticIndex {
public:
    explicit SqliteIndex(std::shared_ptr<sqlite3> connection);
    ~SqliteIndex() override;
    SqliteIndex(const SqliteIndex&) = delete;
    SqliteIndex& operator=(const SqliteIndex&) = delete;
    [[nodiscard]] bool current(std::string_view projectId,std::uint64_t revision,
                               std::string_view graphDigest) const override;
    [[nodiscard]] Page query(const Query& query) const override;
    [[nodiscard]] RelationPage relations(const RelationQuery& query) const override;
    void rebuild(const Snapshot& snapshot,std::string_view graphDigest) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace iiProjectManager
