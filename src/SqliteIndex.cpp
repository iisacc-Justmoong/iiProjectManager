#include "SqliteIndex.h"
#include "ProjectQuery.h"
#include <sqlite3.h>
#include <mutex>
#include <utility>

namespace iiProjectManager {
namespace {
[[noreturn]] void fail(sqlite3* db,std::string_view action) { throw Error(ErrorCode::io,std::string(action)+": "+sqlite3_errmsg(db)); }
void execute(sqlite3* db,const char* sql) {char* text=nullptr;int rc=sqlite3_exec(db,sql,nullptr,nullptr,&text);if(rc!=SQLITE_OK){std::string message=text?text:sqlite3_errmsg(db);sqlite3_free(text);throw Error(ErrorCode::io,message);}}
class Statement {
public:
    Statement(sqlite3* db,const char* sql):db_(db){if(sqlite3_prepare_v2(db,sql,-1,&value_,nullptr)!=SQLITE_OK)fail(db,"prepare");}
    ~Statement(){sqlite3_finalize(value_);} Statement(const Statement&)=delete;Statement& operator=(const Statement&)=delete;
    void text(int i,std::string_view s){if(sqlite3_bind_text(value_,i,s.data(),static_cast<int>(s.size()),SQLITE_TRANSIENT)!=SQLITE_OK)fail(db_,"bind");}
    void integer(int i,int value){if(sqlite3_bind_int(value_,i,value)!=SQLITE_OK)fail(db_,"bind");}
    void nullable(int i,const std::optional<std::string>& s){if(s)text(i,*s);else if(sqlite3_bind_null(value_,i)!=SQLITE_OK)fail(db_,"bind");}
    int step(){int rc=sqlite3_step(value_);if(rc!=SQLITE_ROW&&rc!=SQLITE_DONE)fail(db_,"step");return rc;}
    void reset(){if(sqlite3_reset(value_)!=SQLITE_OK||sqlite3_clear_bindings(value_)!=SQLITE_OK)fail(db_,"reset");}
    std::string column(int i) const {const auto* p=sqlite3_column_text(value_,i);const auto len=sqlite3_column_bytes(value_,i);return p?std::string(reinterpret_cast<const char*>(p),static_cast<std::size_t>(len)):std::string{};}
    std::optional<std::string> optionalColumn(int i) const {return sqlite3_column_type(value_,i)==SQLITE_NULL?std::nullopt:std::optional<std::string>(column(i));}
    int intColumn(int i)const{return sqlite3_column_int(value_,i);}
private:sqlite3* db_;sqlite3_stmt* value_=nullptr;
};
}
struct SqliteIndex::Impl {explicit Impl(std::shared_ptr<sqlite3> value):db(std::move(value)){}std::shared_ptr<sqlite3> db;mutable std::mutex mutex;};
SqliteIndex::SqliteIndex(std::shared_ptr<sqlite3> connection):impl_(std::make_unique<Impl>(std::move(connection))){if(!impl_->db)throw Error(ErrorCode::invalid_argument,"SQLite connection is required");}
SqliteIndex::~SqliteIndex()=default;
bool SqliteIndex::current(std::string_view id,std::uint64_t revision,std::string_view digest) const {
    std::lock_guard lock(impl_->mutex);try {Statement s(impl_->db.get(),"SELECT project_id,revision,graph_digest,version FROM iipm_state LIMIT 1");if(s.step()!=SQLITE_ROW)return false;return s.column(0)==id&&s.column(1)==std::to_string(revision)&&s.column(2)==digest&&s.intColumn(3)==1;}catch(const Error&){return false;}
}
Page SqliteIndex::query(const Query& q) const {
    detail::validateQuery(q);std::lock_guard lock(impl_->mutex);Statement s(impl_->db.get(),
      "SELECT id,kind,type,name,purpose FROM iipm_nodes WHERE (?1=0 OR kind=?1) AND (?2='' OR type=?2) AND (?3='' OR id>?3) AND (?4='' OR instr(lower(name||' '||purpose),lower(?4))>0) ORDER BY id LIMIT ?5");
    s.integer(1,static_cast<int>(q.kind));s.text(2,q.type);s.text(3,q.afterId);s.text(4,q.text);s.integer(5,static_cast<int>(q.limit+1));Page result;
    while(s.step()==SQLITE_ROW) result.entries.push_back({s.column(0),s.column(2),s.column(3),s.column(4),static_cast<NodeKind>(s.intColumn(1))});
    if(result.entries.size()>q.limit){result.entries.resize(q.limit);result.next=result.entries.back().id;}return result;
}
RelationPage SqliteIndex::relations(const RelationQuery& q) const {
    detail::validateQuery(q);std::lock_guard lock(impl_->mutex);Statement s(impl_->db.get(),
      "SELECT id,type,subject,object,actor,note,origin,confirmed_by,confirmed_at,extensions FROM iipm_relations "
      "WHERE (?1='' OR type=?1) AND (?2='' OR id>?2) AND (?3=1 OR origin<>2 OR confirmed_by IS NOT NULL) "
      "AND (?4='' OR (?5=0 AND subject=?4) OR (?5=1 AND object=?4) OR (?5=2 AND (subject=?4 OR object=?4))) ORDER BY id LIMIT ?6");
    s.text(1,q.type);s.text(2,q.afterId);s.integer(3,q.includeUnconfirmedInferences?1:0);s.text(4,q.nodeId);s.integer(5,static_cast<int>(q.direction));s.integer(6,static_cast<int>(q.limit+1));RelationPage result;
    while(s.step()==SQLITE_ROW){Relation r;r.id=s.column(0);r.type=s.column(1);r.subject=s.column(2);r.object=s.column(3);r.actorId=s.column(4);r.note=s.column(5);r.origin=static_cast<RelationOrigin>(s.intColumn(6));r.confirmedBy=s.optionalColumn(7);r.confirmedAt=s.optionalColumn(8);r.extensionsJson=s.column(9);result.relations.push_back(std::move(r));}
    if(result.relations.size()>q.limit){result.relations.resize(q.limit);result.next=result.relations.back().id;}return result;
}
void SqliteIndex::rebuild(const Snapshot& snapshot,std::string_view digest) {
    std::lock_guard lock(impl_->mutex);auto* db=impl_->db.get();execute(db,"BEGIN IMMEDIATE");
    try {
        execute(db,"CREATE TABLE IF NOT EXISTS iipm_state(project_id TEXT NOT NULL,revision TEXT NOT NULL,graph_digest TEXT NOT NULL,version INTEGER NOT NULL);"
                   "CREATE TABLE IF NOT EXISTS iipm_nodes(id TEXT PRIMARY KEY,kind INTEGER NOT NULL,type TEXT NOT NULL,name TEXT NOT NULL,purpose TEXT NOT NULL);"
                   "CREATE TABLE IF NOT EXISTS iipm_relations(id TEXT PRIMARY KEY,type TEXT NOT NULL,subject TEXT NOT NULL,object TEXT NOT NULL,actor TEXT NOT NULL,note TEXT NOT NULL,origin INTEGER NOT NULL,confirmed_by TEXT,confirmed_at TEXT,extensions TEXT NOT NULL);"
                   "CREATE INDEX IF NOT EXISTS iipm_nodes_type ON iipm_nodes(type,id);"
                   "CREATE INDEX IF NOT EXISTS iipm_rel_subject ON iipm_relations(subject,type,id);"
                   "CREATE INDEX IF NOT EXISTS iipm_rel_object ON iipm_relations(object,type,id);"
                   "DELETE FROM iipm_state;DELETE FROM iipm_nodes;DELETE FROM iipm_relations;");
        Statement node(db,"INSERT INTO iipm_nodes(id,kind,type,name,purpose) VALUES(?1,?2,?3,?4,?5)");
        auto addNode=[&](std::string_view id,NodeKind kind,std::string_view type,std::string_view name,std::string_view purpose){node.text(1,id);node.integer(2,static_cast<int>(kind));node.text(3,type);node.text(4,name);node.text(5,purpose);node.step();node.reset();};
        addNode(snapshot.goal.id,NodeKind::goal,"iip:Goal",snapshot.goal.statement,snapshot.goal.statement);
        for(const auto& e:snapshot.entities)addNode(e.id,NodeKind::entity,e.type,e.name,e.description);
        for(const auto& r:snapshot.resources)addNode(r.id,NodeKind::resource,"iip:Resource",r.name,r.purpose);
        Statement rel(db,"INSERT INTO iipm_relations(id,type,subject,object,actor,note,origin,confirmed_by,confirmed_at,extensions) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)");
        for(const auto& r:snapshot.relations){rel.text(1,r.id);rel.text(2,r.type);rel.text(3,r.subject);rel.text(4,r.object);rel.text(5,r.actorId);rel.text(6,r.note);rel.integer(7,static_cast<int>(r.origin));rel.nullable(8,r.confirmedBy);rel.nullable(9,r.confirmedAt);rel.text(10,r.extensionsJson);rel.step();rel.reset();}
        Statement state(db,"INSERT INTO iipm_state(project_id,revision,graph_digest,version) VALUES(?1,?2,?3,1)");state.text(1,snapshot.manifest.projectId);state.text(2,std::to_string(snapshot.manifest.revision));state.text(3,digest);state.step();
        execute(db,"COMMIT");
    } catch(...) {try{execute(db,"ROLLBACK");}catch(...){}throw;}
}
} // namespace iiProjectManager
