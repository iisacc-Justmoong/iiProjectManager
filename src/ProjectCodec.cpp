#include "ProjectCodec.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <set>

namespace iiProjectManager::detail {
namespace {
using Json = nlohmann::json;
constexpr std::size_t maxDepth = 64;
constexpr std::size_t maxItems = 1000000;

Json parse(std::string_view input, ErrorCode code = ErrorCode::invalid_format) {
    try {
        std::vector<std::set<std::string>> keys;
        std::size_t items = 0;
        auto callback = [&](int depth, Json::parse_event_t event, Json& parsed) {
            if (depth < 0 || static_cast<std::size_t>(depth) > maxDepth || ++items > maxItems)
                throw Error(ErrorCode::limit, "JSON nesting or item limit exceeded");
            if (event == Json::parse_event_t::object_start) keys.emplace_back();
            if (event == Json::parse_event_t::key) {
                if (keys.empty() || !keys.back().insert(parsed.get<std::string>()).second)
                    throw Error(code, "duplicate JSON key");
            }
            if (event == Json::parse_event_t::object_end) {
                if (keys.empty()) throw Error(code, "invalid JSON object nesting");
                keys.pop_back();
            }
            return true;
        };
        return Json::parse(input.begin(), input.end(), callback, true, false);
    } catch (const Error&) { throw; }
      catch (const std::exception& e) { throw Error(code, std::string("invalid JSON: ") + e.what()); }
}

std::string dump(const Json& value) {
    try { return value.dump(-1, ' ', false, Json::error_handler_t::strict); }
    catch (const std::exception& e) { throw Error(ErrorCode::invalid_argument, std::string("invalid JSON value: ") + e.what()); }
}
void object(const Json& value, std::string_view name) {
    if (!value.is_object()) throw Error(ErrorCode::invalid_format, std::string(name) + " must be an object");
}
Json extensions(std::string_view value) {
    auto j = parse(value, ErrorCode::invalid_argument);
    if (!j.is_object()) throw Error(ErrorCode::invalid_argument, "extensions and properties must be JSON objects");
    return j;
}
std::string extras(const Json& value, std::initializer_list<const char*> known) {
    Json result = value;
    for (const auto* key : known) result.erase(key);
    return dump(result);
}
std::string requiredString(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end() || !it->is_string()) throw Error(ErrorCode::invalid_format, std::string("missing string: ") + key);
    return it->get<std::string>();
}
std::string optionalString(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end()) return {};
    if (!it->is_string()) throw Error(ErrorCode::invalid_format, std::string("expected string: ") + key);
    return it->get<std::string>();
}
std::optional<std::string> optionalStringValue(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end() || it->is_null()) return {};
    if (!it->is_string()) throw Error(ErrorCode::invalid_format, std::string("expected optional string: ") + key);
    return it->get<std::string>();
}
std::optional<std::uint64_t> optionalUnsigned(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end() || it->is_null()) return {};
    if (!it->is_number_unsigned() && !(it->is_number_integer() && it->get<std::int64_t>() >= 0))
        throw Error(ErrorCode::invalid_format, std::string("expected nonnegative integer: ") + key);
    return it->get<std::uint64_t>();
}
bool optionalBool(const Json& value, const char* key, bool fallback = false) {
    auto it = value.find(key);
    if (it == value.end()) return fallback;
    if (!it->is_boolean()) throw Error(ErrorCode::invalid_format, std::string("expected boolean: ") + key);
    return it->get<bool>();
}
std::vector<std::string> stringArray(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end()) return {};
    if (!it->is_array()) throw Error(ErrorCode::invalid_format, std::string("expected array: ") + key);
    std::vector<std::string> result;
    for (const auto& item : *it) {
        if (!item.is_string()) throw Error(ErrorCode::invalid_format, std::string("expected string in: ") + key);
        result.push_back(item.get<std::string>());
    }
    return result;
}
Json objectField(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end()) return Json::object();
    object(*it, key); return *it;
}
const Json& arrayField(const Json& value, const char* key) {
    auto it = value.find(key);
    if (it == value.end() || !it->is_array()) throw Error(ErrorCode::invalid_format, std::string("missing array: ") + key);
    return *it;
}
std::string valueTypeName(ValueType type) {
    switch (type) {
    case ValueType::any: return "any"; case ValueType::string: return "string";
    case ValueType::integer: return "integer"; case ValueType::number: return "number";
    case ValueType::boolean: return "boolean"; case ValueType::object: return "object";
    case ValueType::array: return "array";
    }
    throw Error(ErrorCode::invalid_argument, "unknown property value type");
}
ValueType parseValueType(const std::string& value) {
    if (value=="any") return ValueType::any; if (value=="string") return ValueType::string;
    if (value=="integer") return ValueType::integer; if (value=="number") return ValueType::number;
    if (value=="boolean") return ValueType::boolean; if (value=="object") return ValueType::object;
    if (value=="array") return ValueType::array;
    throw Error(ErrorCode::unsupported_version, "unknown property value type: " + value);
}
std::string originName(RelationOrigin value) {
    switch(value) { case RelationOrigin::userAsserted: return "user_asserted";
    case RelationOrigin::observed: return "observed"; case RelationOrigin::inferred: return "inferred"; }
    throw Error(ErrorCode::invalid_argument, "unknown relation origin");
}
RelationOrigin parseOrigin(const std::string& value) {
    if (value=="user_asserted") return RelationOrigin::userAsserted;
    if (value=="observed") return RelationOrigin::observed;
    if (value=="inferred") return RelationOrigin::inferred;
    throw Error(ErrorCode::unsupported_version, "unknown relation origin: " + value);
}
Json defaultContext() {
    return Json{{"@vocab","https://iisacc.com/ns/project#"},
      {"iip","https://iisacc.com/ns/project#"}, {"name","https://schema.org/name"},
      {"description","https://schema.org/description"},
      {"semanticType",{{"@id","iip:semanticType"},{"@type","@id"}}},
      {"relationType",{{"@id","iip:relationType"},{"@type","@id"}}},
      {"subject",{{"@id","iip:subject"},{"@type","@id"}}},
      {"object",{{"@id","iip:object"},{"@type","@id"}}},
      {"properties",{{"@id","iip:properties"},{"@type","@json"}}}};
}
Json goalJson(const Goal& g) {
    auto j=extensions(g.extensionsJson);
    j["id"]=g.id; j["statement"]=g.statement; j["requirements"]=g.requirements;
    j["constraints"]=g.constraints; j["completionConditions"]=g.completionConditions; j["specifiedBy"]=g.specifiedBy;
    return j;
}
Goal parseGoal(const Json& j) {
    object(j,"goal");
    Goal g; g.id=requiredString(j,"id"); g.statement=requiredString(j,"statement");
    g.requirements=stringArray(j,"requirements"); g.constraints=stringArray(j,"constraints");
    g.completionConditions=stringArray(j,"completionConditions");g.specifiedBy=requiredString(j,"specifiedBy");
    g.extensionsJson=extras(j,{"id","statement","requirements","constraints","completionConditions","specifiedBy"}); return g;
}
Json schemaEntities(const Schema& schema) {
    auto j=extensions(schema.entitiesExtensionsJson); j["version"]=1; j["types"]=Json::array();
    for(const auto& v:schema.entities) { auto e=extensions(v.extensionsJson); e["id"]=v.id; e["label"]=v.label; e["description"]=v.description; e["parents"]=v.parents; j["types"].push_back(std::move(e)); }
    return j;
}
Json schemaRelations(const Schema& schema) {
    auto j=extensions(schema.relationsExtensionsJson); j["version"]=1; j["types"]=Json::array();
    for(const auto& v:schema.relations) { auto e=extensions(v.extensionsJson); e["id"]=v.id; e["label"]=v.label; e["description"]=v.description; e["sourceTypes"]=v.sourceTypes; e["targetTypes"]=v.targetTypes; e["acyclic"]=v.acyclic;
        if(v.maxOutgoing) e["maxOutgoing"]=*v.maxOutgoing; else e.erase("maxOutgoing");
        if(v.maxIncoming) e["maxIncoming"]=*v.maxIncoming; else e.erase("maxIncoming"); j["types"].push_back(std::move(e)); }
    return j;
}
Json schemaConstraints(const Schema& schema) {
    auto j=extensions(schema.constraintsExtensionsJson); j["version"]=1; j["constraints"]=Json::array();
    for(const auto& v:schema.constraints) { auto e=extensions(v.extensionsJson); e["id"]=v.id; e["entityType"]=v.entityType; e["property"]=v.property; e["description"]=v.description; e["valueType"]=valueTypeName(v.valueType); e["required"]=v.required; j["constraints"].push_back(std::move(e)); }
    return j;
}
void requireVersion(const Json& j) {
    auto it=j.find("version"); if(it==j.end() || !it->is_number_integer() || *it!=1) throw Error(ErrorCode::unsupported_version,"unsupported schema document version");
}
void parseSchemas(const Json& entities, const Json& relations, const Json& constraints, Schema& schema) {
    object(entities,"entities schema"); object(relations,"relations schema"); object(constraints,"constraints schema");
    requireVersion(entities); requireVersion(relations); requireVersion(constraints);
    schema.entitiesExtensionsJson=extras(entities,{"version","types"});
    schema.relationsExtensionsJson=extras(relations,{"version","types"});
    schema.constraintsExtensionsJson=extras(constraints,{"version","constraints"});
    for(const auto& e:arrayField(entities,"types")) { object(e,"entity type"); EntityType v; v.id=requiredString(e,"id"); v.label=optionalString(e,"label"); v.description=optionalString(e,"description"); v.parents=stringArray(e,"parents"); v.extensionsJson=extras(e,{"id","label","description","parents"}); schema.entities.push_back(std::move(v)); }
    for(const auto& e:arrayField(relations,"types")) { object(e,"relation type"); RelationType v; v.id=requiredString(e,"id"); v.label=optionalString(e,"label"); v.description=optionalString(e,"description"); v.sourceTypes=stringArray(e,"sourceTypes"); v.targetTypes=stringArray(e,"targetTypes"); v.acyclic=optionalBool(e,"acyclic"); v.maxOutgoing=optionalUnsigned(e,"maxOutgoing"); v.maxIncoming=optionalUnsigned(e,"maxIncoming"); v.extensionsJson=extras(e,{"id","label","description","sourceTypes","targetTypes","acyclic","maxOutgoing","maxIncoming"}); schema.relations.push_back(std::move(v)); }
    for(const auto& e:arrayField(constraints,"constraints")) { object(e,"constraint"); PropertyConstraint v; v.id=requiredString(e,"id"); v.entityType=requiredString(e,"entityType"); v.property=requiredString(e,"property"); v.description=optionalString(e,"description"); v.valueType=parseValueType(requiredString(e,"valueType")); v.required=optionalBool(e,"required"); v.extensionsJson=extras(e,{"id","entityType","property","description","valueType","required"}); schema.constraints.push_back(std::move(v)); }
}
Json entityJson(const Entity& e) {
    auto j=extensions(e.extensionsJson); j["@id"]=e.id; j["@type"]="iip:Entity"; j["semanticType"]=e.type;
    j["name"]=e.name; j["description"]=e.description; j["properties"]=extensions(e.propertiesJson);j["declaredBy"]=e.declaredBy; return j;
}
Json resourceJson(const Resource& r) {
    auto j=extensions(r.extensionsJson); j["@id"]=r.id; j["@type"]="iip:Resource"; j["name"]=r.name; j["purpose"]=r.purpose;
    j["location"]=r.location==ResourceLocation::embedded?"embedded":"reference"; j["locator"]=r.locator;
    j["mediaType"]=r.mediaType; j["derived"]=r.derived; j["properties"]=extensions(r.propertiesJson);j["selectedBy"]=r.selectedBy;
    if(r.sha256) j["sha256"]=*r.sha256; else j.erase("sha256"); if(r.size) j["size"]=*r.size; else j.erase("size"); return j;
}
Json relationJson(const Relation& r) {
    auto j=extensions(r.extensionsJson); j["@id"]=r.id; j["@type"]="iip:Relation"; j["relationType"]=r.type; j["subject"]=r.subject; j["object"]=r.object;
    j["origin"]=originName(r.origin); j["actorId"]=r.actorId; j["note"]=r.note;
    if(r.confirmedBy) j["confirmedBy"]=*r.confirmedBy; else j.erase("confirmedBy");
    if(r.confirmedAt) j["confirmedAt"]=*r.confirmedAt; else j.erase("confirmedAt"); return j;
}
Json graphJson(const Snapshot& s) {
    auto j=extensions(s.graphExtensionsJson); j["@context"]=s.contextJson.empty()?defaultContext():extensions(s.contextJson); j["@graph"]=Json::array();
    for(const auto& e:s.entities) j["@graph"].push_back(entityJson(e));
    for(const auto& r:s.resources) j["@graph"].push_back(resourceJson(r));
    for(const auto& r:s.relations) j["@graph"].push_back(relationJson(r));
    for(const auto& v:s.unknownNodesJson) { auto n=parse(v,ErrorCode::invalid_argument); object(n,"unknown graph node"); j["@graph"].push_back(std::move(n)); }
    return j;
}
}

bool validRelativePath(std::string_view path, std::string_view prefix) {
    if(path.empty() || !path.starts_with(prefix) || path.front()=='/' || path.find('\\')!=std::string_view::npos || path.find('\0')!=std::string_view::npos || path.find(':')!=std::string_view::npos) return false;
    std::size_t pos=0;
    while(pos<path.size()) { auto end=path.find('/',pos); auto part=path.substr(pos,end==std::string_view::npos?path.size()-pos:end-pos); if(part.empty()||part=="."||part=="..") return false; if(end==std::string_view::npos) break; pos=end+1; if(pos==path.size()) return false; }
    return true;
}
bool validDigest(std::string_view digest) {
    return digest.size()==64 && std::all_of(digest.begin(),digest.end(),[](unsigned char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
std::string mergeObjects(std::string_view previous, std::string_view replacement) {
    auto a=extensions(previous),b=extensions(replacement); for(auto it=b.begin();it!=b.end();++it) a[it.key()]=it.value(); return dump(a);
}

DecodedManifest decodeManifest(std::string_view text) {
    auto j=parse(text); object(j,"manifest");
    if(requiredString(j,"format")!="iisacc.project") throw Error(ErrorCode::invalid_format,"unrecognized project format");
    auto v=j.find("formatVersion"); if(v==j.end()||!v->is_object()||!v->contains("major")||!(*v)["major"].is_number_integer()||(*v)["major"]!=1)
        throw Error(ErrorCode::unsupported_version,"unsupported project format major version");
    if(!v->contains("minor")||!(*v)["minor"].is_number_integer()||(*v)["minor"]!=0)
        throw Error(ErrorCode::unsupported_version,"unsupported project format minor version");
    DecodedManifest out; out.value.projectId=requiredString(j,"projectId"); out.value.name=requiredString(j,"name");
    out.value.owner=optionalString(j,"owner"); out.value.createdAt=optionalString(j,"createdAt");
    auto revision=optionalUnsigned(j,"revision"); if(!revision||!*revision) throw Error(ErrorCode::invalid_format,"missing project revision"); out.value.revision=*revision;
    auto docs=j.find("documents"); if(docs==j.end()||!docs->is_object()) throw Error(ErrorCode::invalid_format,"missing document map");
    for(const auto* name:{"goal","entitiesSchema","relationsSchema","constraintsSchema","ontology","history"}) {
        auto it=docs->find(name); if(it==docs->end()||!it->is_object()) throw Error(ErrorCode::invalid_format,std::string("missing document: ")+name);
        DocumentRef ref{requiredString(*it,"path"),requiredString(*it,"sha256")};
        if(!validRelativePath(ref.path,"revisions/")||!validDigest(ref.digest)) throw Error(ErrorCode::invalid_format,std::string("invalid document reference: ")+name);
        out.documents.emplace(name,std::move(ref));
    }
    out.value.extensionsJson=extras(j,{"format","formatVersion","projectId","name","owner","createdAt","revision","documents","index","assetRoot","agentEntry"});
    return out;
}
std::string encodeManifest(const Manifest& value,const std::map<std::string,DocumentRef>& refs,std::string_view previous) {
    auto j=previous.empty()?Json::object():parse(previous);object(j,"manifest");
    auto extra=extensions(value.extensionsJson);for(auto it=extra.begin();it!=extra.end();++it)j[it.key()]=it.value();
    j["format"]="iisacc.project";
    if(!j.contains("formatVersion")||!j["formatVersion"].is_object())j["formatVersion"]=Json::object();
    j["formatVersion"]["major"]=1;j["formatVersion"]["minor"]=0;
    j["projectId"]=value.projectId; j["name"]=value.name; j["owner"]=value.owner; j["createdAt"]=value.createdAt; j["revision"]=value.revision;
    if(!j.contains("documents")||!j["documents"].is_object())j["documents"]=Json::object();
    for(const auto& [name,ref]:refs) {if(!j["documents"].contains(name)||!j["documents"][name].is_object())j["documents"][name]=Json::object();j["documents"][name]["path"]=ref.path;j["documents"][name]["sha256"]=ref.digest;}
    if(!j.contains("index"))j["index"]={{"path","index/project.sqlite"},{"authoritative",false}};
    if(!j.contains("assetRoot"))j["assetRoot"]="assets/";
    if(!j.contains("agentEntry"))j["agentEntry"]={
      {"readOrder",Json::array({"manifest","goal","schema","index","asset-resolution"})},
      {"authorization","The host grants actual permissions; these declarations do not grant access."},
      {"operations",Json::array({
        Json{{"id","inspect"},{"effect","read"},{"description","Read identity, goal and semantic schema"},{"capability","read"}},
        Json{{"id","query"},{"effect","read"},{"description","Find entities and resources without loading asset data"},{"capability","read"}},
        Json{{"id","relations"},{"effect","read"},{"description","Traverse declared, observed or inferred relationships"},{"capability","read"}},
        Json{{"id","resolve"},{"effect","read"},{"description","Resolve one explicitly selected resource"},{"capability","resolve"}},
        Json{{"id","proposeRelation"},{"effect","write"},{"description","Record an inference separately from user assertions"},{"capability","proposeRelations"}},
        Json{{"id","confirmRelation"},{"effect","write"},{"description","Record explicit user confirmation of an inference"},{"capability","confirmRelations"}},
        Json{{"id","editProject"},{"effect","write"},{"description","Edit the project name and app extensions without changing its identity"},{"capability","editProject"}},
        Json{{"id","editGoal"},{"effect","write"},{"description","Change the user-specified goal"},{"capability","editGoal"}},
        Json{{"id","editSchema"},{"effect","write"},{"description","Change semantic types and constraints"},{"capability","editSchema"}},
        Json{{"id","editResources"},{"effect","write"},{"description","Change resources explicitly selected by a user"},{"capability","editResources"}}
      })}};
    return dump(j);
}
Documents encodeDocuments(const Snapshot& s) {
    Documents d; d.content["goal"]=dump(goalJson(s.goal)); d.content["entitiesSchema"]=dump(schemaEntities(s.schema));
    d.content["relationsSchema"]=dump(schemaRelations(s.schema)); d.content["constraintsSchema"]=dump(schemaConstraints(s.schema)); d.content["ontology"]=dump(graphJson(s)); return d;
}
std::string encodeHistory(const HistoryRecord& r) {
    std::string kind;
    switch(r.entry.actor.kind){case ActorKind::user:kind="user";break;case ActorKind::agent:kind="agent";break;case ActorKind::system:kind="system";break;}
    Json j={{"version",1},{"projectId",r.entry.projectId},{"revision",r.entry.revision},{"actor",{{"id",r.entry.actor.id},{"kind",kind}}},
            {"timestamp",r.entry.timestamp},{"changes",r.entry.changes}};
    if(r.previous)j["previous"]={{"path",r.previous->path},{"sha256",r.previous->digest}};else j["previous"]=nullptr;
    return dump(j);
}
HistoryRecord decodeHistory(std::string_view text) {
    auto j=parse(text);object(j,"history");requireVersion(j);HistoryRecord r;r.entry.projectId=requiredString(j,"projectId");
    auto revision=optionalUnsigned(j,"revision");if(!revision||!*revision)throw Error(ErrorCode::invalid_format,"invalid history revision");r.entry.revision=*revision;
    auto actor=j.find("actor");if(actor==j.end()||!actor->is_object())throw Error(ErrorCode::invalid_format,"missing history actor");
    r.entry.actor.id=requiredString(*actor,"id");auto kind=requiredString(*actor,"kind");
    if(kind=="user")r.entry.actor.kind=ActorKind::user;else if(kind=="agent")r.entry.actor.kind=ActorKind::agent;else if(kind=="system")r.entry.actor.kind=ActorKind::system;else throw Error(ErrorCode::unsupported_version,"unknown history actor kind");
    r.entry.timestamp=requiredString(j,"timestamp");r.entry.changes=stringArray(j,"changes");
    auto previous=j.find("previous");if(previous!=j.end()&&!previous->is_null()){
        object(*previous,"previous history");DocumentRef ref{requiredString(*previous,"path"),requiredString(*previous,"sha256")};
        if(!validRelativePath(ref.path,"revisions/")||!validDigest(ref.digest))throw Error(ErrorCode::invalid_format,"invalid previous history reference");r.previous=std::move(ref);
    }
    return r;
}
void decodeHeader(const Documents& docs,Snapshot& s) {
    try { s.goal=parseGoal(parse(docs.content.at("goal"))); parseSchemas(parse(docs.content.at("entitiesSchema")),parse(docs.content.at("relationsSchema")),parse(docs.content.at("constraintsSchema")),s.schema); }
    catch(const std::out_of_range&) { throw Error(ErrorCode::invalid_format,"missing project document"); }
}
void decodeGraph(std::string_view text,Snapshot& s) {
    auto j=parse(text); object(j,"ontology"); auto c=j.find("@context"); if(c==j.end()||!c->is_object()) throw Error(ErrorCode::invalid_format,"JSON-LD context must be inline and self-contained");
    s.contextJson=dump(*c); s.graphExtensionsJson=extras(j,{"@context","@graph"});
    for(const auto& n:arrayField(j,"@graph")) {
        object(n,"graph node"); auto typeNode=n.find("@type");auto type=typeNode!=n.end()&&typeNode->is_string()?typeNode->get<std::string>():std::string{};
        if(type=="iip:Entity") { Entity e; e.id=requiredString(n,"@id"); e.type=requiredString(n,"semanticType"); e.name=optionalString(n,"name"); e.description=optionalString(n,"description"); e.propertiesJson=dump(objectField(n,"properties"));e.declaredBy=requiredString(n,"declaredBy"); e.extensionsJson=extras(n,{"@id","@type","semanticType","name","description","properties","declaredBy"}); s.entities.push_back(std::move(e)); }
        else if(type=="iip:Resource") { Resource r; r.id=requiredString(n,"@id"); r.name=optionalString(n,"name"); r.purpose=requiredString(n,"purpose"); r.locator=requiredString(n,"locator"); r.mediaType=optionalString(n,"mediaType"); auto loc=requiredString(n,"location"); if(loc=="embedded") r.location=ResourceLocation::embedded; else if(loc=="reference") r.location=ResourceLocation::reference; else throw Error(ErrorCode::unsupported_version,"unknown resource location: "+loc); r.derived=optionalBool(n,"derived"); r.sha256=optionalStringValue(n,"sha256"); r.size=optionalUnsigned(n,"size"); r.propertiesJson=dump(objectField(n,"properties"));r.selectedBy=requiredString(n,"selectedBy"); r.extensionsJson=extras(n,{"@id","@type","name","purpose","locator","mediaType","location","derived","sha256","size","properties","selectedBy"}); s.resources.push_back(std::move(r)); }
        else if(type=="iip:Relation") { Relation r; r.id=requiredString(n,"@id"); r.type=requiredString(n,"relationType"); r.subject=requiredString(n,"subject"); r.object=requiredString(n,"object"); r.origin=parseOrigin(requiredString(n,"origin")); r.actorId=requiredString(n,"actorId"); r.note=optionalString(n,"note"); r.confirmedBy=optionalStringValue(n,"confirmedBy"); r.confirmedAt=optionalStringValue(n,"confirmedAt"); r.extensionsJson=extras(n,{"@id","@type","relationType","subject","object","origin","actorId","note","confirmedBy","confirmedAt"}); s.relations.push_back(std::move(r)); }
        else s.unknownNodesJson.push_back(dump(n));
    }
}
} // namespace iiProjectManager::detail
