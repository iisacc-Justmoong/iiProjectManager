#include "ProjectManager.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>

using namespace iiProjectManager;
using Json = nlohmann::json;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class F> void expects(ErrorCode code, F&& action) {
    try { action(); } catch (const Error& e) {
        if (e.code() == code) return;
        throw std::runtime_error(std::string("unexpected error: ") + e.what());
    }
    throw std::runtime_error("expected an error");
}

// Deterministic test double; the real provider adapter supplies SHA-256.
class MemoryPort final : public PackagePort {
public:
    mutable std::map<std::string, std::size_t> reads;
    std::map<std::string, std::string> files;
    bool failBeforeManifest = false;
    std::size_t resolutionCalls = 0;

    std::string read(std::string_view path, std::size_t maximum) const override {
        const std::string key(path);
        ++reads[key];
        auto it = files.find(key);
        if (it == files.end()) throw Error(ErrorCode::not_found, "missing object: " + key);
        if (it->second.size() > maximum) throw Error(ErrorCode::limit, "object too large");
        return it->second;
    }
    std::string sha256(std::string_view text) const override {
        std::uint64_t h = 1469598103934665603ULL;
        for (unsigned char c : text) { h ^= c; h *= 1099511628211ULL; }
        std::ostringstream out;
        for (int i = 0; i != 4; ++i) out << std::hex << std::setw(16) << std::setfill('0') << (h + static_cast<std::uint64_t>(i));
        return out.str();
    }
    std::string utcNow() const override { return "2026-10-30T00:00:00Z"; }
    void publish(const std::optional<std::string>& expected,
                 std::span<const PackageObject> objects, std::string_view replacement) override {
        auto existing = files.find("manifest.json");
        if ((!expected && existing != files.end()) ||
            (expected && (existing == files.end() || existing->second != *expected)))
            throw Error(ErrorCode::conflict, "manifest changed");
        for (const auto& object : objects) {
            auto [it, inserted] = files.emplace(object.path, object.bytes);
            if (!inserted && it->second != object.bytes) throw Error(ErrorCode::conflict, "immutable object collision");
        }
        if (failBeforeManifest) throw Error(ErrorCode::io, "simulated failure before publication");
        files["manifest.json"] = std::string(replacement);
    }
    Resolution resolve(const Resource& resource) const override {
        ++const_cast<MemoryPort*>(this)->resolutionCalls;
        return {resource.location, resource.locator,
                files.contains(resource.locator) ? Availability::available : Availability::missing, {}};
    }
};

Manifest identity() { return {.projectId="urn:project:character", .name="Character production", .owner="urn:user:creator", .createdAt="2026-10-30T00:00:00Z"}; }
Goal goal() { return {.id="urn:goal:character", .statement="Complete a commercial 3D character", .requirements={"Preserve the artist's visual design"}, .completionConditions={"A rigged model is ready"}}; }
Actor user() { return {ActorKind::user, "urn:user:creator"}; }
Actor agent() { return {ActorKind::agent, "urn:agent:planner"}; }
Resource image() { return {.id="urn:asset:concept", .name="Concept image", .purpose="Visual reference for the character", .locator="assets/images/concept.png", .mediaType="image/png", .location=ResourceLocation::embedded}; }
Entity conceptEntity() { return {.id="urn:entity:concept", .type="iip:CharacterConcept", .name="Character concept", .description="The intended appearance"}; }
Entity character() { return {.id="urn:entity:character", .type="iip:Character", .name="Character A", .description="The character being created"}; }
Relation visualizes() { return {.id="urn:relation:visualizes", .type="iip:visualizes", .subject="urn:entity:concept", .object="urn:entity:character", .origin=RelationOrigin::userAsserted}; }
Relation hasAsset() { return {.id="urn:relation:asset", .type="iip:hasAsset", .subject="urn:entity:concept", .object="urn:asset:concept", .origin=RelationOrigin::userAsserted}; }
Project make(const std::shared_ptr<MemoryPort>& port) { return Project::create(port, identity(), goal(), defaultSchema(), user(), Capabilities::editor()); }
void populate(Project& project) {
    auto tx=project.begin();
    tx.putEntity(conceptEntity()); tx.putEntity(character()); tx.putResource(image());
    tx.putRelation(visualizes()); tx.putRelation(hasAsset());
    require(tx.commit()==2, "population revision");
}
std::string graphPath(const MemoryPort& port) {
    return Json::parse(port.files.at("manifest.json")).at("documents").at("ontology").at("path").get<std::string>();
}

void lifecycle() {
    auto port=std::make_shared<MemoryPort>();
    auto p=make(port);
    require(p.manifest().revision==1 && p.goal().statement==goal().statement, "initial goal");
    require(port->files.contains("manifest.json"), "manifest is published");
    require(!port->files.contains("assets/images/concept.png"), "project creation does not read or invent assets");
    populate(p);
    auto reader=Project::open(port,user());
    require(reader.manifest().revision==2, "reopen revision");
    auto s=reader.snapshot();
    require(s.entities.size()==2 && s.resources.size()==1 && s.relations.size()==2, "graph round trip");
    require(s.resources[0].purpose==image().purpose, "resource purpose survives");
    require(s.resources[0].selectedBy==user().id && s.goal.specifiedBy==user().id, "user selection and goal provenance survive");
    auto history=reader.history(1);require(history.entries.size()==1&&history.entries[0].revision==2&&history.next,"history supports keyset paging");
    auto older=reader.history(1,*history.next);require(older.entries.size()==1&&older.entries[0].revision==1&&!older.next,"creation history is preserved");
    require(reader.resolve(image().id).availability==Availability::missing, "missing resource remains explicit");
    const auto report=reader.validate(true);
    require(report.ok() && !report.warnings.empty(), "missing external payload is a warning");
    expects(ErrorCode::permission_denied,[&]{ (void)reader.begin(); });
}

void semantics() {
    auto port=std::make_shared<MemoryPort>(); auto p=make(port); populate(p);
    auto links=p.relations({.nodeId=conceptEntity().id});
    require(links.relations.size()==2, "typed relationships are discoverable in either direction");
    auto walk=p.traverse({.startId=image().id,.direction=Direction::incoming,.maxDepth=4});
    require(walk.nodes.size()==1&&walk.nodes[0].id==conceptEntity().id,"bounded directed graph traversal");
    auto limited=p.traverse({.startId=conceptEntity().id,.maxDepth=4,.maxNodes=1});require(limited.truncated&&limited.nodes.size()==1,"traversal reports truncation");
    auto page=p.query({.kind=NodeKind::entity,.type="iip:CharacterConcept",.text="concept",.limit=1});
    require(page.entries.size()==1 && page.entries[0].id==conceptEntity().id, "metadata query finds entity");
    auto bad=p.begin(); auto broken=visualizes(); broken.id="urn:relation:bad"; broken.object="urn:missing"; bad.putRelation(broken);
    expects(ErrorCode::validation,[&]{ (void)bad.commit(); });
    require(p.manifest().revision==2, "failed graph transaction is not committed");
    auto schema=p.schema();
    schema.constraints.push_back({.id="urn:constraint:age",.entityType="iip:Character",.property="age",.description="Age in years",.valueType=ValueType::integer,.required=true});
    auto invalid=p.begin(); invalid.setSchema(schema);
    expects(ErrorCode::validation,[&]{ (void)invalid.commit(); });
    auto valid=p.begin(); auto c=character(); c.propertiesJson=R"({"age":24})"; valid.putEntity(c); valid.setSchema(schema);
    require(valid.commit()==3, "schema property constraint is enforced");
    auto cycle=p.begin(); auto a=image(); a.id="urn:asset:second"; a.locator="assets/images/second.png"; a.derived=true; cycle.putResource(a);
    cycle.putRelation({.id="urn:relation:a",.type="iip:derivedFrom",.subject=image().id,.object=a.id});
    cycle.putRelation({.id="urn:relation:b",.type="iip:derivedFrom",.subject=a.id,.object=image().id});
    expects(ErrorCode::validation,[&]{ (void)cycle.commit(); });
}

void permissions() {
    auto port=std::make_shared<MemoryPort>(); auto p=make(port); populate(p);
    auto a=Project::open(port,agent(),Capabilities::agentProposer());
    auto tx=a.begin(); expects(ErrorCode::permission_denied,[&]{ tx.setGoal(goal()); });
    expects(ErrorCode::permission_denied,[&]{ tx.setName("Agent title"); });
    expects(ErrorCode::permission_denied,[&]{ tx.setSchema(defaultSchema()); });
    expects(ErrorCode::permission_denied,[&]{ tx.putRelation(visualizes()); });
    auto suggested=visualizes(); suggested.id="urn:relation:proposed"; suggested.origin=RelationOrigin::inferred;
    tx.putRelation(suggested); require(tx.commit()==3,"agent proposal committed separately");
    require(a.relations({.nodeId=conceptEntity().id}).relations.size()==2,"unconfirmed inference excluded by default");
    require(a.relations({.nodeId=conceptEntity().id,.includeUnconfirmedInferences=true}).relations.size()==3,"inference is separately queryable");
    auto deny=a.begin(); expects(ErrorCode::permission_denied,[&]{ deny.confirmRelation(suggested.id,"2026-10-30T00:00:00Z"); });
    auto elevated=Project::open(port,agent(),Capabilities::editor());auto et=elevated.begin();
    expects(ErrorCode::permission_denied,[&]{et.putResource(image());});
    expects(ErrorCode::permission_denied,[&]{et.putEntity(conceptEntity());});
    p.refresh(); auto confirm=p.begin(); confirm.confirmRelation(suggested.id,"2026-10-30T00:00:00Z");
    require(confirm.commit()==4,"user confirmation");
    auto all=p.relations({.nodeId=conceptEntity().id});
    auto it=std::find_if(all.relations.begin(),all.relations.end(),[&](const auto& r){return r.id==suggested.id;});
    require(it!=all.relations.end() && it->origin==RelationOrigin::inferred && it->confirmedBy==user().id,"confirmation retains inference provenance");

    auto constrained=p.schema();auto type=std::find_if(constrained.relations.begin(),constrained.relations.end(),[](const auto& t){return t.id=="iip:hasAsset";});
    type->maxOutgoing=1;auto add=p.begin();add.setSchema(constrained);auto alternative=image();alternative.id="urn:asset:alternative";alternative.locator="assets/images/alternative.png";add.putResource(alternative);require(add.commit()==5,"user establishes a single asset constraint");
    auto proposer=Project::open(port,agent(),Capabilities::agentProposer());auto proposed=hasAsset();proposed.id="urn:relation:alternative";proposed.object=alternative.id;proposed.origin=RelationOrigin::inferred;
    auto proposal=proposer.begin();proposal.putRelation(proposed);require(proposal.commit()==6,"unconfirmed alternative does not consume authoritative cardinality");
    p.refresh();auto confirmAlternative=p.begin();confirmAlternative.confirmRelation(proposed.id,"2026-10-30T00:00:00Z");
    expects(ErrorCode::validation,[&]{(void)confirmAlternative.commit();});
    require(p.relations({.nodeId=conceptEntity().id,.includeUnconfirmedInferences=true}).relations.size()==4,"invalid confirmation leaves the proposal unconfirmed");
}

void transaction() {
    auto port=std::make_shared<MemoryPort>(); auto first=make(port); auto second=Project::open(port,user(),Capabilities::editor());
    auto a=first.begin(); auto b=second.begin(); auto ga=goal(); ga.statement="A revised goal"; a.setGoal(ga); require(a.commit()==2,"first commit");
    auto gb=goal(); gb.statement="A conflicting goal"; b.setGoal(gb); expects(ErrorCode::conflict,[&]{ (void)b.commit(); });
    second.refresh(); require(second.goal().statement==ga.statement,"refresh observes committed goal");
    auto retry=second.begin(); retry.setGoal(gb); port->failBeforeManifest=true;
    expects(ErrorCode::io,[&]{ (void)retry.commit(); });
    require(Project::open(port,user()).goal().statement==ga.statement,"failed staged commit leaves prior head");
    port->failBeforeManifest=false; require(retry.commit()==3,"retry publishes immutable revision");
    auto noop=second.begin(); require(noop.commit()==3,"empty transaction does not create a revision");
    auto properties=second.begin();properties.setName("Production project");properties.mergeManifestExtensions(R"({"society:status":"in_progress"})");
    require(properties.commit()==4,"name and application extension commit together");
    auto reopened=Project::open(port,user());require(reopened.manifest().name=="Production project"&&Json::parse(reopened.manifest().extensionsJson)["society:status"]=="in_progress","project metadata round trip");
    auto invalid=second.begin();invalid.setName("");expects(ErrorCode::validation,[&]{(void)invalid.commit();});
}

class FixedIndex final : public SemanticIndex {
public:
    std::string id,digest; std::uint64_t revision=0; mutable int calls=0;
    bool current(std::string_view projectId,std::uint64_t rev,std::string_view d) const override { return id==projectId && revision==rev && digest==d; }
    Page query(const Query&) const override { ++calls; return {{{"urn:indexed","iip:Character","Indexed","purpose",NodeKind::entity}}, {}}; }
    RelationPage relations(const RelationQuery&) const override { return {}; }
    void rebuild(const Snapshot& s,std::string_view d) override { id=s.manifest.projectId; revision=s.manifest.revision; digest=d; }
};
void discovery() {
    auto port=std::make_shared<MemoryPort>(); auto index=std::make_shared<FixedIndex>();
    auto p=Project::create(port,identity(),goal(),defaultSchema(),user(),Capabilities::editor(),index); populate(p); p.rebuildIndex();
    port->reads.clear(); auto r=Project::open(port,user(),Capabilities::readOnly(),index);
    const auto before=port->reads[graphPath(*port)]; auto page=r.query();
    require(page.entries.size()==1 && page.entries[0].id=="urn:indexed" && index->calls==1,"current index is used");
    require(port->reads[graphPath(*port)]==before,"index query does not load ontology or asset bytes");
    require(port->resolutionCalls==0,"discovery never resolves assets");
    index->revision=0; page=r.query({.kind=NodeKind::resource});
    require(page.entries.size()==1 && page.entries[0].id==image().id,"stale index falls back to canonical graph");
    require(port->reads[graphPath(*port)]>before,"fallback loads only metadata graph");
}

void portability() {
    auto port=std::make_shared<MemoryPort>(); auto p=make(port);
    auto invalid=p.begin(); auto bad=image(); bad.locator="assets/../../outside"; invalid.putResource(bad);
    expects(ErrorCode::validation,[&]{ (void)invalid.commit(); });
    auto tx=p.begin(); auto e=conceptEntity(); e.extensionsJson=R"({"vendor:future":{"version":2}})"; tx.putEntity(e); tx.putEntity(character());
    auto r=image(); r.extensionsJson=R"({"vendor:license":{"id":"example"}})"; tx.putResource(r); tx.putRelation(hasAsset());
    require(tx.commit()==2,"custom metadata commit");
    auto edit=p.begin(); e.name="Renamed"; e.extensionsJson="{}"; edit.putEntity(e); require(edit.commit()==3,"update known fields");
    auto s=Project::open(port,user()).snapshot();
    require(Json::parse(s.entities[0].extensionsJson).contains("vendor:future") || Json::parse(s.entities[1].extensionsJson).contains("vendor:future"),"unknown extension is retained");
    auto manifest=Json::parse(port->files.at("manifest.json"));auto oldPath=manifest["documents"]["ontology"]["path"].get<std::string>();
    auto graph=Json::parse(port->files.at(oldPath));graph["@context"]["vendor"]="https://example.org/vendor#";
    graph["@graph"].push_back({{"@id","urn:vendor:node"},{"@type",Json::array({"vendor:Custom","vendor:Other"})},{"vendor:meaning","preserve this"}});
    port->files[oldPath]=graph.dump();manifest["documents"]["ontology"]["sha256"]=port->sha256(port->files[oldPath]);
    manifest["documents"]["goal"]["vendor:annotation"]="keep";manifest["formatVersion"]["vendor:annotation"]="keep";
    manifest["vendor:metadata"]={{"future",true}};port->files["manifest.json"]=manifest.dump();
    auto foreign=Project::open(port,user(),Capabilities::editor());auto f=foreign.begin();auto renamed=conceptEntity();renamed.name="Changed again";f.putEntity(renamed);require(f.commit()==4,"foreign extension update");
    auto written=Json::parse(port->files.at("manifest.json"));require(written["documents"]["goal"]["vendor:annotation"]=="keep"&&written["formatVersion"]["vendor:annotation"]=="keep"&&written["vendor:metadata"]["future"]==true,"nested unknown manifest fields survive");
    auto after=Project::open(port,user()).snapshot();require(after.unknownNodesJson.size()==1&&Json::parse(after.unknownNodesJson[0])["vendor:meaning"]=="preserve this"&&Json::parse(after.contextJson).contains("vendor"),"unknown JSON-LD node and context survive");
    auto cached=Project::open(port,user());(void)cached.snapshot();
    const auto path=graphPath(*port); port->files[path].push_back(' ');
    require(!cached.validate().ok(),"validation re-reads and detects corruption after the graph was cached");
    auto lazy=Project::open(port,user());
    expects(ErrorCode::invalid_format,[&]{ (void)lazy.snapshot(); });
}
}

int main(int argc,char** argv) {
    try {
        if (argc!=2) throw std::runtime_error("one suite name is required");
        const std::string s=argv[1];
        if(s=="lifecycle") lifecycle(); else if(s=="semantics") semantics();
        else if(s=="permissions") permissions(); else if(s=="transaction") transaction();
        else if(s=="discovery") discovery(); else if(s=="portability") portability();
        else throw std::runtime_error("unknown suite");
        std::cout << s << ": passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
