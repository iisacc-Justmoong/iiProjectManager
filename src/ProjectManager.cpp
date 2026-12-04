#include "ProjectManager.h"
#include "ProjectCodec.h"
#include "ProjectQuery.h"
#include "ProjectValidation.h"
#include <algorithm>
#include <deque>
#include <limits>
#include <mutex>
#include <set>
#include <utility>

namespace iiProjectManager {
namespace {
constexpr std::size_t maxManifestBytes=2*1024*1024, maxDocumentBytes=64*1024*1024;
const std::map<std::string,std::string> documentNames={{"goal","goal.json"},{"entitiesSchema","schema/entities.json"},
    {"relationsSchema","schema/relations.json"},{"constraintsSchema","schema/constraints.json"},{"ontology","ontology.jsonld"},{"history","history.json"}};
void permit(bool allowed,const char* operation) { if(!allowed) throw Error(ErrorCode::permission_denied,std::string("capability required: ")+operation); }
void requireActor(const Actor& actor) { if(actor.id.empty()||actor.id.size()>4096||actor.id.find('\0')!=std::string::npos) throw Error(ErrorCode::invalid_argument,"actor identity is required for changes"); }
std::string digest(const PackagePort& port,std::string_view value) {
    auto result=port.sha256(value); if(!detail::validDigest(result)) throw Error(ErrorCode::invalid_format,"storage port returned an invalid SHA-256 digest"); return result;
}
std::string checkedRead(const PackagePort& port,const detail::DocumentRef& ref) {
    auto text=port.read(ref.path,maxDocumentBytes);
    if(text.size()>maxDocumentBytes) throw Error(ErrorCode::limit,"metadata document exceeds limit");
    if(digest(port,text)!=ref.digest) throw Error(ErrorCode::invalid_format,"metadata digest does not match manifest: "+ref.path);
    return text;
}
struct Publication { std::vector<PackageObject> objects; std::string manifest; std::map<std::string,detail::DocumentRef> refs; };
Publication prepare(const PackagePort& port,const Snapshot& snapshot,const detail::HistoryRecord& history,std::string_view previousManifest = {}) {
    auto docs=detail::encodeDocuments(snapshot);docs.content["history"]=detail::encodeHistory(history);std::string fingerprint;
    for(const auto& [name,bytes]:docs.content) {
        if(bytes.size()>maxDocumentBytes) throw Error(ErrorCode::limit,"metadata document exceeds limit");
        fingerprint+=std::to_string(name.size())+":"+name+std::to_string(bytes.size())+":"+bytes;
    }
    const auto revisionDigest=digest(port,fingerprint);
    const auto root="revisions/r"+std::to_string(snapshot.manifest.revision)+"-"+revisionDigest+"/";
    Publication p;
    for(const auto& [key,file]:documentNames) {
        const auto& bytes=docs.content.at(key);detail::DocumentRef ref{root+file,digest(port,bytes)};
        p.objects.push_back({ref.path,bytes});p.refs.emplace(key,std::move(ref));
    }
    p.manifest=detail::encodeManifest(snapshot.manifest,p.refs,previousManifest);
    if(p.manifest.size()>maxManifestBytes) throw Error(ErrorCode::limit,"manifest exceeds limit");
    return p;
}
template<class T> auto findId(std::vector<T>& values,std::string_view id) {
    return std::find_if(values.begin(),values.end(),[&](const auto& x){return x.id==id;});
}
template<class T> auto findId(const std::vector<T>& values,std::string_view id) {
    return std::find_if(values.begin(),values.end(),[&](const auto& x){return x.id==id;});
}
template<class T> void eraseId(std::vector<T>& values,std::string_view id) {
    auto it=findId(values,id);if(it==values.end()) throw Error(ErrorCode::not_found,"project object not found: "+std::string(id));values.erase(it);
}
}

Error::Error(ErrorCode code,std::string message):std::runtime_error(std::move(message)),code_(code) {}
Capabilities Capabilities::readOnly() { return {}; }
Capabilities Capabilities::editor() {
    Capabilities c;c.editProject=c.editGoal=c.editSchema=c.editEntities=c.editResources=c.assertRelations=c.proposeRelations=c.observeRelations=c.confirmRelations=c.rebuildIndex=true;return c;
}
Capabilities Capabilities::agentProposer() { Capabilities c;c.proposeRelations=true;return c; }

Schema defaultSchema() {
    Schema s;
    s.entities={
        {"iip:Entity","Entity","A project-specific semantic entity",{}},
        {"iip:Goal","Goal","A user-specified desired state",{"iip:Entity"}},
        {"iip:Resource","Resource","A user-selected file, asset or external reference",{"iip:Entity"}},
        {"iip:Activity","Activity","A task or process performed toward a goal",{"iip:Entity"}},
        {"iip:Character","Character","A character described by the project",{"iip:Entity"}},
        {"iip:CharacterConcept","Character concept","A visual or descriptive concept for a character",{"iip:Entity"}}
    };
    s.relations={
        {"iip:hasAsset","Has asset","An entity uses or is represented by a selected resource",{"iip:Entity"},{"iip:Resource"},{},{},false},
        {"iip:visualizes","Visualizes","A concept depicts another semantic entity",{"iip:Entity"},{"iip:Entity"},{},{},false},
        {"iip:derivedFrom","Derived from","An entity or resource was derived from another",{"iip:Entity"},{"iip:Entity"},{},{},true},
        {"iip:dependsOn","Depends on","A project element requires another element",{"iip:Entity"},{"iip:Entity"},{},{},true},
        {"iip:contributesTo","Contributes to","A project element supports a user-specified goal",{"iip:Entity"},{"iip:Goal"},{},{},false},
        {"iip:references","References","An element refers to another element",{"iip:Entity"},{"iip:Entity"},{},{},false}
    };
    return s;
}

struct Project::Impl {
    std::shared_ptr<PackagePort> storage;
    std::shared_ptr<SemanticIndex> index;
    Actor actor;
    Capabilities caps;
    mutable std::mutex mutex;
    std::string manifestText;
    detail::DecodedManifest decoded;
    Snapshot header;
    mutable std::optional<Snapshot> graph;

    void loadHeader() {
        permit(caps.read,"read");
        auto text=storage->read("manifest.json",maxManifestBytes);
        if(text.size()>maxManifestBytes) throw Error(ErrorCode::limit,"manifest exceeds limit");
        auto parsed=detail::decodeManifest(text);
        std::set<std::string> paths;
        for(const auto& [name,ref]:parsed.documents) {if(!paths.insert(ref.path).second) throw Error(ErrorCode::invalid_format,"document paths must be distinct");(void)name;}
        detail::Documents docs;
        for(const auto* name:{"goal","entitiesSchema","relationsSchema","constraintsSchema"}) docs.content[name]=checkedRead(*storage,parsed.documents.at(name));
        Snapshot next;next.manifest=parsed.value;detail::decodeHeader(docs,next);detail::requireValid(detail::validateHeader(next));
        manifestText=std::move(text);decoded=std::move(parsed);header=std::move(next);graph.reset();
    }
    const Snapshot& ensureGraph() const {
        if(!graph) { auto value=header;auto bytes=checkedRead(*storage,decoded.documents.at("ontology"));detail::decodeGraph(bytes,value);detail::requireValid(detail::validateGraph(value));graph=std::move(value); }
        return *graph;
    }
    std::string graphDigest() const { return decoded.documents.at("ontology").digest; }
};

Project::Project(std::shared_ptr<Impl> impl):impl_(std::move(impl)) {}
Project Project::create(std::shared_ptr<PackagePort> storage,Manifest manifest,Goal goal,Schema schema,
                        Actor actor,Capabilities caps,std::shared_ptr<SemanticIndex> index) {
    if(!storage) throw Error(ErrorCode::invalid_argument,"storage port is required");
    requireActor(actor);permit(caps.read&&caps.editGoal&&caps.editSchema,"create project");
    if(actor.kind!=ActorKind::user) throw Error(ErrorCode::permission_denied,"only a user can specify the initial goal");
    manifest.revision=1;if(manifest.owner.empty()) manifest.owner=actor.id;if(manifest.createdAt.empty())manifest.createdAt=storage->utcNow();
    if(!goal.specifiedBy.empty()&&goal.specifiedBy!=actor.id)throw Error(ErrorCode::permission_denied,"goal author differs from the host-provided actor");
    goal.specifiedBy=actor.id;
    Snapshot initial;initial.manifest=std::move(manifest);initial.goal=std::move(goal);initial.schema=std::move(schema);
    detail::requireValid(detail::validateGraph(initial));
    detail::HistoryRecord history{{initial.manifest.projectId,1,actor,initial.manifest.createdAt,{"project.created","goal.specified","schema.initialized"}},std::nullopt};
    if(history.entry.timestamp.empty())throw Error(ErrorCode::invalid_argument,"creation timestamp is required");
    auto publication=prepare(*storage,initial,history);
    storage->publish(std::nullopt,publication.objects,publication.manifest);
    return open(std::move(storage),std::move(actor),caps,std::move(index));
}
Project Project::open(std::shared_ptr<PackagePort> storage,Actor actor,Capabilities caps,std::shared_ptr<SemanticIndex> index) {
    if(!storage) throw Error(ErrorCode::invalid_argument,"storage port is required");
    permit(caps.read,"read");auto p=std::make_shared<Impl>();p->storage=std::move(storage);p->index=std::move(index);p->actor=std::move(actor);p->caps=caps;p->loadHeader();return Project(std::move(p));
}
Manifest Project::manifest() const {std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");return impl_->header.manifest;}
Goal Project::goal() const {std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");return impl_->header.goal;}
Schema Project::schema() const {std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");return impl_->header.schema;}
Capabilities Project::capabilities() const noexcept { return impl_->caps; }
Snapshot Project::snapshot() const {std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");return impl_->ensureGraph();}
Page Project::query(const Query& query) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");detail::validateQuery(query);
    if(impl_->index) {try {if(impl_->index->current(impl_->header.manifest.projectId,impl_->header.manifest.revision,impl_->graphDigest())) return impl_->index->query(query);} catch(const Error&) { /* Rebuildable index; canonical graph is authoritative. */ }}
    return detail::querySnapshot(impl_->ensureGraph(),query);
}
RelationPage Project::relations(const RelationQuery& query) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");detail::validateQuery(query);
    if(impl_->index) {try {if(impl_->index->current(impl_->header.manifest.projectId,impl_->header.manifest.revision,impl_->graphDigest())) return impl_->index->relations(query);} catch(const Error&) { }}
    return detail::queryRelations(impl_->ensureGraph(),query);
}
Traversal Project::traverse(const TraversalQuery& q) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");
    if(q.startId.empty()||q.maxDepth==0||q.maxDepth>32||q.maxNodes==0||q.maxNodes>10000||q.maxEdges==0||q.maxEdges>100000)
        throw Error(ErrorCode::invalid_argument,"invalid bounded traversal limits");
    auto walk=[&](bool useIndex) {
        Traversal out;std::set<std::string> seen{q.startId};std::deque<std::pair<std::string,std::size_t>> pending{{q.startId,0}};std::size_t edges=0;
        while(!pending.empty()) {
            auto [node,depth]=std::move(pending.front());pending.pop_front();if(depth>=q.maxDepth)continue;
            RelationQuery request;request.nodeId=node;request.type=q.type;request.direction=q.direction;request.includeUnconfirmedInferences=q.includeUnconfirmedInferences;request.limit=256;
            do {
                auto page=useIndex?impl_->index->relations(request):detail::queryRelations(impl_->ensureGraph(),request);
                for(const auto& relation:page.relations) {
                    if(++edges>q.maxEdges){out.truncated=true;return out;}
                    const auto& neighbor=relation.subject==node?relation.object:relation.subject;
                    if(!seen.insert(neighbor).second)continue;
                    if(out.nodes.size()>=q.maxNodes){out.truncated=true;return out;}
                    out.nodes.push_back({neighbor,depth+1});pending.emplace_back(neighbor,depth+1);
                }
                request.afterId=page.next.value_or(std::string{});
            } while(!request.afterId.empty());
        }
        return out;
    };
    if(impl_->index) {try{if(impl_->index->current(impl_->header.manifest.projectId,impl_->header.manifest.revision,impl_->graphDigest()))return walk(true);}catch(const Error&){}}
    return walk(false);
}
Resolution Project::resolve(std::string_view id) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read&&impl_->caps.resolve,"resolve");const auto& s=impl_->ensureGraph();
    auto it=findId(s.resources,id);if(it==s.resources.end()) throw Error(ErrorCode::not_found,"resource not found: "+std::string(id));return impl_->storage->resolve(*it);
}
HistoryPage Project::history(std::size_t limit,std::string_view cursor) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");
    if(limit==0||limit>1024)throw Error(ErrorCode::invalid_argument,"history limit must be between 1 and 1024");
    auto ref=impl_->decoded.documents.at("history");
    if(!cursor.empty()) {auto split=cursor.rfind('#');if(split==std::string_view::npos)throw Error(ErrorCode::invalid_argument,"invalid history cursor");ref={std::string(cursor.substr(0,split)),std::string(cursor.substr(split+1))};if(!detail::validRelativePath(ref.path,"revisions/")||!detail::validDigest(ref.digest))throw Error(ErrorCode::invalid_argument,"invalid history cursor");}
    HistoryPage page;std::set<std::string> visited;std::optional<std::uint64_t> previousRevision;
    while(page.entries.size()<limit) {
        if(!visited.insert(ref.path).second)throw Error(ErrorCode::invalid_format,"cyclic history references");
        auto record=detail::decodeHistory(checkedRead(*impl_->storage,ref));
        if(record.entry.projectId!=impl_->header.manifest.projectId||record.entry.actor.id.empty()||record.entry.timestamp.empty()||
           (previousRevision&&(record.entry.revision>=*previousRevision||*previousRevision-record.entry.revision!=1))||
           (!previousRevision&&cursor.empty()&&record.entry.revision!=impl_->header.manifest.revision))throw Error(ErrorCode::invalid_format,"inconsistent history chain");
        previousRevision=record.entry.revision;page.entries.push_back(record.entry);
        if(!record.previous) {
            if(record.entry.revision!=1)throw Error(ErrorCode::invalid_format,"history chain does not reach the initial revision");
            return page;
        }
        ref=*record.previous;
    }
    page.next=ref.path+"#"+ref.digest;return page;
}
ValidationReport Project::validate(bool checkAvailability) const {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");
    try {
        // Validation inspects the current storage rather than the possibly
        // cached snapshot. A package can change after this object was opened.
        auto manifestText=impl_->storage->read("manifest.json",maxManifestBytes);
        if(manifestText.size()>maxManifestBytes)throw Error(ErrorCode::limit,"manifest exceeds limit");
        auto manifest=detail::decodeManifest(manifestText);std::set<std::string> paths;
        for(const auto& [name,ref]:manifest.documents) {
            if(!paths.insert(ref.path).second)throw Error(ErrorCode::invalid_format,"document paths must be distinct");
            (void)name;
        }
        detail::Documents documents;
        for(const auto* name:{"goal","entitiesSchema","relationsSchema","constraintsSchema"})
            documents.content[name]=checkedRead(*impl_->storage,manifest.documents.at(name));
        Snapshot s;s.manifest=manifest.value;detail::decodeHeader(documents,s);
        detail::decodeGraph(checkedRead(*impl_->storage,manifest.documents.at("ontology")),s);
        const auto history=detail::decodeHistory(checkedRead(*impl_->storage,manifest.documents.at("history")));
        if(history.entry.projectId!=s.manifest.projectId||history.entry.revision!=s.manifest.revision||
           history.entry.actor.id.empty()||history.entry.timestamp.empty())
            throw Error(ErrorCode::invalid_format,"history head does not match manifest");
        auto report=detail::validateGraph(s);
        if(manifestText!=impl_->manifestText)report.warnings.push_back({"manifest.json","package changed since this project was opened; refresh the handle"});
        if(checkAvailability) {permit(impl_->caps.resolve,"resolve");for(const auto& r:s.resources) {try {auto resolved=impl_->storage->resolve(r);if(resolved.availability!=Availability::available) report.warnings.push_back({r.id,"resource is not currently available: "+resolved.detail});} catch(const Error& e) {report.warnings.push_back({r.id,e.what()});}}}
        return report;
    } catch(const Error& e) {if(e.code()==ErrorCode::permission_denied) throw;ValidationReport r;r.errors.push_back({"project",e.what()});return r;}
}
void Project::rebuildIndex() {std::lock_guard lock(impl_->mutex);permit(impl_->caps.rebuildIndex,"rebuild index");if(!impl_->index) throw Error(ErrorCode::unavailable,"no semantic index is attached");impl_->index->rebuild(impl_->ensureGraph(),impl_->graphDigest());}
void Project::refresh() {std::lock_guard lock(impl_->mutex);impl_->loadHeader();}

struct Transaction::Impl {
    std::shared_ptr<Project::Impl> project;
    Snapshot base, working;
    std::string expectedManifest;
    bool done=false;
    void active() const {if(done) throw Error(ErrorCode::invalid_argument,"transaction is already complete");}
};
Transaction::Transaction(std::unique_ptr<Impl> impl):impl_(std::move(impl)) {}
Transaction::Transaction(Transaction&&) noexcept=default;
Transaction& Transaction::operator=(Transaction&&) noexcept=default;
Transaction::~Transaction()=default;
Transaction Project::begin() {
    std::lock_guard lock(impl_->mutex);permit(impl_->caps.read,"read");requireActor(impl_->actor);
    const auto& c=impl_->caps;permit(c.editProject||c.editGoal||c.editSchema||c.editEntities||c.editResources||c.assertRelations||c.proposeRelations||c.observeRelations||c.confirmRelations,"write transaction");
    auto t=std::make_unique<Transaction::Impl>();t->project=impl_;t->base=impl_->ensureGraph();t->working=t->base;t->expectedManifest=impl_->manifestText;return Transaction(std::move(t));
}
void Transaction::setName(std::string name) {
    impl_->active();permit(impl_->project->caps.editProject&&impl_->project->actor.kind==ActorKind::user,"user project edit");
    impl_->working.manifest.name=std::move(name);
}
void Transaction::mergeManifestExtensions(std::string json) {
    impl_->active();permit(impl_->project->caps.editProject&&impl_->project->actor.kind==ActorKind::user,"user project edit");
    impl_->working.manifest.extensionsJson=detail::mergeObjects(impl_->working.manifest.extensionsJson,json);
}
void Transaction::setGoal(Goal goal) {
    impl_->active();permit(impl_->project->caps.editGoal&&impl_->project->actor.kind==ActorKind::user,"user goal edit");
    if(goal.id!=impl_->working.goal.id) throw Error(ErrorCode::invalid_argument,"goal identity cannot be changed by editing it");
    if(!goal.specifiedBy.empty()&&goal.specifiedBy!=impl_->working.goal.specifiedBy&&goal.specifiedBy!=impl_->project->actor.id)throw Error(ErrorCode::permission_denied,"goal author differs from the host-provided actor");
    goal.specifiedBy=impl_->project->actor.id;goal.extensionsJson=detail::mergeObjects(impl_->working.goal.extensionsJson,goal.extensionsJson);impl_->working.goal=std::move(goal);
}
void Transaction::setSchema(Schema schema) {
    impl_->active();permit(impl_->project->caps.editSchema,"schema edit");
    schema.entitiesExtensionsJson=detail::mergeObjects(impl_->working.schema.entitiesExtensionsJson,schema.entitiesExtensionsJson);
    schema.relationsExtensionsJson=detail::mergeObjects(impl_->working.schema.relationsExtensionsJson,schema.relationsExtensionsJson);
    schema.constraintsExtensionsJson=detail::mergeObjects(impl_->working.schema.constraintsExtensionsJson,schema.constraintsExtensionsJson);
    for(auto& v:schema.entities) {auto it=findId(impl_->working.schema.entities,v.id);if(it!=impl_->working.schema.entities.end())v.extensionsJson=detail::mergeObjects(it->extensionsJson,v.extensionsJson);}
    for(auto& v:schema.relations) {auto it=findId(impl_->working.schema.relations,v.id);if(it!=impl_->working.schema.relations.end())v.extensionsJson=detail::mergeObjects(it->extensionsJson,v.extensionsJson);}
    for(auto& v:schema.constraints) {auto it=findId(impl_->working.schema.constraints,v.id);if(it!=impl_->working.schema.constraints.end())v.extensionsJson=detail::mergeObjects(it->extensionsJson,v.extensionsJson);}
    impl_->working.schema=std::move(schema);
}
void Transaction::putEntity(Entity e) {
    impl_->active();permit(impl_->project->caps.editEntities&&impl_->project->actor.kind==ActorKind::user,"user entity declaration");auto& v=impl_->working.entities;auto it=findId(v,e.id);
    if(it==v.end()){if(!e.declaredBy.empty()&&e.declaredBy!=impl_->project->actor.id)throw Error(ErrorCode::permission_denied,"entity actor differs from the host-provided actor");e.declaredBy=impl_->project->actor.id;v.push_back(std::move(e));}
    else{if(!e.declaredBy.empty()&&e.declaredBy!=it->declaredBy)throw Error(ErrorCode::permission_denied,"cannot replace the original declaration actor");e.declaredBy=it->declaredBy;e.extensionsJson=detail::mergeObjects(it->extensionsJson,e.extensionsJson);e.propertiesJson=detail::mergeObjects(it->propertiesJson,e.propertiesJson);*it=std::move(e);}
}
void Transaction::putResource(Resource r) {
    impl_->active();permit(impl_->project->caps.editResources&&impl_->project->actor.kind==ActorKind::user,"user resource selection");auto& v=impl_->working.resources;auto it=findId(v,r.id);
    if(it==v.end()){if(!r.selectedBy.empty()&&r.selectedBy!=impl_->project->actor.id)throw Error(ErrorCode::permission_denied,"resource actor differs from the host-provided actor");r.selectedBy=impl_->project->actor.id;v.push_back(std::move(r));}
    else{if(!r.selectedBy.empty()&&r.selectedBy!=it->selectedBy)throw Error(ErrorCode::permission_denied,"cannot replace the original selection actor");r.selectedBy=it->selectedBy;r.extensionsJson=detail::mergeObjects(it->extensionsJson,r.extensionsJson);r.propertiesJson=detail::mergeObjects(it->propertiesJson,r.propertiesJson);*it=std::move(r);}
}
void Transaction::putRelation(Relation r) {
    impl_->active();const auto& actor=impl_->project->actor;const auto& c=impl_->project->caps;
    if(r.origin==RelationOrigin::userAsserted) permit(c.assertRelations&&actor.kind==ActorKind::user,"user assertion");
    else if(r.origin==RelationOrigin::inferred) permit(c.proposeRelations&&(actor.kind==ActorKind::agent||actor.kind==ActorKind::system),"inference proposal");
    else permit(c.observeRelations&&actor.kind==ActorKind::system,"observed relation");
    if(r.confirmedBy||r.confirmedAt) throw Error(ErrorCode::permission_denied,"use explicit user confirmation for an inference");
    if(!r.actorId.empty()&&r.actorId!=actor.id) throw Error(ErrorCode::permission_denied,"relation actor differs from the host-provided actor");
    r.actorId=actor.id;auto& v=impl_->working.relations;auto it=findId(v,r.id);
    if(it==v.end())v.push_back(std::move(r));
    else {if(it->origin!=r.origin||it->actorId!=actor.id||it->confirmedBy) throw Error(ErrorCode::permission_denied,"cannot overwrite another actor's or a confirmed relation");r.extensionsJson=detail::mergeObjects(it->extensionsJson,r.extensionsJson);*it=std::move(r);}
}
void Transaction::confirmRelation(std::string_view id,std::string at) {
    impl_->active();permit(impl_->project->caps.confirmRelations&&impl_->project->actor.kind==ActorKind::user,"user confirmation");
    auto it=findId(impl_->working.relations,id);if(it==impl_->working.relations.end())throw Error(ErrorCode::not_found,"relation not found");
    if(it->origin!=RelationOrigin::inferred||at.empty())throw Error(ErrorCode::invalid_argument,"only an inference can be confirmed with a timestamp");
    it->confirmedBy=impl_->project->actor.id;it->confirmedAt=std::move(at);
}
void Transaction::removeEntity(std::string_view id){impl_->active();permit(impl_->project->caps.editEntities&&impl_->project->actor.kind==ActorKind::user,"user entity declaration");eraseId(impl_->working.entities,id);}
void Transaction::removeResource(std::string_view id){impl_->active();permit(impl_->project->caps.editResources&&impl_->project->actor.kind==ActorKind::user,"user resource selection");eraseId(impl_->working.resources,id);}
void Transaction::removeRelation(std::string_view id){
    impl_->active();auto it=findId(impl_->working.relations,id);if(it==impl_->working.relations.end())throw Error(ErrorCode::not_found,"relation not found");
    const auto& a=impl_->project->actor;const auto& c=impl_->project->caps;
    const bool ownProposal=it->origin==RelationOrigin::inferred&&!it->confirmedBy&&it->actorId==a.id&&c.proposeRelations;
    permit((a.kind==ActorKind::user&&c.assertRelations)||ownProposal,"relation removal");impl_->working.relations.erase(it);
}
std::uint64_t Transaction::commit() {
    impl_->active();auto& owner=*impl_->project;std::lock_guard lock(owner.mutex);detail::requireValid(detail::validateGraph(impl_->working));
    if(impl_->working==impl_->base) {
        if(owner.storage->read("manifest.json",maxManifestBytes)!=impl_->expectedManifest) throw Error(ErrorCode::conflict,"manifest changed");
        impl_->done=true;return impl_->base.manifest.revision;
    }
    if(impl_->base.manifest.revision==std::numeric_limits<std::uint64_t>::max()) throw Error(ErrorCode::limit,"project revision overflow");
    auto next=impl_->working;next.manifest.revision=impl_->base.manifest.revision+1;
    std::vector<std::string> changes;if(next.manifest.name!=impl_->base.manifest.name)changes.push_back("project.renamed");
    if(next.manifest.extensionsJson!=impl_->base.manifest.extensionsJson)changes.push_back("project.extensions.updated");
    if(next.goal!=impl_->base.goal)changes.push_back("goal.updated");if(next.schema!=impl_->base.schema)changes.push_back("schema.updated");
    if(next.entities!=impl_->base.entities)changes.push_back("entities.updated");if(next.resources!=impl_->base.resources)changes.push_back("resources.updated");if(next.relations!=impl_->base.relations)changes.push_back("relations.updated");
    auto timestamp=owner.storage->utcNow();if(timestamp.empty())throw Error(ErrorCode::invalid_argument,"history timestamp is required");
    detail::HistoryRecord history{{next.manifest.projectId,next.manifest.revision,owner.actor,std::move(timestamp),std::move(changes)},owner.decoded.documents.at("history")};
    auto publication=prepare(*owner.storage,next,history,impl_->expectedManifest);
    owner.storage->publish(impl_->expectedManifest,publication.objects,publication.manifest);
    owner.manifestText=publication.manifest;owner.decoded.value=next.manifest;owner.decoded.documents=std::move(publication.refs);owner.header=next;
    owner.header.entities.clear();owner.header.resources.clear();owner.header.relations.clear();owner.header.unknownNodesJson.clear();owner.header.contextJson.clear();owner.header.graphExtensionsJson="{}";
    owner.graph=std::move(next);impl_->done=true;return owner.graph->manifest.revision;
}
} // namespace iiProjectManager
