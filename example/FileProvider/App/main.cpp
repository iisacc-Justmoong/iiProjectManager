#include "ProviderPackage.h"
#include <iiJson/Json.h>
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace iiProjectManager;
using iiProjectManagerFileProvider::ProviderPackage;
using Value=ii::json::Value;
using Object=Value::Object;
using Array=Value::Array;
namespace fs=std::filesystem;

namespace {
using Options=std::map<std::string,std::vector<std::string>,std::less<>>;
Options parse(int argc,char** argv) {
    Options result;
    for(int i=3;i<argc;i+=2) {
        std::string key=argv[i];if(!key.starts_with("--")||i+1==argc)throw Error(ErrorCode::invalid_argument,"options require --name value pairs");
        result[key.substr(2)].emplace_back(argv[i+1]);
    }
    return result;
}
void allowed(const Options& opts,std::initializer_list<std::string_view> keys) {
    for(const auto& [key,values]:opts) {
        if(std::find(keys.begin(),keys.end(),key)==keys.end())throw Error(ErrorCode::invalid_argument,"unknown option: --"+key);
        if(values.size()>1 && key!="requirement" && key!="constraint" && key!="completion")throw Error(ErrorCode::invalid_argument,"duplicate option: --"+key);
    }
}
std::string get(const Options& opts,std::string_view key,std::string fallback={}) {
    auto it=opts.find(key);return it==opts.end()?std::move(fallback):it->second.front();
}
std::string required(const Options& opts,std::string_view key) {
    auto value=get(opts,key);if(value.empty())throw Error(ErrorCode::invalid_argument,"missing required option --"+std::string(key));return value;
}
std::vector<std::string> list(const Options& opts,std::string_view key) {auto it=opts.find(key);return it==opts.end()?std::vector<std::string>{}:it->second;}
bool boolean(const Options& opts,std::string_view key,bool fallback=false) {auto value=get(opts,key,fallback?"true":"false");if(value=="true")return true;if(value=="false")return false;throw Error(ErrorCode::invalid_argument,"expected true or false for --"+std::string(key));}
std::size_t number(const Options& opts,std::string_view key,std::size_t fallback) {auto v=get(opts,key);if(v.empty())return fallback;std::size_t n{};auto [p,e]=std::from_chars(v.data(),v.data()+v.size(),n);if(e!=std::errc{}||p!=v.data()+v.size())throw Error(ErrorCode::invalid_argument,"invalid number for --"+std::string(key));return n;}
Value strings(const std::vector<std::string>& values) {Array a;for(const auto& s:values)a.emplace_back(s);return Value(std::move(a));}
Value jsonValue(const std::string& text) {auto value=ii::json::parse(text);if(!value)throw Error(ErrorCode::invalid_format,"invalid JSON extension: "+value.error().message);return std::move(*value);}
void emit(Object value) {auto text=ii::json::stringify(Value(std::move(value)));if(!text)throw std::runtime_error("cannot serialize result: "+text.error().message);std::cout<<*text<<'\n';}
std::string kind(NodeKind v) {switch(v){case NodeKind::goal:return "goal";case NodeKind::entity:return "entity";case NodeKind::resource:return "resource";default:return "all";}}
NodeKind kind(const std::string& v) {if(v=="all")return NodeKind::all;if(v=="goal")return NodeKind::goal;if(v=="entity")return NodeKind::entity;if(v=="resource")return NodeKind::resource;throw Error(ErrorCode::invalid_argument,"invalid node kind");}
std::string origin(RelationOrigin v) {switch(v){case RelationOrigin::userAsserted:return "userAsserted";case RelationOrigin::observed:return "observed";case RelationOrigin::inferred:return "inferred";}return {};}
std::string actorKind(ActorKind v) {switch(v){case ActorKind::user:return "user";case ActorKind::agent:return "agent";case ActorKind::system:return "system";}return {};}
Value optional(const std::optional<std::string>& v) {return v?Value(*v):Value(nullptr);}
Value goalValue(const Goal& g) {return Value(Object{{"id",Value(g.id)},{"statement",Value(g.statement)},{"specifiedBy",Value(g.specifiedBy)},{"requirements",strings(g.requirements)},{"constraints",strings(g.constraints)},{"completionConditions",strings(g.completionConditions)},{"extensions",jsonValue(g.extensionsJson)}});}
Value schemaValue(const Schema& s) {
    Array entities,relations,constraints;
    for(const auto& e:s.entities)entities.emplace_back(Object{{"id",Value(e.id)},{"label",Value(e.label)},{"description",Value(e.description)},{"parents",strings(e.parents)},{"extensions",jsonValue(e.extensionsJson)}});
    for(const auto& r:s.relations)relations.emplace_back(Object{{"id",Value(r.id)},{"label",Value(r.label)},{"description",Value(r.description)},{"sourceTypes",strings(r.sourceTypes)},{"targetTypes",strings(r.targetTypes)},{"maxOutgoing",r.maxOutgoing?Value(*r.maxOutgoing):Value(nullptr)},{"maxIncoming",r.maxIncoming?Value(*r.maxIncoming):Value(nullptr)},{"acyclic",Value(r.acyclic)},{"extensions",jsonValue(r.extensionsJson)}});
    for(const auto& c:s.constraints){std::string type;switch(c.valueType){case ValueType::any:type="any";break;case ValueType::string:type="string";break;case ValueType::integer:type="integer";break;case ValueType::number:type="number";break;case ValueType::boolean:type="boolean";break;case ValueType::object:type="object";break;case ValueType::array:type="array";break;}
        constraints.emplace_back(Object{{"id",Value(c.id)},{"entityType",Value(c.entityType)},{"property",Value(c.property)},{"description",Value(c.description)},{"valueType",Value(type)},{"required",Value(c.required)},{"extensions",jsonValue(c.extensionsJson)}});}
    return Value(Object{{"entities",Value(std::move(entities))},{"relations",Value(std::move(relations))},{"constraints",Value(std::move(constraints))},{"entityExtensions",jsonValue(s.entitiesExtensionsJson)},{"relationExtensions",jsonValue(s.relationsExtensionsJson)},{"constraintExtensions",jsonValue(s.constraintsExtensionsJson)}});
}
Actor actor(const Options& opts,bool writing) {auto role=get(opts,"role","user");auto id=writing?required(opts,"actor"):get(opts,"actor","local-reader");if(role=="user")return {ActorKind::user,id};if(role=="agent")return {ActorKind::agent,id};throw Error(ErrorCode::invalid_argument,"role must be user or agent");}
Capabilities granted(const Actor& a,bool writing) {if(!writing)return Capabilities::readOnly();return a.kind==ActorKind::agent?Capabilities::agentProposer():Capabilities::editor();}
std::shared_ptr<SemanticIndex> existingIndex(const std::shared_ptr<ProviderPackage>& p) {try{return p->openIndex(false);}catch(const Error&){return {};}}
}

int main(int argc,char** argv) {
    try {
        if(argc<3)throw Error(ErrorCode::invalid_argument,"usage: ii-project COMMAND /absolute/path/Project.iiproject [--option value ...]; see the integration documentation");
        std::string command=argv[1];auto opts=parse(argc,argv);auto provider=std::make_shared<ProviderPackage>(fs::path(argv[2]));
        if(command=="create") {
            allowed(opts,{"actor","role","id","name","goal-id","goal","requirement","constraint","completion"});auto a=actor(opts,true);
            Manifest m{.projectId=required(opts,"id"),.name=required(opts,"name")};
            Goal g{.id=required(opts,"goal-id"),.statement=required(opts,"goal"),.requirements=list(opts,"requirement"),.constraints=list(opts,"constraint"),.completionConditions=list(opts,"completion")};
            auto p=Project::create(provider,std::move(m),std::move(g),defaultSchema(),a,granted(a,true));
            emit({{"ok",Value(true)},{"projectId",Value(p.manifest().projectId)},{"revision",Value(p.manifest().revision)}});return 0;
        }
        const bool writing=command=="set-goal"||command=="add-entity"||command=="add-resource"||command=="relate"||command=="confirm"||command=="rebuild-index"||command=="import";
        auto a=actor(opts,writing);auto caps=granted(a,writing);
        if(command=="rebuild-index"&&a.kind!=ActorKind::user)throw Error(ErrorCode::permission_denied,"only a user can rebuild the local index");
        auto index=command=="rebuild-index"?provider->openIndex(true):existingIndex(provider);
        auto p=Project::open(provider,a,caps,index);
        if(command=="inspect") {
            allowed(opts,{"actor","role"});auto m=p.manifest();auto c=p.capabilities();
            emit({{"ok",Value(true)},{"projectId",Value(m.projectId)},{"name",Value(m.name)},{"owner",Value(m.owner)},{"createdAt",Value(m.createdAt)},{"revision",Value(m.revision)},{"extensions",jsonValue(m.extensionsJson)},{"goal",goalValue(p.goal())},{"schema",schemaValue(p.schema())},{"capabilities",Value(Object{{"read",Value(c.read)},{"resolve",Value(c.resolve)},{"editProject",Value(c.editProject)},{"editGoal",Value(c.editGoal)},{"editSchema",Value(c.editSchema)},{"editEntities",Value(c.editEntities)},{"editResources",Value(c.editResources)},{"proposeRelations",Value(c.proposeRelations)},{"assertRelations",Value(c.assertRelations)},{"confirmRelations",Value(c.confirmRelations)}})}});return 0;
        }
        if(command=="query") {
            allowed(opts,{"actor","role","kind","type","text","after","limit"});Query q{.kind=kind(get(opts,"kind","all")),.type=get(opts,"type"),.text=get(opts,"text"),.afterId=get(opts,"after"),.limit=number(opts,"limit",128)};
            auto result=p.query(q);Array entries;for(const auto& e:result.entries)entries.emplace_back(Object{{"id",Value(e.id)},{"type",Value(e.type)},{"kind",Value(kind(e.kind))},{"name",Value(e.name)},{"purpose",Value(e.purpose)}});
            emit({{"ok",Value(true)},{"revision",Value(p.manifest().revision)},{"entries",Value(std::move(entries))},{"next",optional(result.next)}});return 0;
        }
        if(command=="relations") {
            allowed(opts,{"actor","role","node","type","after","limit","include-proposals"});RelationQuery q{.nodeId=get(opts,"node"),.type=get(opts,"type"),.afterId=get(opts,"after"),.includeUnconfirmedInferences=boolean(opts,"include-proposals"),.limit=number(opts,"limit",128)};
            auto result=p.relations(q);Array values;for(const auto& r:result.relations)values.emplace_back(Object{{"id",Value(r.id)},{"type",Value(r.type)},{"subject",Value(r.subject)},{"object",Value(r.object)},{"origin",Value(origin(r.origin))},{"actorId",Value(r.actorId)},{"note",Value(r.note)},{"confirmedBy",optional(r.confirmedBy)},{"confirmedAt",optional(r.confirmedAt)}});
            emit({{"ok",Value(true)},{"revision",Value(p.manifest().revision)},{"relations",Value(std::move(values))},{"next",optional(result.next)}});return 0;
        }
        if(command=="describe") {
            allowed(opts,{"actor","role","id"});auto id=required(opts,"id");auto s=p.snapshot();
            if(s.goal.id==id){emit({{"ok",Value(true)},{"kind",Value("goal")},{"value",goalValue(s.goal)}});return 0;}
            for(const auto& e:s.entities)if(e.id==id){emit({{"ok",Value(true)},{"kind",Value("entity")},{"value",Value(Object{{"id",Value(e.id)},{"type",Value(e.type)},{"name",Value(e.name)},{"description",Value(e.description)},{"declaredBy",Value(e.declaredBy)},{"properties",jsonValue(e.propertiesJson)},{"extensions",jsonValue(e.extensionsJson)}})}});return 0;}
            for(const auto& r:s.resources)if(r.id==id){emit({{"ok",Value(true)},{"kind",Value("resource")},{"value",Value(Object{{"id",Value(r.id)},{"name",Value(r.name)},{"purpose",Value(r.purpose)},{"locator",Value(r.locator)},{"mediaType",Value(r.mediaType)},{"location",Value(r.location==ResourceLocation::embedded?"embedded":"reference")},{"derived",Value(r.derived)},{"selectedBy",Value(r.selectedBy)},{"sha256",optional(r.sha256)},{"size",r.size?Value(*r.size):Value(nullptr)},{"properties",jsonValue(r.propertiesJson)},{"extensions",jsonValue(r.extensionsJson)}})}});return 0;}
            throw Error(ErrorCode::not_found,"project object not found: "+id);
        }
        if(command=="extensions") {
            allowed(opts,{"actor","role"});auto s=p.snapshot();Array nodes;for(const auto& node:s.unknownNodesJson)nodes.push_back(jsonValue(node));
            emit({{"ok",Value(true)},{"unknownNodes",Value(std::move(nodes))},{"context",s.contextJson.empty()?Value(nullptr):jsonValue(s.contextJson)},{"graphExtensions",jsonValue(s.graphExtensionsJson)}});return 0;
        }
        if(command=="traverse") {
            allowed(opts,{"actor","role","id","type","depth","max-nodes","max-edges","include-proposals"});TraversalQuery q{.startId=required(opts,"id"),.type=get(opts,"type"),.includeUnconfirmedInferences=boolean(opts,"include-proposals"),.maxDepth=number(opts,"depth",8),.maxNodes=number(opts,"max-nodes",1024),.maxEdges=number(opts,"max-edges",10000)};
            auto result=p.traverse(q);Array nodes;for(const auto& n:result.nodes)nodes.emplace_back(Object{{"id",Value(n.id)},{"depth",Value(n.depth)}});emit({{"ok",Value(true)},{"nodes",Value(std::move(nodes))},{"truncated",Value(result.truncated)}});return 0;
        }
        if(command=="resolve") {
            allowed(opts,{"actor","role","id"});auto r=p.resolve(required(opts,"id"));std::string availability;
            switch(r.availability){case Availability::available:availability="available";break;case Availability::missing:availability="missing";break;case Availability::unresolved:availability="unresolved";break;case Availability::accessDenied:availability="accessDenied";break;}
            emit({{"ok",Value(true)},{"locator",Value(r.locator)},{"availability",Value(availability)},{"detail",Value(r.detail)}});return 0;
        }
        if(command=="validate") {
            allowed(opts,{"actor","role","availability"});auto report=p.validate(boolean(opts,"availability"));Array errors,warnings;for(const auto& d:report.errors)errors.emplace_back(Object{{"path",Value(d.path)},{"message",Value(d.message)}});for(const auto& d:report.warnings)warnings.emplace_back(Object{{"path",Value(d.path)},{"message",Value(d.message)}});
            emit({{"ok",Value(report.ok())},{"errors",Value(std::move(errors))},{"warnings",Value(std::move(warnings))}});return report.ok()?0:2;
        }
        if(command=="history") {
            allowed(opts,{"actor","role","after","limit"});auto result=p.history(number(opts,"limit",128),get(opts,"after"));Array entries;
            for(const auto& h:result.entries)entries.emplace_back(Object{{"revision",Value(h.revision)},{"actor",Value(h.actor.id)},{"role",Value(actorKind(h.actor.kind))},{"timestamp",Value(h.timestamp)},{"changes",strings(h.changes)}});
            emit({{"ok",Value(true)},{"entries",Value(std::move(entries))},{"next",optional(result.next)}});return 0;
        }
        if(command=="import") {
            allowed(opts,{"actor","role","source","destination"});if(a.kind!=ActorKind::user)throw Error(ErrorCode::permission_denied,"only a user can import assets");
            provider->importFile(fs::path(required(opts,"source")),required(opts,"destination"));emit({{"ok",Value(true)},{"destination",Value(required(opts,"destination"))}});return 0;
        }
        if(command=="rebuild-index") {allowed(opts,{"actor","role"});p.rebuildIndex();emit({{"ok",Value(true)},{"revision",Value(p.manifest().revision)}});return 0;}
        auto transaction=p.begin();
        if(command=="set-goal") {
            allowed(opts,{"actor","role","goal","requirement","constraint","completion"});auto g=p.goal();g.statement=required(opts,"goal");
            if(opts.contains("requirement"))g.requirements=list(opts,"requirement");if(opts.contains("constraint"))g.constraints=list(opts,"constraint");if(opts.contains("completion"))g.completionConditions=list(opts,"completion");transaction.setGoal(std::move(g));
        } else if(command=="add-entity") {
            allowed(opts,{"actor","role","id","type","name","description"});transaction.putEntity({.id=required(opts,"id"),.type=required(opts,"type"),.name=required(opts,"name"),.description=required(opts,"description")});
        } else if(command=="add-resource") {
            allowed(opts,{"actor","role","id","name","purpose","location","locator","media-type","derived","sha256","size"});auto location=required(opts,"location");
            if(location!="embedded"&&location!="reference")throw Error(ErrorCode::invalid_argument,"location must be embedded or reference");
            Resource r{.id=required(opts,"id"),.name=required(opts,"name"),.purpose=required(opts,"purpose"),.locator=required(opts,"locator"),.mediaType=get(opts,"media-type"),.location=location=="embedded"?ResourceLocation::embedded:ResourceLocation::reference,.derived=boolean(opts,"derived")};
            if(opts.contains("sha256"))r.sha256=required(opts,"sha256");if(opts.contains("size"))r.size=number(opts,"size",0);transaction.putResource(std::move(r));
        } else if(command=="relate") {
            allowed(opts,{"actor","role","id","type","subject","object","note"});transaction.putRelation({.id=required(opts,"id"),.type=required(opts,"type"),.subject=required(opts,"subject"),.object=required(opts,"object"),.note=get(opts,"note"),.origin=a.kind==ActorKind::agent?RelationOrigin::inferred:RelationOrigin::userAsserted});
        } else if(command=="confirm") {
            allowed(opts,{"actor","role","id"});transaction.confirmRelation(required(opts,"id"),provider->utcNow());
        } else throw Error(ErrorCode::invalid_argument,"unknown command: "+command);
        emit({{"ok",Value(true)},{"revision",Value(transaction.commit())}});return 0;
    } catch(const Error& e) {try{emit({{"ok",Value(false)},{"errorCode",Value(static_cast<int>(e.code()))},{"error",Value(e.what())}});}catch(...){}return 1;}
      catch(const std::exception& e) {try{emit({{"ok",Value(false)},{"error",Value(e.what())}});}catch(...){}return 1;}
}
