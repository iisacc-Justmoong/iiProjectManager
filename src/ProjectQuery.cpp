#include "ProjectQuery.h"
#include <algorithm>
#include <cctype>

namespace iiProjectManager::detail {
namespace {
std::string asciiFold(std::string_view value) {
    std::string result(value);
    for(auto& c:result) if(static_cast<unsigned char>(c)<128) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
}
bool matchesText(const Entry& e,std::string_view query) {
    if(query.empty()) return true;
    return asciiFold(e.name+" "+e.purpose).find(asciiFold(query))!=std::string::npos;
}
}
void validateQuery(const Query& q) {
    if(q.limit==0||q.limit>1024) throw Error(ErrorCode::invalid_argument,"query limit must be between 1 and 1024");
    if(q.text.size()>4096||q.type.size()>4096||q.afterId.size()>4096) throw Error(ErrorCode::limit,"query text exceeds limit");
}
void validateQuery(const RelationQuery& q) {
    if(q.limit==0||q.limit>1024) throw Error(ErrorCode::invalid_argument,"relation query limit must be between 1 and 1024");
    if(q.nodeId.size()>4096||q.type.size()>4096||q.afterId.size()>4096) throw Error(ErrorCode::limit,"relation query exceeds limit");
}
Page querySnapshot(const Snapshot& s,const Query& q) {
    validateQuery(q);std::vector<Entry> entries;
    if(q.kind==NodeKind::all||q.kind==NodeKind::goal) entries.push_back({s.goal.id,"iip:Goal",s.goal.statement,s.goal.statement,NodeKind::goal});
    if(q.kind==NodeKind::all||q.kind==NodeKind::entity) for(const auto& e:s.entities) entries.push_back({e.id,e.type,e.name,e.description,NodeKind::entity});
    if(q.kind==NodeKind::all||q.kind==NodeKind::resource) for(const auto& r:s.resources) entries.push_back({r.id,"iip:Resource",r.name,r.purpose,NodeKind::resource});
    entries.erase(std::remove_if(entries.begin(),entries.end(),[&](const auto& e){return (!q.type.empty()&&e.type!=q.type)||(!q.afterId.empty()&&e.id<=q.afterId)||!matchesText(e,q.text);}),entries.end());
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.id<b.id;});
    Page result;
    if(entries.size()>q.limit){result.next=entries[q.limit-1].id;entries.resize(q.limit);}
    result.entries=std::move(entries);return result;
}
RelationPage queryRelations(const Snapshot& s,const RelationQuery& q) {
    validateQuery(q);std::vector<Relation> values;
    for(const auto& r:s.relations) {
        if(!q.type.empty()&&r.type!=q.type) continue;
        if(!q.afterId.empty()&&r.id<=q.afterId) continue;
        if(!q.includeUnconfirmedInferences&&r.origin==RelationOrigin::inferred&&!r.confirmedBy) continue;
        if(!q.nodeId.empty()) {
            const bool out=r.subject==q.nodeId,in=r.object==q.nodeId;
            if((q.direction==Direction::outgoing&&!out)||(q.direction==Direction::incoming&&!in)||(q.direction==Direction::both&&!out&&!in)) continue;
        }
        values.push_back(r);
    }
    std::sort(values.begin(),values.end(),[](const auto& a,const auto& b){return a.id<b.id;});
    RelationPage result;
    if(values.size()>q.limit){result.next=values[q.limit-1].id;values.resize(q.limit);}
    result.relations=std::move(values);return result;
}
} // namespace iiProjectManager::detail
