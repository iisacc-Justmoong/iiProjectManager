#include <ProviderPackage.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>

int main(int argc,char** argv) {
    namespace fs=std::filesystem;using namespace iiProjectManager;
    if(argc!=2)return 1;
    auto dir=fs::absolute(argv[1])/("iip-consumer-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        if(!fs::create_directory(dir))return 2;
        {
            auto storage=std::make_shared<iiProjectManagerFileProvider::ProviderPackage>(dir/"Project.iiproject");
            auto p=Project::create(storage,{.projectId="urn:installed:test",.name="Installed consumer"},{.id="urn:goal:installed",.statement="Verify installed packages"},defaultSchema(),{ActorKind::user,"urn:user:test"},Capabilities::editor());
            if(p.manifest().projectId!="urn:installed:test"||!p.validate().ok())return 3;
        }
        fs::remove_all(dir);std::cout<<"installed provider bridge consumer passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 4;}
}
