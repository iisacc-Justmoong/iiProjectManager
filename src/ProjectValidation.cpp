#include "ProjectValidation.h"
#include "ProjectCodec.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <deque>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace iiProjectManager::detail {
namespace {
using Json = nlohmann::json;
constexpr std::size_t maxDefinitions=4096, maxNodes=200000, maxRelations=400000;
bool blank(std::string_view text) { return text.empty() || std::all_of(text.begin(),text.end(),[](unsigned char c){return std::isspace(c)!=0;}); }
void error(ValidationReport& r,std::string path,std::string message) { r.errors.push_back({std::move(path),std::move(message)}); }
bool bounded(std::string_view text,std::size_t max=4096) { return text.size()<=max && text.find('\0')==std::string_view::npos; }
bool isA(std::string_view actual,std::string_view expected,const std::map<std::string,const EntityType*>& types) {
    std::vector<std::string> pending{std::string(actual)}; std::set<std::string> seen;
    while(!pending.empty()) { auto id=std::move(pending.back()); pending.pop_back(); if(id==expected) return true; if(!seen.insert(id).second) continue; auto it=types.find(id); if(it!=types.end()) pending.insert(pending.end(),it->second->parents.begin(),it->second->parents.end()); }
    return false;
}
bool accepts(std::string_view actual,const std::vector<std::string>& allowed,const std::map<std::string,const EntityType*>& types) {
    return allowed.empty() || std::any_of(allowed.begin(),allowed.end(),[&](const auto& id){return isA(actual,id,types);});
}
bool matches(const Json& value,ValueType type) {
    switch(type) { case ValueType::any:return true; case ValueType::string:return value.is_string();
    case ValueType::integer:return value.is_number_integer(); case ValueType::number:return value.is_number();
    case ValueType::boolean:return value.is_boolean(); case ValueType::object:return value.is_object(); case ValueType::array:return value.is_array(); }
    return false;
}
void validateProperties(ValidationReport& out,std::string_view id,std::string_view type,std::string_view raw,
                        const Schema& schema,const std::map<std::string,const EntityType*>& types) {
    auto j=Json::parse(raw.begin(),raw.end(),nullptr,false);
    if(j.is_discarded()||!j.is_object()) {error(out,std::string(id),"properties must be a JSON object");return;}
    for(const auto& c:schema.constraints) if(isA(type,c.entityType,types)) {
        auto it=j.find(c.property);
        if(it==j.end()) { if(c.required) error(out,std::string(id)+"/properties/"+c.property,"required property is missing"); }
        else if(!matches(*it,c.valueType)) error(out,std::string(id)+"/properties/"+c.property,"property has the wrong value type");
    }
}
}

ValidationReport validateHeader(const Snapshot& s) {
    ValidationReport out;
    if(blank(s.manifest.projectId)||!bounded(s.manifest.projectId)) error(out,"manifest.projectId","project identity is required");
    if(blank(s.manifest.name)||!bounded(s.manifest.name)) error(out,"manifest.name","project name is required");
    if(blank(s.goal.id)||!bounded(s.goal.id)) error(out,"goal.id","goal identity is required");
    if(blank(s.goal.statement)||!bounded(s.goal.statement,65536)) error(out,"goal.statement","an explicit user goal is required");
    if(blank(s.goal.specifiedBy)||!bounded(s.goal.specifiedBy)) error(out,"goal.specifiedBy","goal author identity is required");
    if(s.schema.entities.size()>maxDefinitions||s.schema.relations.size()>maxDefinitions||s.schema.constraints.size()>maxDefinitions)
        error(out,"schema","schema definition limit exceeded");
    std::map<std::string,const EntityType*> types;
    for(const auto& v:s.schema.entities) {
        if(blank(v.id)||!bounded(v.id)||blank(v.label)||blank(v.description)) error(out,"schema.entities","entity type needs id, label and description");
        if(!types.emplace(v.id,&v).second) error(out,"schema.entities/"+v.id,"duplicate entity type");
    }
    for(const auto* id:{"iip:Entity","iip:Goal","iip:Resource"}) if(!types.contains(id)) error(out,"schema.entities",std::string("missing core type ")+id);
    for(const auto& v:s.schema.entities) for(const auto& p:v.parents)
        if(!types.contains(p)) error(out,"schema.entities/"+v.id,"unknown parent: "+p);
    // Kahn's algorithm avoids recursive stack growth for extensible schemas.
    std::map<std::string,std::size_t> degree; std::map<std::string,std::vector<std::string>> children;
    for(const auto& [id,type]:types) {degree[id]=0; (void)type;}
    for(const auto& [id,type]:types) for(const auto& p:type->parents) if(types.contains(p)) {++degree[id];children[p].push_back(id);}
    std::deque<std::string> ready; for(const auto& [id,d]:degree) if(!d) ready.push_back(id); std::size_t visited=0;
    while(!ready.empty()) {auto id=std::move(ready.front()); ready.pop_front();++visited;for(const auto& child:children[id]) if(--degree[child]==0) ready.push_back(child);}
    if(visited!=types.size()) error(out,"schema.entities","entity type hierarchy contains a cycle");
    std::set<std::string> relationTypes;
    for(const auto& v:s.schema.relations) {
        if(blank(v.id)||!bounded(v.id)||blank(v.label)||blank(v.description)) error(out,"schema.relations","relation type needs id, label and description");
        if(!relationTypes.insert(v.id).second) error(out,"schema.relations/"+v.id,"duplicate relation type");
        for(const auto& t:v.sourceTypes) if(!types.contains(t)) error(out,"schema.relations/"+v.id,"unknown source type: "+t);
        for(const auto& t:v.targetTypes) if(!types.contains(t)) error(out,"schema.relations/"+v.id,"unknown target type: "+t);
    }
    std::set<std::string> constraints;
    for(const auto& v:s.schema.constraints) {
        if(blank(v.id)||blank(v.entityType)||blank(v.property)) error(out,"schema.constraints","constraint needs id, entity type and property");
        if(!constraints.insert(v.id).second) error(out,"schema.constraints/"+v.id,"duplicate constraint");
        if(!types.contains(v.entityType)) error(out,"schema.constraints/"+v.id,"unknown constrained type");
    }
    return out;
}

ValidationReport validateGraph(const Snapshot& s) {
    auto out=validateHeader(s);
    if(s.entities.size()+s.resources.size()+s.unknownNodesJson.size()>maxNodes||s.relations.size()>maxRelations) {
        error(out,"ontology","graph size limit exceeded");return out;
    }
    std::map<std::string,const EntityType*> types; for(const auto& t:s.schema.entities) types.emplace(t.id,&t);
    std::map<std::string,const RelationType*> relationTypes; for(const auto& t:s.schema.relations) relationTypes.emplace(t.id,&t);
    std::unordered_map<std::string,std::string> nodes;
    auto addNode=[&](const std::string& id,const std::string& type) {
        if(blank(id)||!bounded(id)) {error(out,"ontology","node identity is required");return;}
        if(!nodes.emplace(id,type).second) error(out,"ontology/"+id,"duplicate identity");
    };
    addNode(s.goal.id,"iip:Goal");
    for(const auto& e:s.entities) {
        addNode(e.id,e.type);
        if(blank(e.type)||!types.contains(e.type)) error(out,"ontology/"+e.id,"entity type is not defined in the project schema");
        if(blank(e.name)||!bounded(e.name)||!bounded(e.description,65536)) error(out,"ontology/"+e.id,"entity name or description is invalid");
        if(blank(e.declaredBy)||!bounded(e.declaredBy)) error(out,"ontology/"+e.id,"entity declaration actor is required");
        validateProperties(out,e.id,e.type,e.propertiesJson,s.schema,types);
    }
    for(const auto& r:s.resources) {
        addNode(r.id,"iip:Resource");
        if(blank(r.name)||blank(r.purpose)||blank(r.locator)||!bounded(r.name)||!bounded(r.purpose,65536)||!bounded(r.locator,16384))
            error(out,"ontology/"+r.id,"resource name, user-specified purpose and locator are required");
        if(blank(r.selectedBy)||!bounded(r.selectedBy)) error(out,"ontology/"+r.id,"resource selection actor is required");
        if(r.location==ResourceLocation::embedded&&!validRelativePath(r.locator,"assets/")) error(out,"ontology/"+r.id,"embedded locator must stay under assets/");
        if(r.sha256&&!validDigest(*r.sha256)) error(out,"ontology/"+r.id,"SHA-256 must be 64 lowercase hexadecimal characters");
        validateProperties(out,r.id,"iip:Resource",r.propertiesJson,s.schema,types);
    }
    for(const auto& raw:s.unknownNodesJson) {
        auto n=Json::parse(raw,nullptr,false);
        if(n.is_discarded()||!n.is_object()) {error(out,"ontology","unknown extension node must be an object");continue;}
        auto id=n.find("@id"),type=n.find("@type");
        if(id!=n.end()&&id->is_string()) addNode(id->get<std::string>(),type!=n.end()&&type->is_string()?type->get<std::string>():"iip:Entity");
    }
    std::unordered_set<std::string> allIds; for(const auto& [id,type]:nodes) {allIds.insert(id);(void)type;}
    std::map<std::pair<std::string,std::string>,std::size_t> outgoing,incoming;
    std::map<std::string,std::vector<std::pair<std::string,std::string>>> acyclicEdges;
    for(const auto& r:s.relations) {
        if(blank(r.id)||!bounded(r.id)||!allIds.insert(r.id).second) error(out,"ontology/"+r.id,"relation identity is empty or duplicated");
        auto type=relationTypes.find(r.type); if(type==relationTypes.end()) {error(out,"ontology/"+r.id,"relation type is not defined in the project schema");continue;}
        auto source=nodes.find(r.subject),target=nodes.find(r.object);
        if(source==nodes.end()||target==nodes.end()) {error(out,"ontology/"+r.id,"relation endpoint is missing");continue;}
        if(!accepts(source->second,type->second->sourceTypes,types)) error(out,"ontology/"+r.id,"source type violates relation schema");
        if(!accepts(target->second,type->second->targetTypes,types)) error(out,"ontology/"+r.id,"target type violates relation schema");
        if(blank(r.actorId)) error(out,"ontology/"+r.id,"relation provenance actor is required");
        if(r.confirmedBy.has_value()!=r.confirmedAt.has_value() || (r.confirmedBy&&blank(*r.confirmedBy)) || (r.confirmedAt&&blank(*r.confirmedAt))) error(out,"ontology/"+r.id,"confirmation requires actor and time");
        if(r.confirmedBy && r.origin!=RelationOrigin::inferred) error(out,"ontology/"+r.id,"only inferred relations can be confirmed");
        // A proposal is not yet a project fact. It must obey endpoint types,
        // but cannot consume cardinality or introduce a cycle for confirmed
        // relationships until a user actually confirms it.
        if(r.origin==RelationOrigin::inferred&&!r.confirmedBy) continue;
        auto& outCount=outgoing[{r.type,r.subject}]; ++outCount;
        auto& inCount=incoming[{r.type,r.object}]; ++inCount;
        if(type->second->maxOutgoing&&outCount>*type->second->maxOutgoing) error(out,"ontology/"+r.id,"maximum outgoing cardinality exceeded");
        if(type->second->maxIncoming&&inCount>*type->second->maxIncoming) error(out,"ontology/"+r.id,"maximum incoming cardinality exceeded");
        if(type->second->acyclic) acyclicEdges[r.type].emplace_back(r.subject,r.object);
    }
    for(const auto& [type,edges]:acyclicEdges) {
        std::unordered_map<std::string,std::size_t> degree; std::unordered_map<std::string,std::vector<std::string>> next;
        for(const auto& [a,b]:edges) {degree.try_emplace(a,0);++degree[b];next[a].push_back(b);}
        std::deque<std::string> q;for(const auto& [id,d]:degree) if(!d) q.push_back(id);std::size_t count=0;
        while(!q.empty()){auto id=std::move(q.front());q.pop_front();++count;for(const auto& child:next[id]) if(--degree[child]==0)q.push_back(child);}
        if(count!=degree.size()) error(out,"ontology/"+type,"acyclic relation contains a cycle");
    }
    return out;
}
void requireValid(const ValidationReport& report) {
    if(!report.ok()) throw Error(ErrorCode::validation,report.errors.front().path+": "+report.errors.front().message);
}
} // namespace iiProjectManager::detail
