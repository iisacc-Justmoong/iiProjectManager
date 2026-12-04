#include "ProviderPackage.h"
#include <iiFileProviderNative.h>
#include <atomic>
#include <barrier>
#include <filesystem>
#include <iostream>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

using namespace iiProjectManager;
using iiProjectManagerFileProvider::ProviderPackage;
namespace native=iiFileProvider::native;
namespace fs=std::filesystem;

void require(bool condition,const char* message) { if(!condition) throw std::runtime_error(message); }
template<class F> void expects(ErrorCode code,F&& action) {
    try { action(); } catch(const Error& e) { if(e.code()==code)return;throw std::runtime_error(std::string("unexpected error: ")+e.what()); }
    throw std::runtime_error("expected an error");
}
int main(int argc,char** argv) {
    try {
        require(argc==2,"build directory required");
        native::TemporaryDirectory fixture(fs::absolute(argv[1]));require(fixture.isValid(),"temporary test fixture");
        auto root=fixture.path()/"Character.iiproject";
        auto provider=std::make_shared<ProviderPackage>(root);
        const Actor creator{ActorKind::user,"urn:user:creator"};
        const Manifest id{.projectId="urn:project:one",.name="Character production"};
        const Goal goal{.id="urn:goal:one",.statement="Finish a commercial character",.requirements={"A reusable model"},.completionConditions={"Ready to publish"}};
        auto project=Project::create(provider,id,goal,defaultSchema(),creator,Capabilities::editor());
        require(fs::is_regular_file(root/"manifest.json") && fs::is_directory(root/"assets"),"provider published package");
        require(provider->sha256("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","provider supplies real SHA-256");
        expects(ErrorCode::limit,[&]{(void)provider->read("manifest.json",1);});
        require(project.goal().specifiedBy==creator.id && project.manifest().revision==1,"created semantics");
        expects(ErrorCode::conflict,[&]{ (void)Project::create(provider,id,goal,defaultSchema(),creator,Capabilities::editor()); });

        const auto source=fixture.path()/"source.bin";std::string bytes(2*1024*1024+137,'x');bytes[bytes.size()-1]='y';native::File::create(source,bytes);
        std::vector<std::uint64_t> progress;
        provider->importFile(source,"assets/models/model.bin",{},[&](auto value){progress.push_back(value.copied);});
        require(progress.size()>=4 && progress.front()==0 && progress.back()==bytes.size(),"chunked copy progress");
        require(native::File::read(source,bytes.size())==bytes && native::File::read(root/"assets/models/model.bin",bytes.size())==bytes,"source and imported bytes");
        expects(ErrorCode::conflict,[&]{provider->importFile(source,"assets/models/model.bin");});
        std::stop_source cancel;
        expects(ErrorCode::cancelled,[&]{provider->importFile(source,"assets/models/cancelled.bin",cancel.get_token(),[&](auto value){if(value.copied)cancel.request_stop();});});
        require(!fs::exists(root/"assets/models/cancelled.bin"),"cancelled copy not published");
        expects(ErrorCode::invalid_argument,[&]{provider->importFile(source,"assets/../escape.bin");});

        auto edit=project.begin();
        edit.putResource({.id="urn:asset:model",.name="Model",.purpose="Production model",.locator="assets/models/model.bin",.mediaType="application/octet-stream",.location=ResourceLocation::embedded});
        edit.putResource({.id="urn:asset:remote",.name="Remote reference",.purpose="Shared source",.locator="society:content:one",.location=ResourceLocation::reference,.derived=true});
        require(edit.commit()==2,"asset membership committed");
        require(project.resolve("urn:asset:model").availability==Availability::available,"embedded asset resolves");
        require(project.resolve("urn:asset:remote").availability==Availability::unresolved,"remote reference requires host resolver");
        auto stale=Project::open(std::make_shared<ProviderPackage>(root),creator,Capabilities::editor());
        auto pending=stale.begin();auto a=project.begin();auto revised=goal;revised.statement="Finish and publish the character";a.setGoal(revised);require(a.commit()==3,"first writer committed");
        revised.statement="Conflicting goal";pending.setGoal(revised);expects(ErrorCode::conflict,[&]{(void)pending.commit();});
        require(Project::open(provider,creator).goal().statement=="Finish and publish the character","conflict preserves published metadata");

        auto index=provider->openIndex(true);auto indexed=Project::open(provider,creator,Capabilities::editor(),index);indexed.rebuildIndex();
        auto readIndex=provider->openIndex(false);auto indexedRead=Project::open(provider,creator,Capabilities::readOnly(),readIndex);
        auto resources=indexedRead.query({.kind=NodeKind::resource,.text="model"});require(resources.entries.size()==1 && resources.entries[0].id=="urn:asset:model","provider SQLite index");
        require(indexedRead.validate(true).ok(),"provider package validates");
        require(indexedRead.history().entries.size()==3,"provider-backed history");
        index.reset();readIndex.reset();

        // Independent handles race from the same revision. Both successful
        // publication and a stale/held-lock conflict are observable outcomes.
        auto writerA=Project::open(std::make_shared<ProviderPackage>(root),creator,Capabilities::editor());
        auto writerB=Project::open(std::make_shared<ProviderPackage>(root),creator,Capabilities::editor());
        auto txA=writerA.begin(),txB=writerB.begin();auto ga=writerA.goal(),gb=writerB.goal();
        ga.statement="Concurrent edit A";gb.statement="Concurrent edit B";txA.setGoal(ga);txB.setGoal(gb);
        std::barrier start(2);std::atomic<int> successes=0,conflicts=0,unexpected=0;
        auto publish=[&](Transaction& tx){start.arrive_and_wait();try{(void)tx.commit();++successes;}catch(const Error& e){if(e.code()==ErrorCode::conflict)++conflicts;else ++unexpected;}catch(...){++unexpected;}};
        std::thread first(publish,std::ref(txA)),second(publish,std::ref(txB));first.join();second.join();
        require(successes==1&&conflicts==1&&unexpected==0,"concurrent writers preserve exactly one commit");
        auto observed=Project::open(provider,creator);require(observed.manifest().revision==4&&observed.validate().ok(),"concurrent result is a complete revision");

        const auto moved=fixture.path()/"Relocated.iiproject";
        fs::copy(root,moved,fs::copy_options::recursive);
        auto relocated=Project::open(std::make_shared<ProviderPackage>(moved),creator);
        require(relocated.manifest().projectId==id.projectId && relocated.resolve("urn:asset:model").availability==Availability::available,"package relocation preserves identity and embedded resources");
        (void)relocated.snapshot();fs::path graph;
        for(const auto& item:fs::directory_iterator(moved/"revisions"))
            if(item.is_directory()&&item.path().filename().string().starts_with("r4-"))graph=item.path()/"ontology.jsonld";
        require(!graph.empty(),"current immutable graph located");
        auto originalGraph=native::File::read(graph,64*1024*1024);native::File::write(graph,originalGraph+" ");
        require(!relocated.validate().ok()&&observed.validate().ok(),"tampering a relocated copy is detected without affecting the original");
        auto path=fs::path("assets")/"escape-link";std::error_code ec;fs::create_directory_symlink(fixture.path(),root/path,ec);
        if(!ec) expects(ErrorCode::invalid_argument,[&]{(void)provider->read("assets/escape-link/source.bin",bytes.size());});
        std::cout<<"real iiFileProvider package integration: passed\n";return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
