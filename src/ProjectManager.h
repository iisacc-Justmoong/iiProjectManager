#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace iiProjectManager {

enum class ErrorCode {
    invalid_argument, invalid_format, unsupported_version, validation,
    not_found, permission_denied, conflict, io, limit, unavailable, cancelled
};

class Error final : public std::runtime_error {
public:
    Error(ErrorCode code, std::string message);
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
private:
    ErrorCode code_;
};

enum class ActorKind { user, agent, system };
struct Actor {
    ActorKind kind = ActorKind::user;
    std::string id;
    bool operator==(const Actor&) const = default;
};

// Granted by the host, not a cryptographic authorization mechanism.
struct Capabilities {
    bool read = true, resolve = true;
    bool editProject = false, editGoal = false, editSchema = false, editEntities = false,
         editResources = false, assertRelations = false, proposeRelations = false,
         observeRelations = false, confirmRelations = false, rebuildIndex = false;
    [[nodiscard]] static Capabilities readOnly();
    [[nodiscard]] static Capabilities editor();
    [[nodiscard]] static Capabilities agentProposer();
};

struct Goal {
    std::string id, statement;
    std::vector<std::string> requirements, constraints, completionConditions;
    std::string extensionsJson = "{}";
    std::string specifiedBy;
    bool operator==(const Goal&) const = default;
};

struct EntityType {
    std::string id, label, description;
    std::vector<std::string> parents;
    std::string extensionsJson = "{}";
    bool operator==(const EntityType&) const = default;
};

struct RelationType {
    std::string id, label, description;
    std::vector<std::string> sourceTypes, targetTypes;
    std::optional<std::uint64_t> maxOutgoing, maxIncoming;
    bool acyclic = false;
    std::string extensionsJson = "{}";
    bool operator==(const RelationType&) const = default;
};

enum class ValueType { any, string, integer, number, boolean, object, array };
struct PropertyConstraint {
    std::string id, entityType, property, description;
    ValueType valueType = ValueType::any;
    bool required = false;
    std::string extensionsJson = "{}";
    bool operator==(const PropertyConstraint&) const = default;
};

struct Schema {
    std::vector<EntityType> entities;
    std::vector<RelationType> relations;
    std::vector<PropertyConstraint> constraints;
    std::string entitiesExtensionsJson = "{}", relationsExtensionsJson = "{}",
                constraintsExtensionsJson = "{}";
    bool operator==(const Schema&) const = default;
};

[[nodiscard]] Schema defaultSchema();

enum class ResourceLocation { embedded, reference };
struct Resource {
    std::string id, name, purpose, locator, mediaType;
    ResourceLocation location = ResourceLocation::reference;
    // Origin is independent of the physical location.
    bool derived = false;
    std::optional<std::string> sha256;
    std::optional<std::uint64_t> size;
    std::string propertiesJson = "{}", extensionsJson = "{}";
    std::string selectedBy;
    bool operator==(const Resource&) const = default;
};

struct Entity {
    std::string id, type, name, description;
    std::string propertiesJson = "{}", extensionsJson = "{}";
    std::string declaredBy;
    bool operator==(const Entity&) const = default;
};

enum class RelationOrigin { userAsserted, observed, inferred };
struct Relation {
    std::string id, type, subject, object, actorId, note;
    RelationOrigin origin = RelationOrigin::userAsserted;
    std::optional<std::string> confirmedBy;
    std::optional<std::string> confirmedAt;
    std::string extensionsJson = "{}";
    bool operator==(const Relation&) const = default;
};

struct Manifest {
    std::string projectId, name, owner, createdAt;
    std::uint64_t revision = 0;
    std::string extensionsJson = "{}";
    bool operator==(const Manifest&) const = default;
};

struct Snapshot {
    Manifest manifest;
    Goal goal;
    Schema schema;
    std::vector<Entity> entities;
    std::vector<Resource> resources;
    std::vector<Relation> relations;
    // Unknown JSON-LD nodes and contexts are retained on round trip.
    std::vector<std::string> unknownNodesJson;
    std::string contextJson, graphExtensionsJson = "{}";
    bool operator==(const Snapshot&) const = default;
};

struct PackageObject { std::string path, bytes; };
enum class Availability { available, missing, unresolved, accessDenied };
struct Resolution {
    ResourceLocation location = ResourceLocation::reference;
    std::string locator;
    Availability availability = Availability::unresolved;
    std::string detail;
};

// The application supplies storage and resource access. publish() must stage
// immutable objects, compare the exact expected manifest under a cooperative
// exclusive writer lock, then atomically publish the replacement manifest last.
// A missing expected manifest means create exclusively, never overwrite.
// read() is bounded and must not follow paths outside the package.
class PackagePort {
public:
    virtual ~PackagePort() = default;
    [[nodiscard]] virtual std::string read(std::string_view relativePath,
                                           std::size_t maximumBytes) const = 0;
    [[nodiscard]] virtual std::string sha256(std::string_view bytes) const = 0;
    [[nodiscard]] virtual std::string utcNow() const = 0;
    virtual void publish(const std::optional<std::string>& expectedManifest,
                         std::span<const PackageObject> immutableObjects,
                         std::string_view replacementManifest) = 0;
    [[nodiscard]] virtual Resolution resolve(const Resource& resource) const = 0;
};

enum class NodeKind { all, goal, entity, resource };
struct Query {
    NodeKind kind = NodeKind::all;
    std::string type, text, afterId;
    std::size_t limit = 128;
};
struct Entry {
    std::string id, type, name, purpose;
    NodeKind kind = NodeKind::entity;
    bool operator==(const Entry&) const = default;
};
struct Page {
    std::vector<Entry> entries;
    std::optional<std::string> next;
};
enum class Direction { outgoing, incoming, both };
struct RelationQuery {
    std::string nodeId, type, afterId;
    Direction direction = Direction::both;
    bool includeUnconfirmedInferences = false;
    std::size_t limit = 128;
};
struct RelationPage {
    std::vector<Relation> relations;
    std::optional<std::string> next;
};
struct TraversalQuery {
    std::string startId, type;
    Direction direction = Direction::both;
    bool includeUnconfirmedInferences = false;
    std::size_t maxDepth = 8, maxNodes = 1024, maxEdges = 10000;
};
struct Neighbor { std::string id; std::size_t depth = 0; };
struct Traversal { std::vector<Neighbor> nodes; bool truncated = false; };

// Optional, rebuildable projection. The graph digest is the SHA-256 of the
// canonical ontology document named by the manifest, not a file payload hash.
class SemanticIndex {
public:
    virtual ~SemanticIndex() = default;
    [[nodiscard]] virtual bool current(std::string_view projectId,
                                       std::uint64_t revision,
                                       std::string_view graphDigest) const = 0;
    [[nodiscard]] virtual Page query(const Query& query) const = 0;
    [[nodiscard]] virtual RelationPage relations(const RelationQuery& query) const = 0;
    virtual void rebuild(const Snapshot& snapshot, std::string_view graphDigest) = 0;
};

struct Diagnostic { std::string path, message; };
struct ValidationReport {
    std::vector<Diagnostic> errors, warnings;
    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};
struct HistoryEntry {
    std::string projectId;
    std::uint64_t revision = 0;
    Actor actor;
    std::string timestamp;
    std::vector<std::string> changes;
};
struct HistoryPage {
    std::vector<HistoryEntry> entries;
    std::optional<std::string> next;
};

class Transaction;
class Project final {
public:
    [[nodiscard]] static Project create(std::shared_ptr<PackagePort> storage,
                                        Manifest manifest, Goal goal, Schema schema,
                                        Actor actor, Capabilities capabilities,
                                        std::shared_ptr<SemanticIndex> index = {});
    [[nodiscard]] static Project open(std::shared_ptr<PackagePort> storage,
                                      Actor actor, Capabilities capabilities = Capabilities::readOnly(),
                                      std::shared_ptr<SemanticIndex> index = {});
    [[nodiscard]] Manifest manifest() const;
    [[nodiscard]] Goal goal() const;
    [[nodiscard]] Schema schema() const;
    [[nodiscard]] Capabilities capabilities() const noexcept;
    [[nodiscard]] Snapshot snapshot() const;
    [[nodiscard]] Page query(const Query& query = {}) const;
    [[nodiscard]] RelationPage relations(const RelationQuery& query) const;
    [[nodiscard]] Traversal traverse(const TraversalQuery& query) const;
    [[nodiscard]] Resolution resolve(std::string_view resourceId) const;
    [[nodiscard]] HistoryPage history(std::size_t limit = 128,
                                      std::string_view cursor = {}) const;
    [[nodiscard]] ValidationReport validate(bool checkResourceAvailability = false) const;
    void rebuildIndex();
    void refresh();
    [[nodiscard]] Transaction begin();
private:
    struct Impl;
    explicit Project(std::shared_ptr<Impl> impl);
    std::shared_ptr<Impl> impl_;
    friend class Transaction;
};

class Transaction final {
public:
    Transaction(Transaction&&) noexcept;
    Transaction& operator=(Transaction&&) noexcept;
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    // The identity remains stable. Extension updates merge unknown keys so an
    // app can update its namespace without erasing another app's metadata.
    void setName(std::string name);
    void mergeManifestExtensions(std::string extensionsJson);
    void setGoal(Goal goal);
    void setSchema(Schema schema);
    void putEntity(Entity entity);
    void putResource(Resource resource);
    void putRelation(Relation relation);
    void confirmRelation(std::string_view relationId, std::string confirmedAt);
    void removeEntity(std::string_view id);
    void removeResource(std::string_view id);
    void removeRelation(std::string_view id);
    [[nodiscard]] std::uint64_t commit();
private:
    struct Impl;
    explicit Transaction(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
    friend class Project;
};

} // namespace iiProjectManager
