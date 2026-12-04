#include "ProviderPackage.h"
#include <iiProjectManager/SqliteIndex.h>
#include <iiFileProviderNative.h>
#include <iiFileProviderNativeDevice.h>
#include <iiFileProviderNativeDirectory.h>
#include <iiFileProviderStorage.h>
#include <TemporaryLease.h>
#include <sqlite3.h>
#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace iiProjectManagerFileProvider {
namespace fs=std::filesystem;
namespace native=iiFileProvider::native;
using iiProjectManager::Error;
using iiProjectManager::ErrorCode;
using iiProjectManager::PackageObject;

namespace {
std::string utf8(const fs::path& p){auto s=p.u8string();return {reinterpret_cast<const char*>(s.data()),s.size()};}
fs::path fromUtf8(std::string_view s){
    std::u8string value;value.reserve(s.size());
    for(unsigned char c:s)value.push_back(static_cast<char8_t>(c));
    return fs::path(value);
}
bool validRelative(std::string_view s,std::string_view prefix={}) {
    if(s.empty()||(!prefix.empty()&&!s.starts_with(prefix))||s.front()=='/'||s.find('\\')!=s.npos||s.find(':')!=s.npos||s.find('\0')!=s.npos)return false;
    std::size_t pos=0;while(pos<s.size()){auto end=s.find('/',pos);auto part=s.substr(pos,end==s.npos?s.size()-pos:end-pos);if(part.empty()||part=="."||part=="..")return false;if(end==s.npos)break;pos=end+1;if(pos==s.size())return false;}return true;
}
bool existsNoFollow(const fs::path& p) {std::error_code ec;auto st=fs::symlink_status(p,ec);if(ec&&ec!=std::errc::no_such_file_or_directory)throw Error(ErrorCode::io,"cannot inspect path: "+utf8(p));return !ec&&st.type()!=fs::file_type::not_found;}
void checkRoot(const fs::path& root) {
    std::error_code ec;auto st=fs::symlink_status(root,ec);
    if(ec||st.type()==fs::file_type::not_found)throw Error(ErrorCode::not_found,"project package does not exist");
    if(fs::is_symlink(st)||!fs::is_directory(st))throw Error(ErrorCode::invalid_argument,"project package must be a real directory");
}
fs::path checked(const fs::path& root,std::string_view relative,bool missingAllowed=false) {
    if(!validRelative(relative))throw Error(ErrorCode::invalid_argument,"invalid package-relative path");
    checkRoot(root);fs::path current=root;
    for(const auto& part:fromUtf8(relative)) {
        current/=part;std::error_code ec;auto st=fs::symlink_status(current,ec);
        if(ec==std::errc::no_such_file_or_directory||(!ec&&st.type()==fs::file_type::not_found)){if(missingAllowed)continue;throw Error(ErrorCode::not_found,"package path does not exist: "+std::string(relative));}
        if(ec)throw Error(ErrorCode::io,"cannot inspect package path: "+std::string(relative));
        if(fs::is_symlink(st))throw Error(ErrorCode::invalid_argument,"symbolic links inside a package are not followed");
    }
    return current;
}
void makeDirectories(const fs::path& root,std::string_view relative) {
    auto target=checked(root,relative,true);native::File::createDirectories(target);(void)checked(root,relative);
}
void writeFile(const fs::path& root,std::string_view relative,std::string_view bytes) {
    if(!validRelative(relative))throw Error(ErrorCode::invalid_argument,"invalid publication path");
    auto p=fromUtf8(relative);auto parent=utf8(p.parent_path());if(!parent.empty())makeDirectories(root,parent);
    auto dest=checked(root,relative,true);native::File::create(dest,bytes);
}
std::string revisionRoot(std::span<const PackageObject> objects) {
    if(objects.empty())throw Error(ErrorCode::invalid_argument,"revision has no metadata objects");
    std::string root;std::set<std::string> unique;
    for(const auto& object:objects){
        if(!validRelative(object.path,"revisions/"))throw Error(ErrorCode::invalid_argument,"invalid immutable revision path");
        const auto end=object.path.find('/',10);if(end==std::string::npos)throw Error(ErrorCode::invalid_argument,"invalid revision directory");
        const auto prefix=object.path.substr(0,end);if(root.empty())root=prefix;else if(root!=prefix)throw Error(ErrorCode::invalid_argument,"one commit must use one revision directory");
        if(!unique.insert(object.path).second)throw Error(ErrorCode::invalid_argument,"duplicate metadata path");
    }
    return root;
}
void stageObjects(const fs::path& stage,std::span<const PackageObject> objects,std::string_view revisionPrefix) {
    for(const auto& object:objects){auto rel=object.path.substr(revisionPrefix.size()+1);writeFile(stage,rel,object.bytes);}
}
void ensureMatchingRevision(const fs::path& root,std::span<const PackageObject> objects) {
    for(const auto& object:objects)if(native::File::read(checked(root,object.path),object.bytes.size()+1)!=object.bytes)throw Error(ErrorCode::conflict,"immutable revision collision");
}
template<class F> auto providerCall(F&& f)->decltype(f()) {
    try{return f();}catch(const Error&){throw;}catch(const native::FileError& e){
        ErrorCode code=ErrorCode::io;if(e.code()==native::FileCode::AlreadyExists||e.code()==native::FileCode::Conflict)code=ErrorCode::conflict;
        else if(e.code()==native::FileCode::InvalidPath)code=ErrorCode::invalid_argument;else if(e.code()==native::FileCode::LimitExceeded)code=ErrorCode::limit;
        throw Error(code,e.what());
    }catch(const fs::filesystem_error& e){throw Error(ErrorCode::io,e.what());}
    catch(const std::system_error& e){throw Error(ErrorCode::io,e.what());}
    catch(const std::runtime_error& e){throw Error(ErrorCode::io,e.what());}
}
}

ProviderPackage::ProviderPackage(fs::path path):root_(std::move(path)) {
    if(!root_.is_absolute()||root_.filename().empty()||root_.extension()!=".iiproject")throw Error(ErrorCode::invalid_argument,"an absolute .iiproject directory path is required");
    root_=root_.lexically_normal();
}
std::string ProviderPackage::read(std::string_view relative,std::size_t max) const {
    return providerCall([&]{auto path=checked(root_,relative);if(!fs::is_regular_file(fs::symlink_status(path)))throw Error(ErrorCode::invalid_format,"metadata must be a regular file");return native::File::read(path,static_cast<std::uint64_t>(max));});
}
std::string ProviderPackage::sha256(std::string_view bytes) const {return native::sha256(bytes);}
std::string ProviderPackage::utcNow() const {return native::utcNow();}
void ProviderPackage::publish(const std::optional<std::string>& expected,std::span<const PackageObject> objects,std::string_view manifest) {
    providerCall([&] {
        auto revision=revisionRoot(objects);
        if(!expected){
            const auto parent=root_.parent_path();if(!fs::is_directory(parent))throw Error(ErrorCode::not_found,"project parent directory does not exist");
            if(existsNoFollow(root_))throw Error(ErrorCode::conflict,"project path already exists");
            native::TemporaryDirectory stage(parent);if(!stage.isValid())throw Error(ErrorCode::io,"cannot create package staging directory");
            native::File::createDirectories(stage.path()/"assets");
            for(const auto& object:objects)writeFile(stage.path(),object.path,object.bytes);
            writeFile(stage.path(),"manifest.json",manifest);
            auto result=native::publishDirectoryExclusive(stage.path(),root_);
            if(!result.succeeded)throw Error(existsNoFollow(root_)?ErrorCode::conflict:ErrorCode::io,"package publication failed: "+result.message);
            stage.release();return;
        }
        checkRoot(root_);makeDirectories(root_,".iiproject-control");auto lockPath=checked(root_,".iiproject-control");
        iiFileProvider::TemporaryLease lock(lockPath,iiFileProvider::TemporaryLease::Mode::TryExclusive);
        if(!lock.locked())throw Error(ErrorCode::conflict,"another project writer holds the package lock");
        auto manifestPath=checked(root_,"manifest.json");
        if(native::File::read(manifestPath,2*1024*1024)!=*expected)throw Error(ErrorCode::conflict,"project manifest changed");
        makeDirectories(root_,"revisions");auto destination=checked(root_,revision,true);
        if(existsNoFollow(destination))ensureMatchingRevision(root_,objects);
        else {
            native::TemporaryDirectory stage(checked(root_,"revisions"));if(!stage.isValid())throw Error(ErrorCode::io,"cannot stage project metadata");
            stageObjects(stage.path(),objects,revision);
            auto result=native::publishDirectoryExclusive(stage.path(),destination);
            if(!result.succeeded){if(existsNoFollow(destination))ensureMatchingRevision(root_,objects);else throw Error(ErrorCode::io,"revision publication failed: "+result.message);}
            else stage.release();
        }
        native::File::update(manifestPath,*expected,manifest);
    });
}
iiProjectManager::Resolution ProviderPackage::resolve(const iiProjectManager::Resource& resource) const {
    return providerCall([&] {
        using iiProjectManager::Availability;using iiProjectManager::ResourceLocation;
        iiProjectManager::Resolution result{resource.location,resource.locator,Availability::unresolved,{}};
        if(resource.location==ResourceLocation::embedded){
            if(!validRelative(resource.locator,"assets/"))throw Error(ErrorCode::invalid_argument,"invalid embedded asset path");
            try{auto path=checked(root_,resource.locator);result.locator=utf8(path);result.availability=Availability::available;}
            catch(const Error& e){if(e.code()==ErrorCode::not_found){result.availability=Availability::missing;result.detail=e.what();}else throw;}
            return result;
        }
        auto path=fromUtf8(resource.locator);if(!path.is_absolute()){result.detail="External identifier requires a host resolver";return result;}
        std::error_code ec;auto status=fs::status(path,ec);if(ec==std::errc::permission_denied){result.availability=Availability::accessDenied;result.detail=ec.message();}
        else if(ec||!fs::exists(status)){result.availability=Availability::missing;result.detail=ec.message();}else result.availability=Availability::available;
        return result;
    });
}
void ProviderPackage::importFile(const fs::path& source,std::string_view relative,std::stop_token stop,std::function<void(CopyProgress)> progress) {
    providerCall([&] {
        if(!validRelative(relative,"assets/"))throw Error(ErrorCode::invalid_argument,"asset destination must be under assets/");
        checkRoot(root_);if(!source.is_absolute())throw Error(ErrorCode::invalid_argument,"asset source must be absolute");
        std::error_code ec;auto state=fs::symlink_status(source,ec);if(ec||!fs::is_regular_file(state)||fs::is_symlink(state))throw Error(ErrorCode::invalid_argument,"asset source must be a regular non-symlink file");
        auto beforeTime=fs::last_write_time(source);auto expected=fs::file_size(source);
        if(expected>static_cast<std::uintmax_t>(std::numeric_limits<std::int64_t>::max()))throw Error(ErrorCode::limit,"asset is too large");
        auto relativePath=fromUtf8(relative);makeDirectories(root_,utf8(relativePath.parent_path()));auto dest=checked(root_,relative,true);
        native::Device input(false);input.open(source,{.read=true,.noFollow=true});native::AtomicSave output;output.open(dest);
        std::vector<char> buffer(1024*1024);std::uint64_t copied=0;if(progress)progress({0,static_cast<std::uint64_t>(expected)});
        while(true){
            if(stop.stop_requested()){output.cancel();throw Error(ErrorCode::cancelled,"asset import cancelled");}
            auto n=input.read(buffer.data(),static_cast<std::int64_t>(buffer.size()));if(n<0)throw Error(ErrorCode::io,"asset read failed");if(n==0)break;
            std::int64_t written=0;while(written<n){auto w=output.device().write(buffer.data()+written,n-written);if(w<=0)throw Error(ErrorCode::io,"asset write failed");written+=w;}
            copied+=static_cast<std::uint64_t>(n);if(progress)progress({copied,static_cast<std::uint64_t>(expected)});
        }
        if(stop.stop_requested()){output.cancel();throw Error(ErrorCode::cancelled,"asset import cancelled");}
        if(copied!=expected||fs::file_size(source)!=expected||fs::last_write_time(source)!=beforeTime){output.cancel();throw Error(ErrorCode::conflict,"asset source changed during import");}
        auto result=output.commit(false);
        if(!result.succeeded)throw Error(existsNoFollow(dest)?ErrorCode::conflict:ErrorCode::io,"asset publication failed: "+result.message);
    });
}
std::shared_ptr<iiProjectManager::SemanticIndex> ProviderPackage::openIndex(bool create) const {
    return providerCall([&]() -> std::shared_ptr<iiProjectManager::SemanticIndex> {
        checkRoot(root_);if(create)makeDirectories(root_,"index");auto path=checked(root_,"index/project.sqlite",create);
        if(!create&&!existsNoFollow(path))throw Error(ErrorCode::not_found,"project index is not available");
        sqlite3* raw=nullptr;auto name=utf8(path);int flags=(create?(SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE):SQLITE_OPEN_READONLY)|SQLITE_OPEN_FULLMUTEX;
        const auto rc=native::openDatabase(name.c_str(),&raw,flags,nullptr);std::unique_ptr<sqlite3,decltype(&sqlite3_close_v2)> owned(raw,sqlite3_close_v2);
        if(rc!=SQLITE_OK)throw Error(ErrorCode::io,raw?sqlite3_errmsg(raw):"cannot allocate SQLite connection");
        auto connection=std::shared_ptr<sqlite3>(std::move(owned));return std::make_shared<iiProjectManager::SqliteIndex>(std::move(connection));
    });
}
} // namespace iiProjectManagerFileProvider
