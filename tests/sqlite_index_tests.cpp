#include "SqliteIndex.h"
#include <sqlite3.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace iiProjectManager;
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
int denyInsert(void*,int action,const char* a,const char*,const char*,const char*) {
    return action==SQLITE_INSERT&&a&&std::string_view(a)=="iipm_nodes"?SQLITE_DENY:SQLITE_OK;
}
Snapshot example() {
    Snapshot s;s.manifest.projectId="urn:project:index";s.manifest.revision=4;
    s.goal={.id="urn:goal:one",.statement="Build the character"};
    s.entities={{.id="urn:entity:a",.type="iip:CharacterConcept",.name="Concept",.description="Initial design"},
                {.id="urn:entity:b",.type="iip:Character",.name="Character",.description="Final character"}};
    s.resources={{.id="urn:resource:a",.name="Concept image",.purpose="Visual reference",.locator="assets/a.png",.location=ResourceLocation::embedded}};
    s.relations={{.id="urn:relation:a",.type="iip:visualizes",.subject="urn:entity:a",.object="urn:entity:b",.actorId="user",.origin=RelationOrigin::userAsserted},
                 {.id="urn:relation:b",.type="iip:hasAsset",.subject="urn:entity:a",.object="urn:resource:a",.actorId="agent",.origin=RelationOrigin::inferred}};
    return s;
}
}
int main(){
    try {
        sqlite3* raw=nullptr;require(sqlite3_open(":memory:",&raw)==SQLITE_OK,"open in-memory SQLite");
        auto db=std::shared_ptr<sqlite3>(raw,[](sqlite3* p){sqlite3_close_v2(p);});SqliteIndex index(db);
        auto s=example();require(!index.current(s.manifest.projectId,4,"digest-1"),"new index must be stale");index.rebuild(s,"digest-1");
        require(index.current(s.manifest.projectId,4,"digest-1"),"matching revision and digest");
        require(!index.current(s.manifest.projectId,5,"digest-1")&&!index.current(s.manifest.projectId,4,"digest-2"),"stale revisions and digests rejected");
        auto page=index.query({.kind=NodeKind::entity,.text="CONCEPT",.limit=1});
        require(page.entries.size()==1&&page.entries[0].id=="urn:entity:a","query filters type and text");
        auto first=index.query({.limit=2});require(first.entries.size()==2&&first.next.has_value(),"keyset first page");
        auto second=index.query({.afterId=*first.next,.limit=2});require(second.entries.size()==2&&!second.next,"keyset next page");
        auto rel=index.relations({.nodeId="urn:entity:a"});require(rel.relations.size()==1,"unconfirmed inferred relation excluded");
        rel=index.relations({.nodeId="urn:entity:a",.includeUnconfirmedInferences=true});require(rel.relations.size()==2,"inference can be queried explicitly");
        sqlite3_set_authorizer(db.get(),denyInsert,nullptr);s.manifest.revision=5;bool rejected=false;
        try{index.rebuild(s,"digest-2");}catch(const Error&){rejected=true;}sqlite3_set_authorizer(db.get(),nullptr,nullptr);
        require(rejected&&index.current(s.manifest.projectId,4,"digest-1"),"failed rebuild preserves prior transaction");
        require(index.query({.kind=NodeKind::resource}).entries.size()==1,"prior index remains readable");
        std::cout<<"sqlite index: passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
